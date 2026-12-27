"""Exercise the Release color painter in an empty, isolated Orca MCP session."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "mcp"))
import checks
import orca_mcp


def mesh_data(path):
    """Read original topology and each original's complete serialized paint tree."""
    bodies = []
    with zipfile.ZipFile(path) as archive:
        for name in sorted(archive.namelist()):
            if not name.endswith(".model"):
                continue
            for mesh in ET.fromstring(archive.read(name)).iterfind(".//{*}mesh"):
                vertices = [tuple(float(v.get(a)) for a in "xyz") for v in mesh.findall(".//{*}vertex")]
                tris = mesh.findall(".//{*}triangle")
                faces = [tuple(int(t.get(k)) for k in ("v1", "v2", "v3")) for t in tris]
                paint = [t.get("paint_color", "") for t in tris]
                bodies.append((vertices, faces, paint))
    return bodies


def deposition_in_plates(path):
    # Track extrusion mode and both coordinates across moves. Orca emits E.02
    # and E-.24 as well as numbers with a digit before the decimal point.
    numbers = re.compile(r"([XYE])(-?(?:\d+(?:\.\d*)?|\.\d+))")
    segments = [0, 0]
    layers = [set(), set()]
    x = y = e = 0.0
    absolute_e = True
    inside_object = False
    layer = -1
    with path.open(encoding="utf-8", errors="replace") as stream:
        for raw in stream:
            if raw.startswith(";LAYER_CHANGE"):
                layer += 1
            line = raw.partition(";")[0].strip()
            if line.startswith("EXCLUDE_OBJECT_START "):
                inside_object = "NAME=Front_plate_" in line
            elif line.startswith("EXCLUDE_OBJECT_END"):
                inside_object = False
            elif line in ("M82", "M83"):
                absolute_e = line == "M82"
            elif line.startswith("G92 "):
                e = dict((k, float(v)) for k, v in numbers.findall(line)).get("E", e)
            elif line.startswith(("G0 ", "G1 ")):
                args = {k: float(v) for k, v in numbers.findall(line)}
                nx, ny = args.get("X", x), args.get("Y", y)
                delta = args.get("E", e) - e if absolute_e else args.get("E", 0.)
                if inside_object and delta > 0 and (x, y) != (nx, ny) and 88 < (nx + x) / 2 < 112:
                    for i, center in enumerate((100, 110)):
                        if abs((y + ny) / 2 - center) < 1.5:
                            segments[i] += 1
                            layers[i].add(layer)
                x, y, e = nx, ny, e + delta
    return {"extruding_moves": segments, "layers_with_extrusion": [len(ids) for ids in layers]}


def exercise(client, out, reference=None, fixture_only=False):
    def run(tool, **args):
        return checks.run(client, tool, **args)

    def click(label, named=False):
        run("widget_click", target={"imgui_name" if named else "imgui": label})

    def parts():
        return client.call("object_list", detail=True)["plates"][0]["objects"][0]["parts"]

    def paint():
        return [p.get("painted", {}).get("mmu", {}) for p in parts()]

    def camera(name):
        # Center each side of the two plates in the usable canvas. A cardinal
        # view on its own can put the model behind the floating painting panel.
        run("view_set", camera=name, look_at=[100, 105, 12], zoom=9)

    def point(x, y, z):
        return {"object": 0, "frame": "world", "point": [x, y, z]}

    def gesture(action, x, y, z, **args):
        return run("mouse_gesture", action=action, at=point(x, y, z), check="point", **args)

    def count():
        _, lines = client.call_with_text("widget_list", target="main", include_menus=False, include_web=False, max_nodes=4000)
        match = re.search(r"Selected faces: (\d+)", "\n".join(lines))
        if not match:
            raise RuntimeError("Selected face count missing from the color painting panel")
        return int(match.group(1))

    def rectangle(x0, x1, arm=True):
        if arm:
            click("Select rectangle")
        gesture("drag", x0, 98.5, 3, to=point(x1, 98.5, 21))
        return count()

    report = {}

    def verify(label, condition, actual):
        report[label] = actual
        (out / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        if not condition:
            raise AssertionError(f"{label}: {actual}")
        print(label, flush=True)

    if client.call("object_list")["total"] or client.call("app_state").get("dialogs"):
        raise RuntimeError("Use a fresh isolated test profile and empty project.")
    run("view_set", tab="prepare", canvas="3d")
    if reference:
        run("project_open", path=str(reference))
    else:
        while len(checks.filament_rows(client)) < 3:
            checks.add_slot(client, ["#32a85a", "#e45730"][len(checks.filament_rows(client)) - 1])
        run("object_add_primitive", shape="cube", size=[24, 3, 24], position=[100, 100, 0], name="Front plate")
        run("part_add", object=0, type="part", shape="cube", size=[24, 3, 24], position=[100, 110, 12])
    initial = parts()
    verify("Two printable 12-triangle plates", [p["triangles"] for p in initial] == [12, 12],
           [p["bbox"] for p in initial])
    if not reference:
        camera("rear")
        run("object_paint", object=0, type="color")
        click("extruder_color_2", True)
        click("Circle", True)
        run("widget_set_value", target={"imgui": "Brush size"}, value=3)
        gesture("click", 96, 111.5, 15)
        click("Done")
        reference = out / "before.3mf"
        run("project_save", path=str(reference))
    before = paint()
    verify("Rear plate has pre-existing subdivided paint", not before[0] and before[1].get("2", 0) > 1, before)
    if fixture_only:
        return

    run("object_paint", object=0, type="color")
    camera("front")
    click("Regional painting")
    click("Manual selection")
    actual = rectangle(91, 109, arm=False)
    verify("Visible-only selects just the two forward faces", actual == 2, actual)
    click("Through selection")
    actual = rectangle(91, 109)
    verify("Through selects both sides of both plates", actual == 8, actual)
    click("Subtract faces")
    actual = rectangle(91, 100)
    verify("Subtract removes one side of the rectangle", 0 < actual < 8, actual)
    click("Add faces")
    actual = rectangle(91, 100)
    verify("Add restores removed faces", actual == 8, actual)
    click("Visible only")
    click("Replace faces")
    actual = rectangle(91, 109)
    click("Previous region")
    previous = count()
    click("Previous region")
    verify("Previous region switches both ways", (actual, previous, count()) == (2, 8, 2), [actual, previous, count()])

    camera("rear")
    click("extruder_color_3", True)
    click("Triangle", True)
    for mode in ("Lock", "Dim"):
        click(mode)
        run("window_screenshot", target="canvas", save_path=str(out / (mode.lower() + ".png")), include_image=False)
        gesture("click", 96, 98.5, 15)
        verify(mode + " protects the foreground and blocks paint behind it", paint() == before, paint())
    click("Hide")
    run("window_screenshot", target="canvas", save_path=str(out / "hide.png"), include_image=False)
    gesture("click", 96, 98.5, 15)
    changed = paint()
    verify("Hide allows painting the selected surface behind locked geometry",
           changed[0].get("3") == 1 and changed[1] == before[1], changed)
    run("undo", history="project")
    verify("Undo restores previous assignments and mask", paint() == before and count() == 2, paint())
    run("redo", history="project")
    verify("Redo restores the regional stroke and mask", paint() == changed and count() == 2, paint())
    click("Erase all")
    verify("Regional reset preserves locked paint", paint() == before, paint())
    camera("front")
    click("Fill", True)
    for mode in ("Smart", "Connected", "Planar"):
        click(mode, True)
        gesture("click", 96, 98.5, 15)
        verify(mode + " fill stops at the two selected originals", paint() == [{"3": 2}, before[1]], paint())
        gesture("click", 96, 98.5, 15, modifiers=["shift"])
        verify(mode + " fill erase preserves locked assignments", paint() == before, paint())
    click("Remap filaments")
    click("remap_src_1", True)
    click("remap_dst_3", True)
    click("Remap")
    verify("Replacing inherited filament only changes selected originals", paint() == [{"3": 2}, before[1]], paint())
    click("Remap filaments")
    click("Erase all")
    for tool in ("Sphere", "Height Range"):
        click(tool, True)
        gesture("click", 96, 98.5, 15)
        edited = paint()
        verify(tool + " paints selected geometry without touching the locked part",
               edited[0].get("3", 0) > 0 and edited[1] == before[1], edited)
        click("Erase all")
        verify(tool + " regional reset preserves locked assignments", paint() == before, paint())

    click("Circle", True)
    run("widget_set_value", target={"imgui": "Brush size"}, value=0.5)
    gesture("click", 96, 98.5, 15)
    island = paint()
    verify("Small painted island created for gap fill", island[0].get("3", 0) > 0 and island[1] == before[1], island)
    click("Gap Fill", True)
    run("widget_set_value", target={"imgui_name": "gap_area"}, value=5)
    click("Apply")
    verify("Gap fill removes the selected island while keeping the locked rear island", paint() == before, paint())
    click("Triangle", True)
    click("Circle", True)
    run("widget_set_value", target={"imgui": "Brush size"}, value=6)
    gesture("drag", 95, 98.5, 15, to=point(114, 98.5, 15))
    crossed = paint()
    verify("A brush drag crosses the boundary without changing the other part",
           crossed[0].get("3", 0) > 0 and crossed[1] == before[1], crossed)
    original_camera = client.call("app_state")["camera"]
    click("Focus selection")
    focused = client.call("app_state")["camera"]
    verify("Focus centers the camera on the selected front surface",
           count() == 2 and abs(focused["look_at"][1] - 98.5) < 0.01, focused)
    click("Full model")
    restored = client.call("app_state")["camera"]
    verify("Full model restores the original camera",
           all(restored[k] == original_camera[k] for k in ("look_at", "azimuth", "elevation", "zoom")), restored)
    click("Regional painting")
    verify("Restoring the view and reactivating retains the region", count() == 2, count())
    click("Done")
    saved = out / "regional.3mf"
    run("project_save", path=str(saved))
    old_mesh, new_mesh = mesh_data(reference), mesh_data(saved)
    verify("3MF preserves every original vertex and triangle",
           len(old_mesh) == 2 and [b[:2] for b in new_mesh] == [b[:2] for b in old_mesh],
           [len(f) for _, f, _ in new_mesh])
    for old, new in zip(old_mesh, new_mesh):
        changes = [i for i, (a, b) in enumerate(zip(old[2], new[2])) if a != b]
        if any(old[2]):
            verify("Locked rear plate's serialized filament trees are identical", not changes, changes)
        else:
            vertices, faces, _ = new
            front = min(v[1] for v in vertices)
            permitted = [i for i, tri in enumerate(faces) if all(abs(vertices[j][1] - front) < 1e-5 for j in tri)]
            verify("Every changed original is one of the selected forward facets",
                   bool(changes) and set(changes) <= set(permitted), {"changed": changes, "selected": permitted})
    run("project_new", discard_changes=True)
    run("project_open", path=str(saved))
    verify("Reopened project preserves assignments and both original parts",
           paint() == crossed and [p["bbox"] for p in parts()] == [p["bbox"] for p in initial], paint())
    result = run("plate_slice", timeout_s=180)
    verify("Complete project slices", bool(result["plates"]) and all(p["outcome"] == "ok" for p in result["plates"]), result)
    output = out / "regional.gcode"
    run("project_export", format="gcode", path=str(output))
    deposition = deposition_in_plates(output)
    verify("G-code contains deposited toolpaths in both original volumes on every layer",
           deposition["layers_with_extrusion"] == [result["plates"][0]["layers"]] * 2, deposition)
    with output.open("rb") as stream:
        report["gcode_sha256"] = hashlib.file_digest(stream, "sha256").hexdigest()
    (out / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("datadir", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--reference", type=Path, help="previously prepared two-plate before.3mf")
    parser.add_argument("--fixture-only", action="store_true", help="prepare the comparison project in a stock build")
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    exercise(orca_mcp.OrcaMcp.from_datadir(str(args.datadir.resolve())), args.output.resolve(),
             args.reference.resolve(strict=True) if args.reference else None, args.fixture_only)
