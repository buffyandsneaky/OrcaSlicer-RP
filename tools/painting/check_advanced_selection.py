"""Exercise the advanced regional tools on the two-part painted reference 3MF."""
import argparse
import json
from pathlib import Path
import re

from check_regional_workflow import checks, mesh_data, orca_mcp


def exercise(client, output, reference):
    def run(tool, **args):
        return checks.run(client, tool, **args)

    def click(label):
        run("widget_click", target={"imgui": label})

    def value(label, number):
        run("widget_set_value", target={"imgui_name": label, "index": 0}, value=number)

    def point(x, z):
        return {"object": 0, "frame": "world", "point": [x, 98.5, z]}

    def gesture(action, x, z, **args):
        run("mouse_gesture", action=action, at=point(x, z), check="point", **args)

    def count():
        _, tree = client.call_with_text("widget_list", target="main", include_menus=False, include_web=False, max_nodes=4000)
        return int(re.search(r"Selected faces: (\d+)", "\n".join(tree)).group(1))

    def verify(label, actual, expected):
        report[label] = {"observed": actual, "expected": expected}
        (output / "results.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")
        if actual != expected:
            raise AssertionError(f"{label}: observed {actual}, expected {expected}")
        print(label, flush=True)

    def lasso():
        click("Draw lasso")
        gesture("drag", 91, 3, waypoints=[point(109, 3), point(109, 21), point(91, 21)], to=point(91, 3))

    def connected(angle, distance=0):
        click("Pick connected")
        value("Maximum edge angle", angle)
        value("Maximum distance (mm, 0 = unlimited)", distance)
        gesture("click", 96, 15)

    def screenshot(name):
        run("window_screenshot", target="canvas", save_path=str(output / (name + ".png")), include_image=False)

    report = {}
    if client.call("object_list")["total"] or client.call("app_state").get("dialogs"):
        raise RuntimeError("Advanced checks require an empty disposable test session")
    run("window_set", size=[1600, 900])
    run("view_set", tab="prepare", canvas="3d")
    run("project_open", path=str(reference))
    run("object_paint", object=0, type="color")
    run("view_set", camera="front", look_at=[100, 105, 12], zoom=9)
    click("Regional painting")
    click("Manual selection")
    click("Advanced selection")
    for label, expected in [("Select all faces", 24), ("Clear selection", 0), ("Invert faces", 24), ("Previous region", 0)]:
        click(label)
        verify(label, count(), expected)
    lasso()
    verify("Visible lasso", count(), 2)
    click("Through selection")
    lasso()
    verify("Through lasso", count(), 8)
    click("Subtract faces")
    lasso()
    verify("Subtract lasso", count(), 0)
    click("Add faces")
    lasso()
    verify("Add lasso", count(), 8)
    click("Replace faces")
    click("Visible only")
    click("Selection brush")
    value("Brush diameter (px)", 20)
    gesture("drag", 94, 8, to=point(106, 8))
    verify("Swept visible selection brush", count(), 1)
    click("Subtract faces")
    click("Selection brush")
    gesture("drag", 94, 8, to=point(106, 8))
    verify("Selection brush removes a face", count(), 0)
    click("Replace faces")
    connected(180)
    verify("Connected component stays on the front part", count(), 12)
    connected(5)
    verify("Surface angle follows the flat front", count(), 2)
    click("Expand one ring")
    verify("Expand follows exactly one edge ring", count(), 6)
    click("Shrink one ring")
    verify("Shrink removes the boundary ring", count(), 2)
    connected(180, 2)
    verify("Distance limit retains the picked original", count(), 1)
    click("Selection box")
    click("Apply box")
    verify("Default selection box encloses both parts", count(), 24)
    click("Selection box")
    click("Center")
    value("Box Y", 100)
    click("Size")
    value("Box Y", 4)
    screenshot("selection-box")
    click("Apply box")
    verify("Translated and resized box encloses the front part", count(), 12)
    click("Selection box")
    click("Rotation")
    value("Box Z", 90)
    click("Apply box")
    verify("Turning the narrow box excludes both offset face centers", count(), 0)
    click("Height band")
    value("Minimum Z (mm)", 23)
    value("Maximum Z (mm)", 24)
    screenshot("height-band")
    click("Apply height band")
    verify("World height band selects the four top originals", count(), 4)
    click("Draw lasso")
    click("Cancel selection")
    verify("Cancelling a lasso preserves the height selection", count(), 4)
    lasso()
    click("Advanced selection")
    run("widget_click", target={"imgui_name": "extruder_color_3"})
    run("widget_click", target={"imgui_name": "Fill"})
    run("widget_click", target={"imgui_name": "Smart"})
    gesture("click", 96, 15)
    run("undo", history="project")
    verify("Paint undo retains the lasso selection", count(), 2)
    run("redo", history="project")
    click("Advanced selection")
    click("Pick connected")
    value("Maximum edge angle", 180)
    value("Maximum distance (mm, 0 = unlimited)", 0)
    click("Match filament at face center")
    gesture("click", 96, 15)
    verify("Connected selection follows the painted filament boundary", count(), 2)
    click("Advanced selection")
    click("Done")
    saved = output / "advanced-regional.3mf"
    run("project_save", path=str(saved))
    original, edited = mesh_data(reference), mesh_data(saved)
    verify("Both original vertex and triangle arrays survive advanced painting", [m[:2] for m in original] == [m[:2] for m in edited], True)
    verify("Locked rear filament strings survive advanced painting", edited[1][2] == original[1][2], True)
    verify("Only lasso-selected faces have new assignments", [i for i,(a,b) in enumerate(zip(original[0][2], edited[0][2])) if a != b], [6, 7])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("reference", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True)
    exercise(orca_mcp.OrcaMcp.from_datadir(str(args.profile)), args.output.resolve(), args.reference.resolve())
