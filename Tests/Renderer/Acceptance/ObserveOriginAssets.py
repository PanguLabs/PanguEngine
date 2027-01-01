"""只观察本进程启动的部署副本。各平台共用阶段、取色、反例和退出条件。"""

import argparse
from collections import Counter
import contextlib
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from ObserveWayland import ensure_running, foreground, launch, nested_sway, wait_for


# 每个面板在两个色块内取样。门左、右边界各有一个位置只在一种姿态下可见。
POINTS = [(16, 46), (34, 46), (58, 72), (68, 72), (76, 72), (84, 72), (93, 72), (5, 10)]
RETAINED = [(28, 60), (74, 60), (46, 60), (5, 10)]
PALETTE = dict(r="e82d1c", a="ffb433", b="1e5bde", g="36d28f", k="000000", w="ffffff")
PHASES = {"initial": "rabbggkk", "moved": "rakbbggk", "updated": "rakrraak",
          "rejected": "rakrraak", "reopened": "rakrraak", "repacked": "rakrraak",
          "rollback": "rakbbggk"}


def matches(capture, pid, previous, expected):
    owner, frame, colors = capture
    return (owner == pid and frame > previous and len(colors) == len(expected)
            and all(len(color) == 3 and all(abs(a - b) <= 4 for a, b in zip(color, bytes.fromhex(PALETTE[key])))
                    for color, key in zip(colors, expected)))


def check_rejections():
    frame = (101, 9, [bytes.fromhex(PALETTE[c]) for c in PHASES["moved"]])
    if (not matches(frame, 101, 8, PHASES["moved"]) or matches(frame, 102, 8, PHASES["moved"])
            or matches(frame, 101, 9, PHASES["moved"]) or matches(frame, 101, 8, PHASES["updated"])
            or matches(frame, 101, 8, PHASES["reopened"])):
        raise RuntimeError("Wrong PID, stale frame, unchanged tile or old recovery accepted")


def check_deployments():
    products = {}
    for name in ("A", "B", "Bad", "Repack"):
        entry = json.loads((Path(name) / "Current.json").read_bytes())
        root = Path(name) / entry["root"]
        catalog = json.loads((root / entry["catalogs"][0]["path"]).read_bytes())
        products[name] = {p["key"]: (p["asset"], hashlib.sha256((root / p["member"]).read_bytes()).digest())
                          for p in catalog["products"]}
    tile = "/Game/textures/tile.png"
    brick = "/Game/textures/brick.png"
    moved = "/Game/textures/moved.png"
    if (len({row[tile][1] for row in products.values()}) != 3 or len({row[tile][0] for row in products.values()}) != 1
            or products["B"][tile] != products["Repack"][tile] or brick in products["Repack"]
            or products["Repack"].pop(moved) != products["B"][brick]):
        raise RuntimeError("Expected distinct candidates and a byte-identical brick move with its original ID")
    del products["B"][brick]
    if products["B"] != products["Repack"]:
        raise RuntimeError("Unexpected product or payload change in repack, including the reconverted wall")


def verify_fences(trace, old, new):
    # 每次成功的主场景呈现和白帧呈现各对应一次实际提交，设备重开后 Fence 从 1 重新编号。
    frames = re.findall(r"^origin-scene present-request-progress=(\d+)$", trace, re.M)
    barriers = re.findall(r"^origin barrier=(\d+)$", trace, re.M)
    totals = re.findall(r"^origin-scene present-requests=(\d+) skipped=\d+ failures=0$", trace, re.M)
    if totals != [str(len(frames))] or len(barriers) < len(PHASES) - 1:
        raise RuntimeError("Missing successful scene or barrier presents")
    for series in (frames, barriers):
        if any(int(value) != i for i, value in enumerate(series, 1)):
            raise RuntimeError("Incomplete presentation sequence")
    before, reopened, remainder = trace.partition("origin-scene reopened\n")
    after, drained, shutdown = remainder.partition("origin renderer drained\norigin reader released\n")
    if (not reopened or reopened in remainder or not drained or trace.count("origin renderer drained\n") != 1
            or trace.count("origin reader released\n") != 1):
        raise RuntimeError("Invalid device or reader shutdown order")
    if re.search(r"^(origin fence |origin barrier=|origin-scene present-)", shutdown, re.M):
        raise RuntimeError("Graphics activity after drain")
    for device, interval in ((old, before), (new, after)):
        submitted = len(re.findall(r"^(?:origin-scene present-request-progress|origin barrier)=\d+$", interval, re.M))
        completed = re.findall(r"^origin fence device=(\d+) serial=(\d+)$", interval, re.M)
        if not submitted or completed != [(device, str(i)) for i in range(1, submitted + 1)]:
            raise RuntimeError(f"Device {device}: {submitted} submissions, {len(completed)} completion records")


def verify_device_trace(trace):
    states = re.findall(r"^origin state=(\w+) revision=(\d+) reads=(\d+) device=(\d+)$", trace, re.M)
    if ([row[0] for row in states] != list(PHASES) or [int(row[1]) for row in states] != [1, 1, 2, 2, 2, 2, 3]
            or int(states[0][2]) != 7 or states[0][2] != states[1][2]):
        raise RuntimeError(f"Unexpected visible product state: {states}")
    old, new = states[0][3], states[-1][3]
    if (int(old) <= 0 or int(new) <= int(old) or [row[3] for row in states] != [old] * 4 + [new] * 3):
        raise RuntimeError(f"Expected an actual device reopen: {states}")
    meshes = re.findall(r"^origin mesh device=(\d+) scene=([\d.]+) id=([\d.]+)$", trace, re.M)
    scenes = {scene for device, scene, resource in meshes}
    if len(scenes) != 2 or Counter((d, s) for d, s, _ in meshes) != Counter((d, s) for d in (old, new) for s in scenes):
        raise RuntimeError(f"Expected one shared wall upload per scene/device: {meshes}")
    textures = re.findall(r"^origin texture device=(\d+) scene=([\d.]+) id=([\d.]+) red=(\d+)$", trace, re.M)
    for scene in scenes:
        if len({resource for _, s, resource in meshes if s == scene}) != 1:
            raise RuntimeError(f"Mesh ID changed: {meshes}")
        initial = {(resource, red) for device, s, resource, red in textures if device == old and s == scene}
        ids = {resource for resource, _ in initial}
        if len(ids) != 2:
            raise RuntimeError(f"Expected exactly two texture slots: {textures}")
        for slot in ids:
            changes = [(d, red) for d, s, resource, red in textures if s == scene and resource == slot]
            # 左侧 brick 不换槽。门的 B、被拒的蓝色候选、重开 B 和回退 A 必须共用另一槽。
            if changes not in ([(old, "232"), (new, "232")],
                               [(old, "30"), (old, "232"), (old, "128"), (new, "232"), (new, "30")]):
                raise RuntimeError(f"Unexpected upload/recovery sequence: {changes}")
    if len(textures) != 14 or trace.count("origin reject second scene") != 1:
        raise RuntimeError(f"Unexpected candidate or re-upload: {textures}")
    verify_fences(trace, old, new)
    # 保留真实呈现数和关闭信号，分别移除每代最后一条完成记录，连续前缀也必须拒绝。
    for device in (old, new):
        index = trace.rindex(f"origin fence device={device} ")
        truncated = trace[:index] + trace[trace.index("\n", index) + 1:]
        try:
            verify_fences(truncated, old, new)
        except RuntimeError:
            continue
        raise RuntimeError(f"Missing final fence accepted on device {device}")


@contextlib.contextmanager
def sampler(process, tools, points):
    if sys.platform.startswith("linux"):
        window = foreground(process, "PanguGame", tools)
        yield lambda: window.sample_origin(points)
        return
    scripts = Path(__file__).parent
    command = (["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File",
                str(scripts / "ObserveOriginAssets.ps1")] if sys.platform == "win32"
               else ["sh", str(scripts / "ObserveMac.sh"), "--origin", tools["ORIGIN_SAMPLER"]])
    positions = ",".join(str(value) for point in points for value in point)
    with subprocess.Popen([*command, str(process.pid), positions], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True) as helper:
        def capture():
            ensure_running(process)
            helper.stdin.write("sample\n")
            helper.stdin.flush()
            row = helper.stdout.readline().split()
            ensure_running(process)
            if len(row) != 2:
                raise RuntimeError(f"Invalid window sample for {process.pid}: {row}")
            return int(row[0]), [bytes.fromhex(value) for value in row[1].split(",")]
        try:
            yield capture
        finally:
            helper.stdin.close()
            helper.wait(timeout=10)


def verify_window(process, tools, log, retained):
    points = RETAINED if retained else POINTS
    previous = 0
    label = "scene" if retained else "origin-scene"
    with sampler(process, tools, points) as capture:
        def take(phase, expected, barrier=False):
            nonlocal previous
            ensure_running(process)
            text = log.read_text(encoding="utf-8", errors="replace")
            if f"origin pid={process.pid}\n" not in text:
                return False
            frames = re.findall(rf"^{label} present-request-progress=(\d+)$", text, re.M)
            if not frames or (not barrier and int(frames[-1]) <= previous):
                return False
            if not retained and f"origin phase={phase}\n" not in text:
                return False
            if phase == "reopened" and "origin-scene reopened" not in text and not barrier:
                return False
            owner, pixels = capture()
            if owner != process.pid:
                raise RuntimeError(f"Unexpected window owner {owner}")
            print(phase, frames[-1], [c.hex() for c in pixels], flush=True)
            if not matches((owner, int(frames[-1]), pixels), process.pid, 0 if barrier else previous, expected):
                return False
            previous = int(frames[-1])
            result = "barrier" if barrier else "visible"
            print(f"origin {result} {phase} pid={owner} frame={previous}", flush=True)
            return True

        if retained:
            wait_for("retained scene", lambda: take("retained", "rgak"), 45)
        else:
            for phase, colors in PHASES.items():
                if phase != "initial":
                    Path("advance-" + phase).touch()
                    wait_for("new white frame before " + phase, lambda: take(phase, "w" * len(points), True), 30)
                    if phase == "reopened":
                        Path("reopen").touch()
                    Path("draw-" + phase).touch()
                wait_for("visible " + phase, lambda: take(phase, colors), 45)
        Path("stop").touch()


def run(args, tools):
    check_rejections()
    log = Path("game.log")
    if args.graphics:
        if args.scene != "retained-scene":
            check_deployments()
        Path("observe-scenes").touch()
    arguments = [args.executable]
    if args.scene:
        arguments.extend(["--scene", args.scene])
    with launch(arguments, tools, Path.cwd(), log) as process:
        try:
            if args.graphics:
                verify_window(process, tools, log, args.scene == "retained-scene")
            result = process.wait(timeout=45)
        finally:
            text = log.read_text(encoding="utf-8", errors="replace")
            print(text, flush=True)
        if args.graphics and args.scene != "retained-scene":
            verify_device_trace(text)
        if result != (1 if args.scene == "unselected" else 0) or text.count(f"origin pid={process.pid}\n") != 1:
            raise RuntimeError(f"Invalid game exit {result} or PID {process.pid}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("executable")
    parser.add_argument("--scene")
    parser.add_argument("--graphics", action="store_true")
    options = parser.parse_args()
    if options.graphics and sys.platform.startswith("linux"):
        with tempfile.TemporaryDirectory(prefix="pg-", dir=os.environ["XDG_RUNTIME_DIR"]) as directory:
            with nested_sway(Path(directory), "wayland-compositor.log") as environment:
                run(options, environment)
    else:
        run(options, dict(os.environ))
