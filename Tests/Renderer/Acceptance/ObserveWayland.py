"""在独立的嵌套 Wayland 桌面验证呈现像素、调整窗口尺寸和关闭。"""

import argparse
from contextlib import contextmanager
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time


def wait_for(description, check, timeout=10):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        result = check()
        if result:
            return result
        time.sleep(0.05)
    raise TimeoutError(description)


def ensure_running(process):
    if process.poll() is not None:
        raise RuntimeError(f"{process.args[0]} exited early ({process.returncode})")


def stop_process(process):
    if process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=3)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def command(args, env):
    return subprocess.check_output(args, env=env, timeout=5)


def windows(node):
    yield node
    for child in node["nodes"] + node["floating_nodes"]:
        yield from windows(child)


@contextmanager
def nested_sway(runtime, log_path, *, input_tools=False):
    required = ("sway", "swaymsg", "grim")
    if input_tools:
        required += ("wtype", "wayland-info")
    missing = [tool for tool in required if not shutil.which(tool)]
    if missing:
        raise RuntimeError(f"Missing Wayland acceptance tools: {', '.join(missing)}")
    tools = dict(os.environ)
    tools.pop("LD_DEBUG", None)
    display = tools.get("WAYLAND_DISPLAY")
    if input_tools and not display:
        raise RuntimeError("Set WAYLAND_DISPLAY to the parent Wayland test output")
    parent_display = Path(tools["XDG_RUNTIME_DIR"]) / (display or "wayland-0")
    if not parent_display.is_socket():
        raise RuntimeError(f"Wayland parent socket unavailable: {parent_display}")
    # 使用私有 socket 目录，所有 IPC 命令和取色都只作用于测试桌面。
    tools.update(XDG_RUNTIME_DIR=str(runtime), WAYLAND_DISPLAY=str(parent_display))
    tools.pop("WAYLAND_SOCKET", None)
    tools.pop("SWAYSOCK", None)
    tools.pop("DISPLAY", None)
    config = runtime / "sway.conf"
    config.write_text('xwayland disable\ndefault_border none\n'
                      'for_window [app_id="PanguGame"] floating enable, move position center\n'
                      'for_window [app_id="PanguEditor"] floating enable, move position center\n')
    with open(log_path, "w") as log:
        compositor = subprocess.Popen(
            ["sway", "--unsupported-gpu", "-c", str(config)],
            env=dict(tools, WLR_BACKENDS="wayland", WLR_LIBINPUT_NO_DEVICES="1"),
            stdout=log, stderr=subprocess.STDOUT,
        )
        try:
            def sockets():
                ensure_running(compositor)
                ipc = next(runtime.glob("sway-ipc*.sock"), None)
                display = next((p for p in runtime.glob("wayland-*") if p.is_socket()), None)
                if ipc and display:
                    return str(ipc), display.name

            tools["SWAYSOCK"], tools["WAYLAND_DISPLAY"] = wait_for("nested Wayland compositor", sockets)
            if not input_tools:
                yield tools
                return
            protocols = command(["wayland-info"], tools)
            Path(log_path).with_name("wayland-protocols.log").write_bytes(protocols)
            for interface in ("zwp_virtual_keyboard_manager_v1", "zwlr_screencopy_manager_v1", "wl_seat",
                              "zwp_pointer_constraints_v1", "zwp_relative_pointer_manager_v1"):
                if f"interface: '{interface}'".encode() not in protocols:
                    raise RuntimeError(f"Nested Sway lacks {interface}")
            command(["swaymsg", "-r", "-t", "get_seats"], tools)
            # 保留私有键盘设备，避免各次 wtype 退出时席位丢失键盘焦点。
            with launch(["wtype", "-s", "3600000"], tools, runtime, Path(log_path).with_name("keyboard.log")) as keyboard:
                def keyboard_ready():
                    ensure_running(keyboard)
                    return any(entry["type"] == "keyboard"
                               for entry in json.loads(command(["swaymsg", "-r", "-t", "get_inputs"], tools)))

                wait_for("private virtual keyboard", keyboard_ready)
                yield tools
        finally:
            stop_process(compositor)


def observe(args, runtime):
    with nested_sway(runtime, "wayland-compositor.log") as tools:
        verify_window(args, tools, os.environ.get("LD_DEBUG"))


class Foreground:
    """只允许向本轮启动且已经确认前台身份的原生 Wayland 窗口发送事件。"""

    def __init__(self, process, app_id, tree, run):
        self.process = process
        self.app_id = app_id
        self.tree = tree
        self.run = run
        self.container = None

    def find(self, *, focused=True):
        ensure_running(self.process)
        matches = [node for node in self.tree()
                   if node.get("pid") == self.process.pid and node.get("app_id") == self.app_id
                   and (not focused or (node.get("focused") is True and node.get("visible") is True))
                   and (self.container is None or node["id"] == self.container)]
        if len(matches) == 1:
            return matches[0]
        return None

    def require(self):
        node = self.find()
        if not node:
            raise RuntimeError(f"Unverifiable foreground for {self.app_id} (pid {self.process.pid})")
        self.container = node["id"]
        return node

    def photograph(self, *, cursor=False):
        node = self.require()
        rect = node["rect"]
        width, height = rect["width"], rect["height"]
        if width <= 0 or height <= 0:
            raise RuntimeError("Invalid foreground screenshot geometry")
        geometry = f'{rect["x"]},{rect["y"]} {width}x{height}'
        options = ["-c"] if cursor else []
        screenshot = self.run(["grim", *options, "-g", geometry, "-s", "1", "-t", "ppm", "-"])
        header = f"P6\n{width} {height}\n255\n".encode()
        if not screenshot.startswith(header) or len(screenshot) != len(header) + width * height * 3:
            raise RuntimeError("Invalid foreground screenshot")
        if self.require()["rect"] != rect:
            raise RuntimeError("Unverifiable foreground screenshot after window moved")
        return node, screenshot, screenshot[len(header):]

    def sample_origin(self, points):
        node, _, rgb = self.photograph()
        width, height = node["rect"]["width"], node["rect"]["height"]
        offsets = (3 * ((height * y // 100) * width + width * x // 100) for x, y in points)
        return node["pid"], [rgb[index:index + 3] for index in offsets]

    def key(self, *arguments):
        if any(argument in ("-s", "-d") for argument in arguments):
            raise ValueError("Delayed input requires a fresh foreground check")
        node, _, _ = self.photograph()
        if self.require()["rect"] != node["rect"]:
            raise RuntimeError("Foreground moved before keyboard dispatch")
        self.run(["wtype", *arguments, "-s", "100"])

    def sway(self, action):
        reply = json.loads(self.run(["swaymsg", "-r", action]))
        if not reply or not all(entry["success"] for entry in reply):
            raise RuntimeError(f"Sway command rejected: {action}: {reply}")

    def control(self, action):
        node = self.require()
        self.sway(f'[con_id={node["id"]}] {action}')

    def pointer(self, x, y, action=None, *, button="button1"):
        node, _, _ = self.photograph()
        rect = node["rect"]
        if not (0 <= x < rect["width"] and 0 <= y < rect["height"]):
            raise RuntimeError(f"Pointer target ({x}, {y}) is outside the foreground")
        self.sway(f'seat seat0 cursor set {rect["x"] + x} {rect["y"] + y}')
        if action is not None:
            if self.require()["rect"] != rect:
                raise RuntimeError("Foreground moved after pointer positioning")
            self.sway(f"seat seat0 cursor {action} {button}")


def foreground(process, app_id, tools):
    def run(args):
        return command(args, tools)

    def tree():
        return list(windows(json.loads(run(["swaymsg", "-r", "-t", "get_tree"]))))

    view = Foreground(process, app_id, tree, run)
    try:
        wait_for(f"foreground {app_id}", view.find, timeout=20)
    except TimeoutError as error:
        raise TimeoutError(f"{error} (pid {process.pid}); inspect the product and compositor logs") from error
    view.require()
    return view


@contextmanager
def launch(arguments, tools, cwd, log_path, **environment):
    with open(log_path, "wb") as log:
        process = subprocess.Popen(arguments, env=dict(tools, **environment), cwd=cwd,
                                   stdout=log, stderr=subprocess.STDOUT)
        try:
            yield process
        finally:
            stop_process(process)


def verify_retained(sample, reject_captures, resize, control, read_log):
    points = ((28.5, 60), (74, 60), (46, 60), (5.5, 10))
    colors = ("e82d1c", "36d28f", "ffb433", "000000")
    initial = (720, 480)
    resized = (560, 360)
    panel = (63.25, 50)

    def moved_points(camera_x):
        def project(scale_x, offset_x, offset_y, x, y):
            clip_x = scale_x * x + offset_x + camera_x
            clip_y = 0.45 * y + offset_y
            return 50 * (1 + clip_x), 50 * (1 - clip_y)

        # 从局部坐标独立投影新前景独占区、新重叠区、后景独占区、旧前景独占区与旧重叠区。
        return (project(0.4, -0.45, 0.45, 0.2, 0.4),
                project(0.4, -0.45, 0.45, 0.8, -0.7),
                project(0.45, 0.2, 0, 0.28 / 0.45, -0.2 / 0.45),
                project(0.4, -0.2, 0, -0.575, -0.2 / 0.45),
                project(0.4, -0.2, 0, 0.3, -0.2 / 0.45))

    def pixels(description, size, positions=points, expected=colors):
        view, actual = wait_for(description, lambda: sample(size, positions, expected, 4), timeout=20)
        print(f"{description}: {size[0]}x{size[1]} sway-view={view} sRGB {actual}", flush=True)
        return view

    def signal(name):
        Path(name).touch()

    def uploads():
        return sorted(re.findall(r"Scene mesh uploaded: scene=(\d+) member=(\S+)", read_log()))

    view = pixels("initial retained scene", initial)
    timing = wait_for("60 stable GPU samples", lambda: re.search(
        r"TVB2 GPU mean size=720x480 quality=TVB2-1x samples=60[^\n]+", read_log()), timeout=30)
    print(timing.group(), flush=True)
    reject_captures(initial, points, colors)
    initial_uploads = uploads()
    if len(initial_uploads) != 3 or len(set(initial_uploads)) != 3:
        raise RuntimeError(f"Initial mesh registrations: {initial_uploads}")
    resize()
    if pixels("resized retained scene", resized) != view or uploads() != initial_uploads:
        raise RuntimeError("Resize replaced the window or uploaded retained resources")
    signal("reopen")
    wait_for("device reopen", lambda: "scene reopened" in read_log())
    if pixels("reopened retained scene", resized) != view or uploads() != sorted(initial_uploads * 2):
        raise RuntimeError("Reopen replaced the window or did not restore the same mesh registrations")
    signal("reopen-camera")
    pixels("reopened shifted view", resized, ((3.5, 60), (49, 60), (21, 60), (5.5, 10)))
    signal("reopen-camera-reset")
    pixels("reopened original view", resized)

    control("resize set width 720 px height 480 px")
    pixels("original size restored", initial)

    moved_original = moved_points(0)
    moved_shifted = moved_points(-0.5)
    moved_colors = ("36d28f", "36d28f", "36d28f", "000000", "1e5bde")
    deleted_colors = ("000000", "1e5bde", "36d28f", "000000", "1e5bde")
    signal("move")
    pixels("moved tile front in original view", initial, moved_original, moved_colors)
    signal("camera")
    pixels("moved tile front in shifted view", initial, moved_shifted, moved_colors)
    signal("small")
    pixels("small direct raster in shifted view", initial, ((38.25, 50), panel), ("ffb433", "000000"))
    Path("camera").unlink()
    pixels("small direct raster in original view", initial, (panel, (62.25, 50), points[1], (37.25, 50)),
           ("ffb433", "36d28f", "36d28f", "000000"))
    Path("small").unlink()
    pixels("restored moved tile front", initial, moved_original, moved_colors)
    signal("delete-front")
    pixels("World deletion reveals back in original view", initial, moved_original, deleted_colors)
    signal("camera")
    pixels("World deletion reveals back in shifted view", initial, moved_shifted, deleted_colors)
    signal("reset-camera")
    pixels("original view after deletion", initial, moved_original, deleted_colors)

    stages = (
        ("empty", (panel, points[1], points[2]), ("000000", "000000", "000000")),
        ("bin-tail", ((86.5, 53.75), (95, 53.75)), ("ffb433", "000000")),
        ("direct-scene", points, ("000000", "36d28f", "1e5bde", "000000")),
        ("legacy-triangle", ((50, 50), (90, 10)), ("ff0000", "000000")),
        ("legacy-mesh", ((75, 50), (50, 50)), ("00ff00", "000000")),
    )
    for action, positions, expected in stages:
        signal(action)
        pixels(action, initial, positions, expected)
        if action in ("empty", "legacy-triangle"):
            if sample(initial, points, colors, 4):
                raise RuntimeError(f"Accepted {action} as retained geometry")
            print(f"Rejected {action} as retained geometry", flush=True)


def verify_triangle_swapchains(log):
    # 驱动可在尺寸不变时要求重挂。每条重挂记录只解释紧随其后的一次创建。
    sizes = []
    pending = False
    for event in re.finditer(r"Adding Vulkan swapchain @ (\d+x\d+)|Vulkan reattach after VK_SUBOPTIMAL_KHR", log):
        size = event[1]
        if size is None:
            if not sizes or pending:
                raise RuntimeError("Unexpected Vulkan reattach sequence")
            pending = True
        else:
            if not pending or size != sizes[-1]:
                sizes.append(size)
            pending = False
    if pending or sizes != ["720x480", "560x360"]:
        raise RuntimeError(f"Unexpected triangle swapchains after accounting for VK_SUBOPTIMAL_KHR: {sizes}")


def verify_window(args, tools, loader_debug):
    app_env = dict(tools)
    if args.loader_trace:
        app_env.pop("LD_LIBRARY_PATH", None)
    if args.loader_trace or loader_debug:
        app_env["LD_DEBUG"] = "libs" if args.loader_trace else loader_debug
    target = args.target
    triangle = target == "FirstTriangle"
    transformed = target == "MeshTransform"
    indexed = target == "IndexedMesh" or transformed
    retained = target == "ScenePresentation"
    label = "scene" if retained else "indexed-mesh" if indexed else "first-triangle" if triangle else "first-frame"
    initial = (720, 480)
    resized = (560, 360)
    # stderr 由外层部署验收读取，用于核对应用实际加载的 Pangu 模块。
    progress = Path(f"{label}.stdout")
    with progress.open("w") as stream, open(args.loader_trace or os.devnull, "w") as trace:
        command_line = [args.executable]
        if args.project:
            command_line.extend(["--project", args.project])
        if args.scene:
            command_line.extend(["--scene", args.scene])
        app = subprocess.Popen(command_line, env=app_env, stdout=stream, stderr=trace if args.loader_trace else None)
        try:
            def view_for(pid):
                tree = json.loads(command(["swaymsg", "-r", "-t", "get_tree"], tools))
                return next((w for w in windows(tree) if w.get("pid") == pid
                             and w.get("app_id") == "PanguGame"
                             and (not retained or w.get("focused"))), None)

            def capture(size, positions, source_pid):
                view = view_for(source_pid)
                if not view:
                    return None
                rect = view["rect"]
                if (rect["width"], rect["height"]) != size:
                    return None
                width, height = size
                geometry = f'{rect["x"]},{rect["y"]} {width}x{height}'
                ppm = command(["grim", "-g", geometry, "-s", "1", "-t", "ppm", "-"], tools)
                header = f"P6\n{width} {height}\n255\n".encode()
                if not ppm.startswith(header) or len(ppm) != len(header) + width * height * 3:
                    return None
                if retained:
                    confirmed = view_for(source_pid)
                    if not confirmed or confirmed["id"] != view["id"] or confirmed["rect"] != rect:
                        return None
                colors = []
                for x, y in positions:
                    offset = len(header) + (width * int(height * y / 100) + int(width * x / 100)) * 3
                    colors.append(ppm[offset:offset + 3])
                return view["id"], view["pid"], colors

            def match(frame, expected_pid, expected, tolerance):
                if frame is None or frame[1] != expected_pid:
                    return None
                window, _, colors = frame
                if all(abs(a - b) <= tolerance for color, wanted in zip(colors, expected, strict=True)
                       for a, b in zip(color, bytes.fromhex(wanted), strict=True)):
                    return window, " ".join(f"#{color.hex().upper()}" for color in colors)

            def sample(size, positions, expected, tolerance):
                ensure_running(app)
                if not args.shader_color and f"Adding Vulkan swapchain @ {size[0]}x{size[1]}" not in progress.read_text():
                    return None
                return match(capture(size, positions, app.pid), app.pid, expected, tolerance)

            def reject_captures(size, positions, expected):
                with tempfile.TemporaryDirectory(prefix="other-window-", dir=".") as directory:
                    cwd = Path(directory)
                    (cwd / "observe-scenes").touch()
                    if Path("reverse-order").exists():
                        (cwd / "reverse-order").touch()
                    other = subprocess.Popen([str(Path(args.executable).resolve()), *command_line[1:]],
                                             cwd=cwd, env=app_env, stdout=subprocess.DEVNULL)
                    try:
                        def other_frame():
                            ensure_running(other)
                            frame = capture(size, positions, other.pid)
                            return frame if match(frame, other.pid, expected, 4) else None

                        frame = wait_for("matching pixels from a distinct Wayland window", other_frame)
                        if match(frame, app.pid, expected, 4):
                            raise RuntimeError("Accepted pixels captured from another Wayland test window")
                        print("Rejected matching pixels captured from another Wayland test window", flush=True)
                        (cwd / "stop").touch()
                        if other.wait(timeout=10) != 0:
                            raise RuntimeError("The other Wayland test window did not close normally")
                        wait_for("retired Wayland window", lambda: view_for(other.pid) is None)
                        missing = capture(size, positions, other.pid)
                        if missing is not None or match(missing, app.pid, expected, 4):
                            raise RuntimeError("Expected no capturable image from the retired Wayland test window")
                        print("Rejected missing pixels after the other Wayland window retired", flush=True)
                    finally:
                        stop_process(other)

            def control(action):
                reply = json.loads(command(["swaymsg", "-r", f"[pid={app.pid}] {action}"], tools))
                if not reply or not all(item["success"] for item in reply):
                    raise RuntimeError(f"sway {action}: {reply}")

            def resize():
                control(f"resize set width {resized[0]} px height {resized[1]} px")

            if retained:
                verify_retained(sample, reject_captures, resize, control, progress.read_text)
                wait_for("120 present requests", lambda: "scene present-request-progress=120\n" in progress.read_text())
                Path("stop").touch()
                if app.wait(timeout=10) != 0:
                    raise RuntimeError(f"Scene project exited with {app.returncode}")
                if not re.search(r"scene present-requests=[1-9]\d* skipped=\d+ failures=0", progress.read_text()):
                    raise RuntimeError("Missing retained scene shutdown summary")
                return

            if args.shader_color:
                wanted = "ff0000" if args.shader_color == "Red" else "00ff00"
                _, pixels = wait_for(
                    "project shader color",
                    lambda: sample(initial, [(25, 40), (25, 60), (75, 40)], [wanted, wanted, "000000"], 4),
                )
                print(f"{args.project or args.executable}: {pixels}", flush=True)
                control("kill")
                if app.wait(timeout=8) != 0:
                    raise RuntimeError(f"Project shader fixture exited with {app.returncode}")
                if args.loader_trace:
                    print("Project shader fixture exit 0")
                return
            if indexed:
                positions = ((31.25, 31.25), (68.75, 68.75), (5, 5))
                colors = ("00BC00", "BC0000", "000000")
                first, pixels = wait_for("indexed quad", lambda: sample(initial, positions, colors, 4))
                print(f"Initial indexed quad: {pixels}")
                if transformed:
                    stages = (
                        ("rotate", ((55, 37.5),), ("CB0000",)),
                        ("perspective", ((82.5, 50), (70, 50)), ("000000", "9C0000")),
                        ("left", ((32.5, 57.5), (82.5, 57.5)), ("BC0000", "000000")),
                    )
                    for signal, positions, colors in stages:
                        Path(signal).touch()
                        _, pixels = wait_for(signal, lambda: sample(initial, positions, colors, 4))
                        print(f"{signal}: {pixels}")
                resize()
                if transformed:
                    Path("right").touch()
                    colors = ("000000", "BC0000")
                second, pixels = wait_for("resized quad", lambda: sample(resized, positions, colors, 4))
                print(f"Resized indexed quad: {pixels}")
                Path("reopen").touch()
                wait_for("reopened device", lambda: "indexed-mesh reopened" in progress.read_text())
                if transformed:
                    positions = ((31.25, 31.25), (68.75, 68.75), (5, 5))
                    colors = ("00BC00", "BC0000", "000000")
                third, pixels = wait_for("reopened quad", lambda: sample(resized, positions, colors, 4))
                print(f"Reopened indexed quad: {pixels}")
                if first != second or second != third:
                    raise RuntimeError("The indexed mesh run replaced the Wayland view")
            elif triangle:
                positions = ((25, 40), (25, 60), (75, 40), (75, 60))
                initial_colors = ("6C6CDA", "A0A095", "000000", "000000")
                updated_colors = ("000000", "000000", "6CDA6C", "A095A0")
                window, pixels = wait_for("initial triangle pixels", lambda: sample(initial, positions, initial_colors, 4))
                print(f"Initial: {initial[0]}x{initial[1]} sway-view={window} sRGB {pixels}")
                Path("second-triangle").touch()
                updated_window, pixels = wait_for("same-size triangle update", lambda: sample(initial, positions, updated_colors, 4))
                print(f"Updated: {initial[0]}x{initial[1]} sway-view={updated_window} sRGB {pixels}")
                resize()
                resized_window, pixels = wait_for("resized triangle pixels", lambda: sample(resized, positions, updated_colors, 4))
                print(f"Resized: {resized[0]}x{resized[1]} sway-view={resized_window} sRGB {pixels}")
                if window != updated_window or window != resized_window:
                    raise RuntimeError("The triangle update or resize replaced the Wayland view")
            else:
                center = ((50, 50),)
                wait_for("720x480 #3f99c8", lambda: sample(initial, center, ("3f99c8",), 0))
                resize()
                # 先确认窗口在新尺寸下继续呈现第一种颜色，再触发换色。
                wait_for("560x360 #3f99c8", lambda: sample(resized, center, ("3f99c8",), 0))
                Path("second-color").touch()
                wait_for("560x360 #ff0000", lambda: sample(resized, center, ("ff0000",), 0))
                print("Wayland: 720x480 #3F99C8 -> 560x360 #FF0000")

            # 装载追踪和嵌套合成器会降低持续呈现速率，仍以实际请求数验收。
            wait_for("120 present requests", lambda: f"{label} present-request-progress=120\n" in progress.read_text(), timeout=15)
            control("kill")  # 对原生 xdg_toplevel 发送 close。
            if app.wait(timeout=8) != 0:
                raise RuntimeError(f"{target} exit code {app.returncode}")
            log = progress.read_text()
            if triangle:
                verify_triangle_swapchains(log)
            requests = re.findall(rf"{label} present-request-progress=(\d+)", log)
            print(f"{target}: {requests[-1]} present requests; compositor close verified; exit 0")
        finally:
            stop_process(app)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="pg-", dir=os.environ["XDG_RUNTIME_DIR"]) as directory:
        parser = argparse.ArgumentParser()
        parser.add_argument("executable")
        parser.add_argument("target", nargs="?", default="FirstFrame")
        parser.add_argument("--loader-trace")
        parser.add_argument("--project")
        parser.add_argument("--scene")
        parser.add_argument("--shader-color", choices=["Red", "Green"])
        observe(parser.parse_args(), Path(directory))
