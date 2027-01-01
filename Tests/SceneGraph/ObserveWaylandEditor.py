"""通过私有嵌套 Wayland 输出检查 OriginGame 的实窗编辑和试玩。"""

import argparse
from collections import Counter
from contextlib import contextmanager
from dataclasses import dataclass
from itertools import groupby
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Renderer" / "Acceptance"))
from ObserveWayland import ensure_running, foreground, launch, nested_sway, wait_for
from WaylandCandidates import exercise_candidates, pinyin_session
from WaylandVirtualSeat import virtual_keyboard, virtual_pointer

GLYPH_SAMPLES = ("中文", "滑门", "字形边界裁剪" * 10)
SCENE_PALETTE = ((232, 45, 28), (255, 180, 51), (30, 91, 222), (54, 210, 143))


def capture(view, evidence, step):
    node, ppm, pixels = view.photograph()
    (evidence / f"{step}.ppm").write_bytes(ppm)
    return node, pixels


def capture_asset(view, evidence, step):
    node, _ = capture(view, evidence, step)
    return node["pid"], node["id"]


def region(node, pixels, x, y, width, height):
    stride = node["rect"]["width"] * 3
    return b"".join(pixels[row * stride + x * 3:row * stride + (x + width) * 3]
                    for row in range(y, y + height))


def check_scene(view, evidence, step):
    def sample():
        node, ppm, pixels = view.photograph()
        width, height = node["rect"]["width"], node["rect"]["height"]
        scene = region(node, pixels, int(width * .24), int(height * .16), int(width * .51), int(height * .47))
        ui = region(node, pixels, 0, 0, width, 20)
        scene_colors = Counter(zip(scene[::3], scene[1::3], scene[2::3]))
        toolbar_colors = Counter(zip(ui[::3], ui[1::3], ui[2::3]))
        # OriginGame 的墙与门分别含两种纯色。允许分数缩放在边界混色。
        scene_visible = all(scene_colors[color] > 2 for color in SCENE_PALETTE)
        if scene_visible and sum(count > 2 for count in toolbar_colors.values()) >= 8:
            return node, ppm

    node, ppm = wait_for(f"visible scene and toolbar in {step}", sample, timeout=15)
    (evidence / f"{step}.ppm").write_bytes(ppm)
    return node


def click(view, x, y):
    view.pointer(x, y, "press")
    view.pointer(x, y, "release")


def replace_text(view, keyboard, value, *, commit=False):
    keyboard(view, key=30, control=True)  # KEY_A
    keyboard(view, text=str(value))
    if commit:
        keyboard(view, key=28)  # KEY_ENTER


def translation(scene):
    nodes = json.loads(scene.read_bytes())["nodes"]
    door = next(node for node in nodes if node["id"].endswith("1003"))
    return json.loads(door["components"][0]["fields"][0]["value"]["json"])[12]


@contextmanager
def deny_scene_write(scene):
    mode = stat.S_IMODE(scene.parent.stat().st_mode)
    scene.parent.chmod(mode & ~0o222)
    try:
        yield
    finally:
        scene.parent.chmod(mode)


def check_overlay_frame(view, evidence, step):
    def sample():
        node, ppm, pixels = view.photograph()
        width, height = node["rect"]["width"], node["rect"]["height"]
        toolbar = region(node, pixels, 0, 0, width, 20)
        scene = region(node, pixels, width // 4, height // 8, width // 2, height // 2)
        colors = Counter(zip(toolbar[::3], toolbar[1::3], toolbar[2::3]))
        if sum(count > 2 for count in colors.values()) >= 8 and not set(SCENE_PALETTE).intersection(
                zip(scene[::3], scene[1::3], scene[2::3])):
            return ppm

    frame = wait_for("visible Editor toolbar without scene geometry", sample, timeout=15)
    (evidence / f"{step}.ppm").write_bytes(frame)


def close_buttons(node, pixels):
    width, height = node["rect"]["width"], node["rect"]["height"]

    def button_color(x, y):
        red, green, blue = pixel(pixels, width, x, y)
        return red < 100 and 95 <= green <= 125 and 150 <= blue <= 190

    previous = None
    start = 0
    # ImGui 的关闭对话框按 Save、Discard、Cancel 顺序画出三个同高按钮。
    for y in range(height // 8, height * 3 // 4):
        row = range(width // 3, width * 2 // 3)
        spans = []
        for blue, group in groupby(row, key=lambda x: button_color(x, y)):
            if blue:
                columns = list(group)
                if 28 <= len(columns) <= 70:
                    spans.append((columns[0], columns[-1]))
        if len(spans) != 3 or any(not 4 <= right[0] - left[1] <= 12 for left, right in zip(spans, spans[1:])):
            previous = None
        elif spans != previous:
            previous, start = spans, y
        elif y - start >= 3:
            return (sum(spans[2]) // 2, y + 2)
    return None


def cancel_close(view, evidence):
    view.control("kill")

    def dialog():
        node, ppm, pixels = view.photograph()
        target = close_buttons(node, pixels)
        return (target, ppm) if target else None

    target, ppm = wait_for("Editor close confirmation with three visible buttons", dialog)
    (evidence / "close-confirmation.ppm").write_bytes(ppm)
    click(view, *target)
    wait_for("Editor close confirmation dismissed", lambda: dialog() is None)


def output_scale(view, scale):
    outputs = json.loads(view.run(["swaymsg", "-r", "-t", "get_outputs"]))
    active = [item for item in outputs if item["active"]]
    if len(active) != 1 or not active[0]["name"].startswith("WL-"):
        raise RuntimeError(f"Expected one nested Wayland output, got {active}")
    name = active[0]["name"]
    view.sway(f'output "{name}" mode --custom 1600x1000')
    view.sway(f'output "{name}" scale {scale}')
    wait_for(f"effective output scale {scale}", lambda: any(
        entry["name"] == name and entry["scale"] == scale
        for entry in json.loads(view.run(["swaymsg", "-r", "-t", "get_outputs"]))))


def controls(view):
    rect = view.require()["window_rect"]
    width, height = rect["width"], rect["height"]
    # 来自 EditorPanels 的默认停靠比例，工具栏和字体使用逻辑像素。
    inspector = int(width * .79)
    points = {"save": (19, 9), "undo": (60, 9), "redo": (101, 9), "play": (145, 9),
              "door": (75, 121), "x-field": (inspector + 44, 92), "search": (60, int(height * .7) + 27),
              "scene": (width // 2, height // 3), "hierarchy": (42, 28),
              "inspector": (inspector + 36, 28)}
    return {name: (rect["x"] + x, rect["y"] + y) for name, (x, y) in points.items()}


def change_door(view, keyboard, points, x):
    click(view, *points["door"])
    click(view, *points["x-field"])
    replace_text(view, keyboard, x, commit=True)


def exercise_font(view, keyboard, evidence, points):
    click(view, *points["search"])
    x, y = points["search"]

    def glyph_mask(node, rgb):
        patch = region(node, rgb, x - 48, y - 6, 22, 12)
        channels = list(zip(patch[::3], patch[1::3], patch[2::3]))
        # Ctrl+A 的蓝色选择背景仍保留上一段文字，不能作为新字形。
        if any(blue > 130 and blue - red > 45 for red, _, blue in channels):
            return None
        mask = tuple(min(color) > 150 for color in channels)
        return mask if sum(mask) > 10 else None

    def outside(node, rgb):
        return region(node, rgb, x + 185, y - 6, 85, 12)

    node, _, pixels = view.photograph()
    outside_before = outside(node, pixels)
    previous = glyph_mask(node, pixels)
    for step, value in zip(("glyphs-first", "glyphs-second", "glyphs-clipped"), GLYPH_SAMPLES):
        replace_text(view, keyboard, value)

        def sample():
            node, ppm, pixels = view.photograph()
            mask = glyph_mask(node, pixels)
            if mask and mask != previous:
                return node, ppm, pixels, mask

        node, ppm, pixels, previous = wait_for(step, sample, timeout=12)
        (evidence / f"{step}.ppm").write_bytes(ppm)
    if outside(node, pixels) != outside_before:
        raise RuntimeError("Asset search glyphs changed pixels outside the input field")
    keyboard(view, key=30, control=True)  # KEY_A
    keyboard(view, key=14)  # KEY_BACKSPACE
    keyboard(view, key=1)  # KEY_ESC


def exercise_editor(view, tools, keyboard, move_pointer, evidence, scene, layout):
    points = controls(view)
    check_scene(view, evidence, "scene-with-ui")
    before = translation(scene)
    initial_bytes = scene.read_bytes()
    change_door(view, keyboard, points, 0.18)
    click(view, *points["undo"])
    click(view, *points["save"])
    if scene.read_bytes() != initial_bytes:
        raise RuntimeError("Undo changed the saved authoring document")
    click(view, *points["redo"])
    click(view, *points["save"])
    wait_for("redo restored the first edit", lambda: translation(scene) == 0.18)
    redo_bytes = scene.read_bytes()
    change_door(view, keyboard, points, 0.16)
    log = evidence / "editor.log"
    save_offset = log.stat().st_size
    with deny_scene_write(scene):
        click(view, *points["save"])
        wait_for_save_failure(log, save_offset)
        capture(view, evidence, "save-failed")
        if scene.read_bytes() != redo_bytes:
            raise RuntimeError("Failed Save changed the authoring document")
    change_door(view, keyboard, points, 0.14)
    click(view, *points["save"])
    wait_for("authoring position updated after failed Save", lambda: translation(scene) == 0.14)
    if before == 0.14:
        raise RuntimeError("Editing fixture started at the saved target position")

    exercise_font(view, keyboard, evidence, points)
    click(view, *points["play"])
    click(view, *points["scene"])
    motion = exercise_door(view, keyboard, evidence, translation(scene), editor=True)
    exercise_pointer(view, tools, keyboard, evidence, points)
    click(view, *points["play"])
    check_scene(view, evidence, "stop-and-restored-pointer")
    node, _, pixels = view.photograph()
    bounds = scene_bounds(node, pixels, True)

    def authoring_pose():
        node, _, pixels = view.photograph()
        pose = measure_door(node, pixels, bounds)
        return pose if door_at(motion[1], pose, 0) else None

    authoring = wait_for("restored authoring door position after Stop", authoring_pose)
    observe_door(view, evidence, "unsaved-door-edit", bounds, authoring, (0.2 - 0.14) / 2,
                 lambda: change_door(view, keyboard, points, 0.2))
    cancel_close(view, evidence)
    check_scene(view, evidence, "close-cancelled")
    if translation(scene) != 0.14:
        raise RuntimeError("Cancel wrote the unsaved document")
    click(view, *points["undo"])

    dock_hierarchy(view, move_pointer, evidence, points)
    view.control("kill")
    if view.process.wait(timeout=15) != 0:
        raise RuntimeError("Editor failed to exit")
    ini = layout.read_text()

    def dock_id(panel):
        match = re.search(rf"\[Window\]\[{panel}\]\n([^\[]+)", ini)
        return re.search(r"DockId=(0x[\dA-F]+)", match[1]) if match else None

    hierarchy, inspector = dock_id("Hierarchy"), dock_id("Inspector")
    if not hierarchy or not inspector or hierarchy[1] != inspector[1]:
        raise RuntimeError("Dragged Hierarchy did not dock with Inspector")
    print(f"Hierarchy and Inspector saved to the same dock: {hierarchy[1]}", flush=True)
    return motion


def dock_hierarchy(view, move_pointer, evidence, points):
    start = points["hierarchy"]
    initial_motion = (start[0] + 34, start[1] + 26)
    undocked = (start[0] + 120, start[1] + 95)
    target = points["inspector"]

    def hierarchy_title(node, pixels):
        rgb = region(node, pixels, start[0] - 20, start[1] - 5, 75, 14)
        return sum(min(color) > 175 for color in zip(rgb[::3], rgb[1::3], rgb[2::3]))

    def dock_preview(node, pixels):
        rgb = region(node, pixels, target[0] - 10, 150, 140, 135)
        return sum(blue > 160 and blue - red > 70 and green > 85
                   for red, green, blue in zip(rgb[::3], rgb[1::3], rgb[2::3])) > 250

    def observe(step, predicate):
        def sample():
            node, ppm, pixels = view.photograph()
            return ppm if predicate(node, pixels) else None

        try:
            image = wait_for(step, sample)
        except TimeoutError:
            capture(view, evidence, f"{step}-timeout")
            raise
        (evidence / f"{step}.ppm").write_bytes(image)

    node, _, pixels = view.photograph()
    initial_title = hierarchy_title(node, pixels)
    if initial_title < 10:
        raise RuntimeError("Hierarchy was not visible before dragging")
    view.pointer(*start)
    wait_for("cursor positioned on the Hierarchy tab", lambda: cursor_visible_at(view, *start, visible=True))
    log = evidence / "editor.log"
    offset = log.stat().st_size
    view.pointer(*start, "press")
    wait_for("accepted Hierarchy drag capture", lambda: re.search(
        r"zwp_confined_pointer_v1[@#]\d+\.confined\(", read_since(log, offset)))
    move_pointer(view, start, initial_motion)
    move_pointer(view, initial_motion, undocked)
    observe("dragged-panel", lambda node, pixels: hierarchy_title(node, pixels) < initial_title / 2)
    move_pointer(view, undocked, target)
    observe("dock-preview", dock_preview)
    view.pointer(*target, "release")
    observe("after-dock", lambda node, pixels: not dock_preview(node, pixels))


def read_since(log, offset):
    with log.open("rb") as stream:
        stream.seek(offset)
        return stream.read().decode(errors="replace")


def wait_for_save_failure(log, offset, timeout=10):
    wait_for("explicit save failure for the authoring scene", lambda:
             "Scene save failed [/Game/scenes/origin.scene]: Could not save the current scene."
             in read_since(log, offset), timeout=timeout)


def cursor_visible_at(view, x, y, *, visible):
    node, _, before = view.photograph()
    under_cursor, _, with_cursor = view.photograph(cursor=True)
    confirmed, _, after = view.photograph()
    if node["rect"] != under_cursor["rect"] or node["rect"] != confirmed["rect"]:
        raise RuntimeError("Foreground changed during cursor observation")
    left, top = max(0, x - 12), max(0, y - 12)
    width = min(node["rect"]["width"] - left, 48)
    height = min(node["rect"]["height"] - top, 48)
    backdrop = region(node, before, left, top, width, height)
    if backdrop != region(node, after, left, top, width, height):
        return False
    cursor_pixels = region(node, with_cursor, left, top, width, height)
    return (cursor_pixels != backdrop) == visible


def exercise_pointer(view, tools, keyboard, evidence, points):
    protocols = view.run(["wayland-info"])
    if not re.search(rb"capabilities:[^\r\n]*\bpointer\b", protocols):
        raise RuntimeError("Nested Wayland seat does not advertise a pointer for lock and cursor verification")
    sx, sy = points["scene"]
    log = evidence / "editor.log"
    def capture_pointer():
        view.pointer(sx, sy)
        wait_for("visible cursor before relative capture", lambda: cursor_visible_at(view, sx, sy, visible=True))
        offset = log.stat().st_size
        view.pointer(sx, sy, "press", button="button3")
        view.pointer(sx, sy, "release", button="button3")

        def acquired():
            diagnostic = read_since(log, offset)
            if "pie-capture=1" not in diagnostic:
                return None
            return re.search(r"(zwp_locked_pointer_v1[@#]\d+)\.locked\(", diagnostic)

        locked = wait_for("PIE relative-pointer ticket and compositor lock", acquired)[1]
        wait_for("cursor hidden under PIE lock", lambda: cursor_visible_at(view, sx, sy, visible=False))
        return locked

    def visible_cursor(step):
        x, y = points["play"]
        view.pointer(x, y)
        wait_for("restored visible cursor at the toolbar", lambda: cursor_visible_at(view, x, y, visible=True))
        node, ppm, _ = view.photograph(cursor=True)
        (evidence / f"{step}.ppm").write_bytes(ppm)
        return node

    locked = capture_pointer()
    offset = log.stat().st_size
    keyboard(view, key=1)  # KEY_ESC
    wait_for(f"Escape releases {locked}", lambda: f"{locked}.destroy(" in read_since(log, offset))
    node = visible_cursor("cursor-restored")
    print(f"Escape released PIE lock {locked}; cursor visible in view {node['id']}", flush=True)

    # Escape 将输入交还编辑器，先点击场景把输入切回仍在运行的 PIE。
    click(view, sx, sy)
    locked = capture_pointer()
    observe_editor_refocus(view, tools, evidence, log, locked)
    visible_cursor("cursor-restored-after-focus")


def observe_editor_refocus(view, tools, evidence, log, locked):
    original = view.require()
    offset = log.stat().st_size
    with launch(["zenity", "--info", "--text=Editor focus test"], tools, evidence, evidence / "focus.log",
                GDK_BACKEND="wayland", GSK_RENDERER="cairo", GTK_USE_PORTAL="0") as other:
        def released_while_unfocused():
            ensure_running(other)
            node = view.find(focused=False)
            if not node or not node["visible"] or node["focused"]:
                return None
            if not any(entry.get("pid") == other.pid and entry.get("app_id") in ("zenity", "org.gnome.Zenity")
                       and entry.get("focused") and entry.get("visible") for entry in view.tree()):
                return None
            diagnostic = read_since(log, offset)
            if f"{locked}.destroy(" in diagnostic:
                return re.search(r"(wl_keyboard[@#]\d+)\.leave\(", diagnostic)

        keyboard = wait_for(f"Editor focus loss releases PIE lock {locked}", released_while_unfocused)[1]
        offset = log.stat().st_size
        view.sway(f"[con_id={original['id']}] focus")
        wait_for("same Editor PID and container regain focus", view.find)
        wait_for("Wayland keyboard focus re-enters the Editor", lambda: f"{keyboard}.enter(" in read_since(log, offset))
        print(f"Focus loss released {locked}; Editor pid {original['pid']} view {original['id']} regained focus",
              flush=True)


@dataclass(frozen=True)
class DoorPose:
    wall: float
    door: float
    wall_width: float
    door_width: float


def pixel(pixels, stride, x, y):
    offset = (y * stride + x) * 3
    return pixels[offset:offset + 3]


def scene_bounds(node, pixels, editor):
    rect = node["window_rect"]
    x, y, width, height = (rect[key] for key in ("x", "y", "width", "height"))
    if not editor:
        return x, y, width, height
    stride = node["rect"]["width"]
    right, bottom = x + width, y + height
    sx, sy = x + width // 2, y + height // 10
    background = pixel(pixels, stride, sx, sy)
    left = sx
    while left > x and pixel(pixels, stride, left - 1, sy) == background:
        left -= 1
    edge = sx
    while edge + 1 < right and pixel(pixels, stride, edge + 1, sy) == background:
        edge += 1
    scene_width = edge - left + 1
    # 靠近右边界的列在作者姿态下不会与门相交。
    sx = left + int(scene_width * .98)
    top = sy
    while top > y and pixel(pixels, stride, sx, top - 1) == background:
        top -= 1
    edge = sy
    while edge + 1 < bottom and pixel(pixels, stride, sx, edge + 1) == background:
        edge += 1
    scene_height = edge - top + 1
    if not (width * .4 < scene_width < width * .8 and height * .5 < scene_height < height * .85):
        raise RuntimeError("Could not identify the central Editor scene viewport")
    return left, top, scene_width, scene_height


def measure_door(node, pixels, bounds):
    x, y, width, height = bounds
    stride = node["rect"]["width"]
    background = pixel(pixels, stride, x + width // 2, y + height // 12)
    # 两条扫描线分别只与固定墙面及 SlidingDoor 相交。
    panels = []
    for row in (y + height * 3 // 8, y + height * 5 // 8):
        textured = [column for column in range(x, x + width)
                    if sum(abs(a - b) for a, b in zip(pixel(pixels, stride, column, row), background)) > 32]
        if len(textured) < width * .035 or len(textured) > width * .6:
            raise RuntimeError("Missing or obstructed reference wall or SlidingDoor")
        panels.append(((textured[0] - x) / width, len(textured) / width))
    return DoorPose(panels[0][0], panels[1][0], panels[0][1], panels[1][1])


def door_at(before, after, displacement):
    return (abs(after.wall - before.wall) <= .012 and abs(after.wall_width - before.wall_width) <= .02
            and abs(after.door_width - before.door_width) <= .02
            and abs(after.door - before.door - displacement) <= .015)


def observe_door(view, evidence, step, bounds, before, displacement, trigger):
    last_pose = None
    last_change = time.monotonic()
    trigger()

    def settled():
        nonlocal last_pose, last_change
        node, ppm, pixels = view.photograph()
        sample = measure_door(node, pixels, bounds)
        now = time.monotonic()
        if sample != last_pose:
            last_pose = sample
            last_change = now
        if door_at(before, sample, displacement) and now - last_change >= .3:
            return sample, ppm
        return None

    after, screenshot = wait_for(f"{step} signed door displacement {displacement:+.4f}", settled, timeout=12)
    (evidence / f"{step}.ppm").write_bytes(screenshot)
    print(f"{step} wall {before.wall:.4f}->{after.wall:.4f}; door {before.door:.4f}->{after.door:.4f}", flush=True)
    return after


def exercise_door(view, keyboard, evidence, author_x, *, editor=False):
    node, pixels = capture(view, evidence, "door-closed")
    bounds = scene_bounds(node, pixels, editor)
    closed = measure_door(node, pixels, bounds)
    # OriginGame 门的局部 X 走程乘门缩放，裁剪空间 [-1,1] 换算为视口比例。
    travel = .42 * .36 / 2
    opened = observe_door(view, evidence, "door-e-open", bounds, closed, travel, lambda: keyboard(view, key=18))  # KEY_E
    if os.environ.get("PANGU_WAYLAND_PHYSICAL_GAMEPAD") != "1":
        print("FaceSouth live acceptance pending a physical gamepad. Fixed-step coverage runs separately.", flush=True)
        return author_x, closed, opened, None
    print(f"Press FaceSouth once on the assigned gamepad for {'PIE' if editor else 'Game'}.", flush=True)
    closed_again = observe_door(view, evidence, "door-face-south-close", bounds, opened, -travel, lambda: None)
    return author_x, closed, opened, closed_again


def compare_door_motion(game, pie):
    game_x, *game_poses = game
    pie_x, *pie_poses = pie
    for label, game_pose, pie_pose in zip(("closed", "E/open", "FaceSouth/closed"), game_poses, pie_poses):
        if game_pose is None and pie_pose is None:
            continue
        if game_pose is None or pie_pose is None or not door_at(game_pose, pie_pose, (pie_x - game_x) / 2):
            raise RuntimeError(f"Game/PIE rendered {label} pose differs: Game {game_pose}, PIE {pie_pose}")
        print(f"Game/PIE rendered {label} pose matches after author position offset", flush=True)


def run_overlay_first_frame(args, tools, evidence, scene):
    evidence.mkdir()
    log = evidence / "editor.log"
    original = scene.read_bytes()
    empty = json.loads(original)
    # 空场景把首帧绘制限制在 Overlay，避免场景管线预先初始化根签名。
    for collection in ("nodes", "placements", "overrides"):
        empty[collection] = []
    try:
        scene.write_text(json.dumps(empty), encoding="utf-8")
        with launch(["stdbuf", "-oL", str(args.editor), "--project", str(args.project), "--edit-scene", "/Game/Scenes/origin.scene"],
                    tools, evidence, log, HOME=str(args.home), XDG_CONFIG_HOME=str(evidence / "config"),
                    PANGU_EDITOR_LAYOUT_PATH=str(evidence / "layout")) as process:
            view = foreground(process, "PanguEditor", tools)
            check_overlay_frame(view, evidence, "first-frame")
            view.control("resize set width 1024 px height 640 px")
            wait_for("Editor resized the empty scene", lambda: (view.require()["window_rect"]["width"],
                                                               view.require()["window_rect"]["height"]) == (1024, 640))
            check_overlay_frame(view, evidence, "after-resize")
            view.control("kill")
            if process.wait(timeout=15) != 0:
                raise RuntimeError(f"Editor with empty scene failed to exit, see {log}")
    finally:
        scene.write_bytes(original)

    # 若当前环境启用了验证层，检查图像获取顺序及 Overlay 的描述符集布局。
    diagnostics = log.read_text(errors="replace")
    if "Adding Vulkan swapchain @ 1024x640" not in diagnostics:
        raise RuntimeError(f"Vulkan swapchain did not resize to 1024x640, see {log}")
    for error in ("non-acquired-swapchain-image-used", "VUID-vkCmdBindDescriptorSets-pDescriptorSets-00358",
                  "VUID-vkCmdDrawIndexed-None-08600"):
        if error in diagnostics:
            raise RuntimeError(f"Vulkan validation reported {error}, see {log}")


@contextmanager
def editor_window(args, tools, evidence, scale):
    evidence.mkdir()
    layout = evidence / "layout"
    with launch(["stdbuf", "-oL", str(args.editor), "--project", str(args.project), "--edit-scene", "/Game/Scenes/origin.scene"],
                tools, evidence, evidence / "editor.log", PANGU_EDITOR_LAYOUT_PATH=str(layout),
                HOME=str(args.home), XDG_CONFIG_HOME=str(evidence / "config"),
                GDK_BACKEND="wayland", GSK_RENDERER="cairo", WAYLAND_DEBUG="client") as process:
        view = foreground(process, "PanguEditor", tools)
        protocols = (evidence.parent / "wayland-protocols.log").read_bytes()
        if scale != 1 and b"interface: 'wp_fractional_scale_manager_v1'" not in protocols:
            raise RuntimeError("Nested Sway lacks fractional-scale support")
        output_scale(view, scale)
        view.control("resize set width 1024 px height 640 px")
        wait_for("Editor content resized", lambda: (view.require()["window_rect"]["width"],
                                                     view.require()["window_rect"]["height"]) == (1024, 640))
        view.control("move position center")
        framebuffer = f"Adding Vulkan swapchain @ {round(1024 * scale)}x{round(640 * scale)}"
        wait_for(f"Editor at scale {scale}: {framebuffer}", lambda: framebuffer in
                 (evidence / "editor.log").read_text(errors="replace"), timeout=20)
        yield view, Path(str(layout) + ".v2.ini")


def run_editor(args, tools, keyboard, move_pointer, evidence, scale, scene, edit):
    with editor_window(args, tools, evidence, scale) as (view, layout):
        if edit:
            return exercise_editor(view, tools, keyboard, move_pointer, evidence, scene, layout)
        else:
            check_scene(view, evidence, "saved-scene-reopened")
            if translation(scene) != 0.14:
                raise RuntimeError("Reopened scene lost the saved transform")
            points = controls(view)
            exercise_font(view, keyboard, evidence, points)
            click(view, *points["door"])
            capture(view, evidence, "hierarchy-picking-after-scale")
            change_door(view, keyboard, points, 0.17)
            click(view, *points["save"])
            wait_for("picked door after fractional resize", lambda: translation(scene) == 0.17)
            click(view, *points["play"])
            click(view, *points["scene"])
            motion = exercise_door(view, keyboard, evidence, translation(scene), editor=True)
            exercise_pointer(view, tools, keyboard, evidence, points)
            click(view, *points["play"])
            check_scene(view, evidence, "scaled-editor-focus-restored")
            view.control("kill")
            if view.process.wait(timeout=15) != 0:
                raise RuntimeError("Editor failed to exit after reopening")
            return motion


def run_candidates(args, tools, keyboard):
    with pinyin_session(tools, args.evidence / "fcitx5") as select:
        for scale in (1.0, 1.25):
            evidence = args.evidence / f"candidates-{scale}"
            with editor_window(args, tools, evidence, scale) as (view, _):
                check_scene(view, evidence, "ready")
                click(view, *controls(view)["search"])
                select()
                exercise_candidates(view, keyboard, evidence)
                view.control("kill")
                if view.process.wait(timeout=15) != 0:
                    raise RuntimeError("Editor failed to exit after IME verification")


def run_game(args, tools, keyboard, evidence, author_x):
    evidence.mkdir()
    with launch(["stdbuf", "-oL", str(args.game), "--scene", "/Game/Scenes/origin.scene"], tools, evidence,
                evidence / "game.log") as process:
        view = foreground(process, "PanguGame", tools)
        wait_for("Game swapchain", lambda: "Adding Vulkan swapchain" in
                 (evidence / "game.log").read_text(errors="replace"), timeout=20)
        motion = exercise_door(view, keyboard, evidence, author_x)
        view.control("kill")
        if process.wait(timeout=15) != 0:
            raise RuntimeError("OriginGame failed to exit")
        return motion


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("editor", type=Path)
    parser.add_argument("project", type=Path)
    parser.add_argument("game", type=Path)
    parser.add_argument("home", type=Path)
    parser.add_argument("evidence", type=Path)
    args = parser.parse_args()
    args.editor = args.editor.resolve(strict=True)
    args.project = args.project.resolve(strict=True)
    args.game = args.game.resolve(strict=True)
    args.home = args.home.resolve(strict=True)
    args.evidence = args.evidence.resolve()
    for tool in ("stdbuf", "zenity"):
        if not shutil.which(tool):
            raise RuntimeError(f"Missing Wayland acceptance tool: {tool}")
    args.evidence.mkdir()
    scene = args.project.parent / "Assets" / "Scenes" / "origin.scene"
    with tempfile.TemporaryDirectory(prefix="pg-", dir=os.environ["XDG_RUNTIME_DIR"]) as runtime:
        with (nested_sway(Path(runtime), args.evidence / "compositor.log", input_tools=True) as tools,
              virtual_keyboard(tools, "".join(GLYPH_SAMPLES)) as keyboard,
              virtual_pointer(tools) as move_pointer):
            failures = []
            game = None
            for name, run in (
                ("overlay-first-frame", lambda: run_overlay_first_frame(
                    args, tools, args.evidence / "overlay-first-frame", scene)),
                ("game", lambda: run_game(args, tools, keyboard, args.evidence / "game", translation(scene))),
                ("scale-1", lambda: run_editor(args, tools, keyboard, move_pointer, args.evidence / "scale-1", 1.0, scene, edit=True)),
                ("scale-1.25", lambda: run_editor(args, tools, keyboard, move_pointer, args.evidence / "scale-1.25", 1.25, scene, edit=False)),
            ):
                try:
                    observed = run()
                    if name == "game":
                        game = observed
                    elif observed is not None and game is not None:
                        compare_door_motion(game, observed)
                except (RuntimeError, TimeoutError, subprocess.SubprocessError) as error:
                    failures.append(f"{name}: {error}")
            if failures:
                raise RuntimeError("\n".join(failures))
            if os.environ.get("PANGU_WAYLAND_FCITX5") == "1":
                run_candidates(args, tools, keyboard)
