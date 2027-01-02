"""Exercise automatic viewport painting through the application UI on two overlapping parts."""
import json
import re
import time

from check_regional_workflow import checks


def panel(client):
    _, lines = client.call_with_text("widget_list", target="main", include_menus=False,
                                     include_web=False, max_nodes=4000)
    return "\n".join(lines)


def visible_count(client):
    deadline = time.monotonic() + 90
    while time.monotonic() < deadline:
        text = panel(client)
        match = re.search(r"Visible faces: (\d+) of (\d+)", text)
        if match:
            return tuple(map(int, match.groups()))
        time.sleep(.1)
    raise AssertionError("Visible face count did not settle")


def exercise(client, out, reference):
    def run(tool, **kwargs):
        return checks.run(client, tool, **kwargs)

    def click(label, named=False):
        run("widget_click", target={"imgui_name" if named else "imgui": label})

    def camera(name, target=(100, 105, 12), zoom=9):
        run("view_set", camera=name, look_at=list(target), zoom=zoom, projection="orthographic")

    def point(x, y, z):
        return {"object": 0, "frame": "world", "point": [x, y, z]}

    def drag(start, end):
        run("mouse_gesture", action="drag", at=point(*start), to=point(*end), check="point")

    def assignments():
        parts = client.call("object_list", detail=True)["plates"][0]["objects"][0]["parts"]
        return [p.get("painted", {}).get("mmu", {}) for p in parts]

    results = {}
    def check(label, observed, expected):
        results[label] = {"observed": observed, "expected": expected}
        (out / "results.json").write_text(json.dumps(results, indent=2), encoding="utf8")
        if observed != expected:
            raise AssertionError(f"{label}: {observed!r} != {expected!r}")
        print(label, flush=True)

    run("window_set", size=[1500, 1000])
    run("project_open", path=str(reference))
    run("object_paint", object=0, type="color")
    camera("front")
    click("extruder_color_3", True)
    click("Circle", True)
    before = assignments()
    click("Regional painting")
    drag((95, 98.5, 15), (101, 98.5, 15))
    edited = assignments()
    check("First drag paints the front plate and preserves the rear plate",
          [edited[0].get("3", 0) > 0, edited[1] == before[1]], [True, True])
    check("Only the two unoccluded front original faces are counted", visible_count(client), (2, 24))
    text = panel(client)
    check("Rectangle and manual face count are hidden",
          any(label in text for label in ("Select rectangle", "Cancel rectangle", "Selected faces:")), False)
    run("window_screenshot", target="canvas", save_path=str(out / "automatic.png"), include_image=False)
    run("undo", history="project")
    check("Undo restores both parts", assignments(), before)
    run("redo", history="project")
    check("Redo restores the brush stroke", assignments(), edited)
    camera("rear")
    check("Rear view exposes two rear faces", visible_count(client), (2, 24))
    click("Erase all")
    check("Erase in rear view leaves the painted front untouched", assignments(), [edited[0], {}])
    run("undo", history="project")
    camera("front", (400, 105, 12))
    check("Pan onto empty space", visible_count(client), (0, 24))
    click("Erase all")
    check("Empty view protects every assignment", assignments(), edited)
    camera("front", (90, 105, 21), 180)
    count, total = visible_count(client)
    check("Zoomed-in triangle with viewport coverage remains editable", 0 < count <= 2 and total == 24, True)
    camera("front")
    click("Manual selection")
    drag((91, 98.5, 3), (109, 98.5, 21))
    text = panel(client)
    check("Manual rectangle has its own count", "Selected faces: 2 of 24" in text, True)
    check("Automatic count is hidden in manual mode", "Visible faces:" in text, False)
    click("Automatic (visible on screen)")
    camera("front", (400, 105, 12))
    check("Automatic mode follows new camera", visible_count(client), (0, 24))
    click("Manual selection")
    check("Returning to manual restores the two selected faces", "Selected faces: 2 of 24" in panel(client), True)
    click("Done")
