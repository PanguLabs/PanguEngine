"""隔离的 Wayland 实窗恢复验收，仅驱动独立测试宿主。"""

import argparse
from collections import Counter
import os
from pathlib import Path
import re
import tempfile

import ObserveWaylandEditor as editor


def recover(view, evidence, action, index):
    log = evidence / "editor.log"
    offset = log.stat().st_size
    (evidence / f"{action}-{index}").touch(exist_ok=False)

    def confirmed():
        view.require()
        match = re.search(rf"PG recovery {action}-{index} device=(\d+)->(\d+) valid=(true|false)",
                          editor.read_since(log, offset))
        if match and match[3] != "true":
            raise RuntimeError(match[0])
        return match

    result = editor.wait_for(f"present after {action}-{index}", confirmed, timeout=20)
    old, new = int(result[1]), int(result[2])
    if not old or (new <= old if action == "device" else new != old):
        raise RuntimeError(result[0])
    print(result[0], flush=True)
    return new


def exercise(view, keyboard, evidence, scene, rounds):
    points = editor.controls(view)
    original = scene.read_bytes()
    delta = (.07 - editor.translation(scene)) / 2
    node, pixels = editor.capture(view, evidence, "baseline")
    bounds = editor.scene_bounds(node, pixels, True)
    initial = editor.measure_door(node, pixels, bounds)

    def click(name):
        editor.click(view, *points[name])

    def pose(step, before, distance, trigger=lambda: None):
        return editor.observe_door(view, evidence, step, bounds, before, distance, trigger)

    edited = pose("unsaved", initial, delta, lambda: editor.change_door(view, keyboard, points, .07))
    click("search")
    x, y = points["search"]

    def glyphs():
        node, _, rgb = view.photograph()
        patch = editor.region(node, rgb, x - 48, y - 6, 22, 12)
        return tuple(min(color) > 150 for color in zip(patch[::3], patch[1::3], patch[2::3]))

    # 两个按键可能分帧到达。分别确认两个字的笔画，排除只显示“中”和插入光标的过渡帧。
    def complete_text():
        mask = glyphs()
        if all(sum(mask[row * 22 + col] for row in range(12) for col in columns) > 10
               for columns in (range(1, 10), range(12, 21))):
            return mask

    editor.replace_text(view, keyboard, "中文")
    mask = editor.wait_for("both Chinese glyphs", complete_text)
    editor.capture(view, evidence, "before-edit-restart")
    recover(view, evidence, "device", 1)
    pose("recovered-edit", edited, 0)
    editor.wait_for("restored Chinese glyphs", lambda: glyphs() == mask)
    pose("undo", edited, -delta, lambda: click("undo"))
    pose("redo", initial, delta, lambda: click("redo"))
    click("play")
    click("scene")
    travel = .42 * .36 / 2
    opened = pose("open", edited, travel, lambda: keyboard(view, key=18))
    for index in range(2, rounds + 2):
        recover(view, evidence, "device", index)
    pose("recovered-play", opened, 0)
    device = recover(view, evidence, "surface", rounds + 2)
    pose("reattached", opened, 0)
    for command, size in (("resize set width 960 px height 600 px", "960x600"),
                          ("fullscreen enable", "1600x1000"), ("fullscreen disable", "960x600"),
                          ("resize set width 1024 px height 640 px", "1024x640")):
        log = evidence / "editor.log"
        offset = log.stat().st_size
        view.control(command)
        editor.wait_for(command, lambda: f"Adding Vulkan swapchain @ {size}" in editor.read_since(log, offset))
        editor.check_scene(view, evidence, command.split()[0] + size)
    click("scene")
    pose("input-restored", opened, -travel, lambda: keyboard(view, key=18))
    pose("stopped", edited, 0, lambda: click("play"))
    if scene.read_bytes() != original:
        raise RuntimeError("Recovery wrote the unsaved document")
    click("save")
    editor.wait_for("saved restored edit", lambda: editor.translation(scene) == .07)
    view.control("kill")
    if view.process.wait(timeout=15):
        raise RuntimeError("Editor failed to exit")
    return device


def audit(evidence, devices, generation):
    log = (evidence / "Recovery/editor.log").read_text(errors="replace")
    windows = re.findall(rf"PG retired native window=(\d+) device={generation}\b", log)
    if len(windows) != 2 or len(set(windows)) != 2:
        raise RuntimeError(f"Expected two retired Wayland windows on device {generation}, got {windows}")
    if log.count('Inserted device layer "VK_LAYER_KHRONOS_validation"') != devices or re.search(
            r"Validation Error|VUID-|UNASSIGNED-|VK_ERROR_DEVICE_LOST|VK_ERROR_SURFACE_LOST_KHR", log):
        raise RuntimeError("Missing validation layer or Vulkan diagnostic, see Recovery/editor.log")
    calls = Counter()
    results = Counter()
    with (evidence / "api.log.txt").open(errors="replace") as trace:
        for line in trace:
            if not line.startswith("vk"):
                continue
            name = line.partition("(")[0]
            calls[name] += 1
            if " returns VkResult " in line:
                status = line.split(" returns VkResult ")[1].split()[0]
                if status.startswith("VK_ERROR_") and status != "VK_ERROR_OUT_OF_DATE_KHR":
                    raise RuntimeError(line)
                if name in ("vkQueuePresentKHR", "vkAcquireNextImageKHR", "vkAcquireNextImage2KHR"):
                    results[name, status] += 1
    for kind, destroy, minimum in (("Device", "Device", devices), ("WaylandSurfaceKHR", "SurfaceKHR", devices + 3),
                                   ("SwapchainKHR", "SwapchainKHR", devices + 3)):
        count = calls["vkCreate" + kind]
        if count < minimum or count != calls["vkDestroy" + destroy] or (kind == "Device" and count != devices):
            raise RuntimeError(f"Unexpected {kind} lifetime count {count}, see api.log.txt")
        print(f"{kind} created and destroyed {count} times")
    if results["vkQueuePresentKHR", "VK_SUCCESS"] < devices:
        raise RuntimeError("Missing successful presentation in Vulkan API trace")
    print(f"Native windows {windows}, Vulkan results {results}", flush=True)


def verify(args, rounds):
    if args.editor.resolve(strict=True).name != "PanguEditorRecoveryTests":
        raise RuntimeError("GPU recovery requires the standalone PanguEditorRecoveryTests host")
    evidence = args.evidence / "Recovery"
    with tempfile.TemporaryDirectory(prefix="pg-", dir=os.environ["XDG_RUNTIME_DIR"]) as runtime:
        with editor.nested_sway(Path(runtime), args.evidence / "sway.log", input_tools=True) as tools, \
                editor.virtual_keyboard(tools, "".join(editor.GLYPH_SAMPLES)) as keyboard:
            tools = dict(tools, VK_LOADER_DEBUG="layer",
                         VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation:VK_LAYER_LUNARG_api_dump",
                         VK_APIDUMP_DETAILED="false", VK_APIDUMP_LOG_FILENAME=str(args.evidence / "api.log"))
            with editor.editor_window(args, tools, evidence, 1.0) as (view, _):
                editor.check_scene(view, evidence, "initial")
                device = exercise(view, keyboard, evidence, args.project.parent / "Assets/Scenes/origin.scene.json", rounds)
    audit(args.evidence, rounds + 2, device)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for name in ("editor", "project", "home", "evidence"):
        parser.add_argument(name, type=Path)
    parser.add_argument("rounds", type=int, choices=range(1, 101))
    options = parser.parse_args()
    options.evidence.mkdir()
    verify(options, options.rounds)
