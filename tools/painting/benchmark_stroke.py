"""Time a fixed full-model color stroke in a fresh OrcaSlicer MCP test profile."""

import argparse
import hashlib
import json
import math
from pathlib import Path
from statistics import mean
import sys
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "mcp"))
import checks
import orca_mcp


def part(client):
    listing = client.call("object_list", detail=True)
    return listing["plates"][0]["objects"][0]["parts"][0]


def timed(client, tool, **args):
    start = time.perf_counter()
    reply = checks.run(client, tool, **args)
    return reply, (time.perf_counter() - start) * 1000


def measure(client, mesh, folder, count, split_events):
    info = {"mesh": mesh.name}
    checks.run(client, "view_set", tab="prepare", canvas="3d")
    if checks.slots(client) == "0":
        checks.add_slot(client, "#00BB00")
    elif checks.slots(client) == "0,0":
        checks.run(client, "filament_set_colour", filament_slot=2, colour="#00BB00")
    else:
        raise RuntimeError("Benchmark requires one or two physical filaments")
    with mesh.open("rb") as stream:
        info["mesh_sha256"] = hashlib.file_digest(stream, "sha256").hexdigest()
    _, info["import_ms"] = timed(client, "project_import", paths=[str(mesh)])
    checks.wait(client, "idle", 45)
    info["triangles"] = part(client)["triangles"]
    for camera in ("front", "fit_objects"):
        checks.run(client, "view_set", camera=camera)
    _, info["enter_paint_ms"] = timed(client, "object_paint", object=0, type="color")
    for name in ("extruder_color_2", "Circle"):
        checks.run(client, "widget_click", target={"imgui_name": name})
    checks.run(client, "widget_set_value", target={"imgui": "Brush size"}, value=3)
    state = client.call("app_state")
    info.update(camera=state["camera"], window_size=state["window"]["size"])

    # Project the local origin to the viewport. The normal brush ray picks the
    # visible surface. Check that the same geometry actually changes each time.
    samples = []
    undo_ms = []
    down_ms, up_ms = [], []
    expected = None
    for i in range(count + 1):
        if i and split_events:
            pixel = info["pixels"][0]
            _, down = timed(client, "mouse_gesture", action="down", x=pixel[0], y=pixel[1])
            stroke, up = timed(client, "mouse_gesture", action="up", x=pixel[0], y=pixel[1])
            down_ms.append(down)
            up_ms.append(up)
            ms = down + up
        else:
            stroke, ms = timed(client, "mouse_gesture", at={"object": 0, "point": [0, 0, 0]}, check="point")
        painted = part(client).get("painted")
        if not painted or painted.get("mmu", {}).get("2", 0) <= 0:
            raise RuntimeError(f"Stroke {i} missed on {mesh.name} at {stroke.get('pixels')}")
        if i == 0:
            expected = painted
            info.update(warmup_ms=ms, pixels=stroke["pixels"], painted=painted)
        elif painted != expected or stroke["pixels"] != info["pixels"]:
            raise RuntimeError(f"Stroke changed across repetitions on {mesh.name}")
        else:
            samples.append(ms)
        _, undo = timed(client, "undo", history="project")
        if part(client).get("painted"):
            raise RuntimeError("Undo left paint on the fresh fixture")
        if i:
            undo_ms.append(undo)

    _, info["redo_ms"] = timed(client, "redo", history="project")
    if part(client).get("painted") != expected:
        raise RuntimeError("Redo changed the painted facet counts")
    checks.run(client, "widget_click", target={"imgui": "Done"})
    saved = folder / (mesh.stem + ".3mf")
    _, info["save_ms"] = timed(client, "project_save", path=str(saved))
    checks.run(client, "project_new", discard_changes=True)
    _, info["reopen_ms"] = timed(client, "project_open", path=str(saved))
    reopened = part(client)
    if reopened["triangles"] != info["triangles"] or reopened.get("painted") != expected:
        raise RuntimeError("Saved fixture changed on reopening")
    info.update(stroke_ms=samples, undo_ms=undo_ms, mean_ms=mean(samples),
                p95_ms=sorted(samples)[math.ceil(0.95 * count) - 1], max_ms=max(samples))
    if split_events:
        info.update(down_ms=down_ms, up_ms=up_ms)
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("datadir", type=Path, help="dedicated test profile with an empty project")
    parser.add_argument("output", type=Path, help="new directory for the results and painted projects")
    parser.add_argument("meshes", type=Path, nargs="+")
    parser.add_argument("--samples", type=int, default=20)
    parser.add_argument("--split-events", action="store_true", help="time separate down and up events at the warm-up pixel")
    args = parser.parse_args()
    if args.samples < 1 or len({p.stem for p in args.meshes}) != len(args.meshes):
        parser.error("use a positive sample count and distinct mesh names")
    meshes = [path.resolve(strict=True) for path in args.meshes]
    client = orca_mcp.OrcaMcp.from_datadir(str(args.datadir))
    if client.call("object_list")["total"] or client.call("app_state").get("dialogs"):
        parser.error("start with an empty project and no dialogs in a dedicated benchmark profile")
    folder = args.output.resolve()
    folder.mkdir()
    report = {"timing": "Wall time from local MCP request to completed command reply, in milliseconds.",
              "brush_size": 3, "tool": "Circle", "warmups_per_mesh": 1, "samples_per_mesh": args.samples,
              "split_events": args.split_events, "app_version": client.call("app_state").get("version"), "meshes": []}
    for mesh in meshes:
        report["meshes"].append(measure(client, mesh, folder, args.samples, args.split_events))
        (folder / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(mesh.name, "p95 round trip (ms)", round(report["meshes"][-1]["p95_ms"], 1), flush=True)
        checks.run(client, "project_new", discard_changes=True)


if __name__ == "__main__":
    main()
