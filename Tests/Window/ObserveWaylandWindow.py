"""在私有 Wayland 桌面验证部署后的 Game。"""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "Renderer" / "Acceptance"))
from ObserveWayland import ensure_running, foreground, launch, nested_sway, wait_for


INITIAL_MATERIAL = ("e82d1c", "ffb433")
CHANGED_MATERIAL = ("1e5bde", "36d28f")


def extent(node):
    content = node["window_rect"]
    return content["width"], content["height"]


def geometry(view, title, size):
    def matches():
        node = view.require()
        return node if node["name"] == title and extent(node) == size else None

    node = wait_for(f"{title} {size}", matches)
    print(f"{title}: content={size}, container={node['id']}", flush=True)


def material_frame(node, pixels, expected):
    rect = node["window_rect"]
    stride = node["rect"]["width"] * 3
    left, right = (bytes.fromhex(color) for color in expected)
    background = bytes(3)
    # 中心采样点落在贴图右半边，与右侧采样点颜色相同。
    positions = ((.33, .36, left), (.50, .50, right), (.67, .64, right),
                 (.11, .11, background), (.88, .88, background))
    for x, y, color in positions:
        offset = (rect["y"] + int(rect["height"] * y)) * stride + (rect["x"] + int(rect["width"] * x)) * 3
        pixel = pixels[offset:offset + 3]
        if len(pixel) != 3 or any(abs(channel - wanted) > 4 for channel, wanted in zip(pixel, color)):
            return False
    return True


def frame(view, evidence, name, expected):
    def matches():
        node, image, pixels = view.photograph()
        return image if material_frame(node, pixels, expected) else None

    left, right = expected
    image = wait_for(f"{name} panel left #{left} and right #{right} over black background", matches, timeout=20)
    (evidence / f"{name}.ppm").write_bytes(image)


def event_after(trace, start, event):
    return next((index + 1 for index in range(start, len(trace)) if trace[index] == event), None)


def counters(trace):
    return trace.count("window-stepped"), trace.count("window-presented")


def advancing(trace, start, *, unfocused=False):
    since = trace[start:]
    if unfocused and any(event in since for event in ("window-suspended", "window-restored")):
        raise RuntimeError("Visible, unfocused Game entered native suspension")
    steps, presents = counters(since)
    return (steps, presents) if steps and presents else None


def verify_pause(trace, suspended, restored=None):
    if restored is not None and event_after(trace, suspended, "window-restored") != restored:
        raise RuntimeError("Game restored before the compositor showed the window")
    paused = trace[suspended:] if restored is None else trace[suspended:restored - 1]
    if "window-restored" in paused or counters(paused) != (0, 0):
        raise RuntimeError("Game restored, simulated or presented during native suspension")


def observe_unfocused(view, tools, evidence, trace):
    if not shutil.which("zenity"):
        raise RuntimeError("Missing Wayland acceptance tool: zenity")
    start = len(trace())
    with launch(["zenity", "--info", "--text=Window focus test"], tools, evidence, evidence / "focus.log",
                GDK_BACKEND="wayland", GSK_RENDERER="cairo", GTK_USE_PORTAL="0") as other:
        def focused_elsewhere():
            ensure_running(other)
            return any(node.get("pid") == other.pid and node.get("app_id") in ("zenity", "org.gnome.Zenity")
                       and node.get("focused") is True and node.get("visible") is True for node in view.tree())

        def progress():
            node = view.find(focused=False)
            if not focused_elsewhere() or not node or not node["visible"] or node["focused"]:
                return None
            events = trace()
            lost = event_after(events, start, "window-focus-lost")
            if lost is not None:
                advancing(events, start, unfocused=True)
                return advancing(events, lost)

        steps, presents = wait_for("simulation and presentation while visibly unfocused", progress)
        print(f"Visible focus loss: steps=+{steps} presents=+{presents}", flush=True)
    if not view.find(focused=False):
        raise RuntimeError("Game window disappeared after ordinary focus loss")
    view.sway(f"[con_id={view.container}] focus")
    wait_for("Game regains focus", view.find)


def observe_scratchpad(view, evidence, trace):
    protocols = (evidence.parent / "wayland-protocols.log").read_text()
    xdg = re.search(r"interface: 'xdg_wm_base',\s+version:\s+(\d+)", protocols)
    supports_suspend = xdg is not None and int(xdg[1]) >= 6
    start = len(trace())
    view.control("move scratchpad")

    def hidden():
        node = view.find(focused=False)
        return node and not node["visible"] and not node["focused"]

    wait_for("Game is hidden and unfocused", hidden)
    if supports_suspend:
        suspended = wait_for("native Game suspension", lambda: event_after(trace(), start, "window-suspended"))
        time.sleep(0.5)
        before_show = trace()
        verify_pause(before_show, suspended)
        steps, presents = counters(before_show)
        print(f"Native suspension: steps={steps} presents={presents}, both unchanged while hidden", flush=True)
    else:
        version = xdg[1] if xdg else "unavailable"
        print(f"Native suspension and resumption unverified: xdg_wm_base {version}, requires v6.", flush=True)

    view.sway(f"[con_id={view.container}] scratchpad show")
    wait_for("restored Game", view.find)
    if supports_suspend:
        restored = wait_for("native Game resumption",
                            lambda: event_after(trace(), len(before_show), "window-restored"))
        verify_pause(trace(), suspended, restored)
    start = len(trace())
    (evidence / "restored-frame").touch()
    steps, presents = wait_for("fresh Game simulation and presentation after showing the window",
                              lambda: advancing(trace(), start))
    frame(view, evidence, "restored", CHANGED_MATERIAL)
    print(f"After showing Game: steps=+{steps} presents=+{presents}, new material visible", flush=True)


def run_game(executable, evidence, tools, title, size, extra=(), exercise=False):
    evidence.mkdir(parents=True)
    (evidence / "observe-window").touch()
    (evidence / "observe-window-scene").touch()
    log = evidence / "game.log"
    environment = {"PANGU_TRACE_WINDOW_EVENTS": "1"} if exercise else {}
    with launch([str(executable), "--scene", "/Game/Scenes/window.scene", *extra], tools, evidence, log,
                **environment) as game:
        view = foreground(game, "PanguGame", tools)
        geometry(view, title, size)
        frame(view, evidence, "initial", INITIAL_MATERIAL)

        def trace():
            ensure_running(game)
            return log.read_text(errors="replace").split("\n")[:-1]

        def request(name):
            view.require()
            view.photograph()
            (evidence / name).touch()

            def terminal():
                ensure_running(game)
                return re.search(rf"^request={name} id=\d+ terminal=\d+ confirmed=(\w+).*$",
                                 log.read_text(errors="replace"), re.MULTILINE)

            result = wait_for(f"window request {name}", terminal)
            if result[1] != "true":
                raise RuntimeError(result[0])
            print(result[0], flush=True)

        if exercise:
            view.control("resize set width 864 px height 512 px")
            geometry(view, title, (864, 512))
            request("title")
            geometry(view, "Window Game", (864, 512))
            request("borderless")
            wait_for("compositor fullscreen", lambda: view.require()["fullscreen_mode"] != 0)
            frame(view, evidence, "fullscreen", CHANGED_MATERIAL)
            request("windowed")
            wait_for("compositor windowed", lambda: view.require()["fullscreen_mode"] == 0)
            geometry(view, "Window Game", (864, 512))
            request("size")
            geometry(view, "Window Game", (800, 600))
            frame(view, evidence, "resized", INITIAL_MATERIAL)
            observe_unfocused(view, tools, evidence, trace)
            node = view.require()
            view.pointer(node["rect"]["width"] // 2, node["rect"]["height"] // 2)
            request("capture")
            observe_scratchpad(view, evidence, trace)
            request("release")
            view.pointer(400, 300)
            request("relative")
            request("absolute")
            print("Wayland position is compositor-owned. Checked content extent, mode and scratchpad visibility.",
                  flush=True)
        view.control("kill")
        if game.wait(timeout=15) != 0:
            raise RuntimeError(f"Game failed to close: {log}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("phase", choices=("Default", "Configured"))
    args = parser.parse_args()
    args.executable = args.executable.resolve(strict=True)
    args.evidence = args.evidence.resolve()
    args.evidence.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="pg-", dir=os.environ["XDG_RUNTIME_DIR"]) as runtime:
        with nested_sway(Path(runtime), args.evidence / "compositor.log", input_tools=True) as tools:
            if args.phase == "Default":
                run_game(args.executable, args.evidence / "default", tools, "Pangu Application", (720, 480))
            else:
                failures = []
                for case, size, extra in (("configured", (960, 540), ()), ("override", (880, 540), ("--width", "880")),
                                          ("repeat", (960, 540), ())):
                    try:
                        run_game(args.executable, args.evidence / case, tools, "Window Fixture", size, extra,
                                 exercise=case == "configured")
                    except (RuntimeError, TimeoutError, subprocess.SubprocessError) as error:
                        failures.append(f"{case}: {error}")
                if failures:
                    raise RuntimeError("\n".join(failures))
