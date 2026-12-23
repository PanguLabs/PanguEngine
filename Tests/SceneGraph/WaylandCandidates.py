"""在观察器的私有 Sway 席位使用 Fcitx 5 拼音核对候选窗。"""

from contextlib import contextmanager
import json
from pathlib import Path
import re
import shutil
import subprocess

from ObserveWayland import ensure_running, launch, wait_for


def candidate_visible(pixels, width, caret):
    # grim -s 1 的截图使用逻辑坐标。隔离配置使用 Classic UI 的默认浅色横排候选窗。
    x, y, _, h = caret
    top = y + h
    if x < 3 or x + 180 > width or top < 3 or (top + 24) * width * 3 > len(pixels):
        return False

    def light(col, row):
        offset = (row * width + col) * 3
        return min(pixels[offset:offset + 3]) > 100

    # 检查左边界、顶边和文字笔画，拒绝预编辑高亮、纯色矩形及遗留在旧光标处的弹窗。
    if sum(light(x - 3, j) for j in range(top + 2, top + 23)) > 5:
        return False
    if sum(light(x + 3, j) for j in range(top + 2, top + 23)) < 16:
        return False
    if sum(light(i, top + 2) for i in range(x + 4, x + 180)) < 150:
        return False
    return any(sum(not light(i, j) for i in range(x + 8, x + 180)) >= 10
               for j in range(top + 7, top + 24))


@contextmanager
def pinyin_session(tools, evidence):
    for tool in ("fcitx5", "fcitx5-remote", "dbus-daemon"):
        if not shutil.which(tool):
            raise RuntimeError(f"Missing candidate window test dependency: {tool}")
    runtime = Path(tools["XDG_RUNTIME_DIR"])
    version = json.loads(subprocess.check_output(["swaymsg", "-r", "-t", "get_version"], env=tools, timeout=5))
    print(f"Fcitx 5 candidate test on Sway {version['human_readable']}", flush=True)
    bus = runtime / "ime-bus"
    address = f"unix:path={bus}"
    # 不连接登录会话的输入法总线，不使用用户词库或改动现有输入法配置。
    env = dict(tools, HOME=str(evidence), XDG_CONFIG_HOME=str(evidence / "config"),
               XDG_CACHE_HOME=str(evidence / "cache"), XDG_DATA_HOME=str(evidence / "data"),
               XDG_CURRENT_DESKTOP="sway", DBUS_SESSION_BUS_ADDRESS=address)
    profile = evidence / "config/fcitx5/profile"
    profile.parent.mkdir(parents=True)
    profile.write_text("[Groups/0]\nName=Default\nDefault Layout=us\nDefaultIM=pinyin\n\n"
                       "[Groups/0/Items/0]\nName=keyboard-us\nLayout=\n\n"
                       "[Groups/0/Items/1]\nName=pinyin\nLayout=\n\n[GroupOrder]\n0=Default\n")
    with launch(["dbus-daemon", "--session", "--nofork", "--address=" + address],
                env, evidence, evidence / "bus.log") as daemon:
        wait_for("private input method bus", lambda: bus.is_socket())
        with launch(["fcitx5", "-D", "--disable", "xcb,xim,dbusfrontend,ibus,cloudpinyin", "-u", "classicui"],
                    env, evidence, evidence / "fcitx.log", WAYLAND_DEBUG="client") as ime:
            def activated():
                ensure_running(daemon)
                ensure_running(ime)
                events = (evidence / "fcitx.log").read_bytes()
                return events.rfind(b".activate()") > events.rfind(b".deactivate()")

            def select():
                wait_for("Fcitx 5 text focus", activated)
                subprocess.run(["fcitx5-remote", "-s", "pinyin"], env=env, timeout=5, check=True)
                wait_for("active Fcitx 5 Pinyin", lambda: subprocess.check_output(
                    ["fcitx5-remote", "-n"], env=env, timeout=5).strip() == b"pinyin")

            wait_for("Fcitx 5", lambda: subprocess.run(
                ["fcitx5-remote", "--check"], env=env, timeout=5).returncode == 0)
            yield select


def exercise_candidates(view, keyboard, evidence):
    log = evidence / "editor.log"

    def trace():
        return log.read_text(errors="replace")

    def read_caret():
        matches = re.findall(r"zwp_text_input_v3[@#]\d+\.set_cursor_rectangle\(([^)]+)\)", trace())
        return tuple(map(int, matches[-1].split(","))) if matches else None

    def observe(name, caret, visible):
        def sample():
            node, image, pixels = view.photograph()
            if candidate_visible(pixels, node["rect"]["width"], caret) == visible:
                return image

        try:
            image = wait_for(f"Fcitx 5 {name} at {caret} (Sway 1.10+ required)", sample)
        except TimeoutError:
            (evidence / f"{name}-timeout.ppm").write_bytes(view.photograph()[1])
            raise
        (evidence / f"{name}.ppm").write_bytes(image)

    def moved_caret():
        current = read_caret()
        return current if current and current[0] > start[0] else None

    # 用虚拟键盘发送 evdev 键码，交给实际拼音引擎选词。
    start = wait_for("initial text cursor", read_caret)
    for key in (44, 35, 24, 49, 34, 17, 18, 49):  # zhongwen
        keyboard(view, key=key)
    wait_for("pinyin preedit", lambda: re.search(r'preedit_string\("zhong ?wen"', trace()))
    observe("candidates", start, True)
    keyboard(view, key=57)  # 空格提交首选项
    wait_for("committed text", lambda: 'commit_string("中文")' in trace())
    observe("committed", start, False)
    moved = wait_for("text cursor moved", moved_caret)
    for key in (49, 23):  # ni
        keyboard(view, key=key)
    wait_for("second preedit", lambda: 'preedit_string("ni"' in trace())
    observe("moved", moved, True)
    keyboard(view, key=1)  # Escape 取消
    observe("cancelled", moved, False)
    commits = re.findall(r'zwp_text_input_v3[@#]\d+\.commit_string\("([^"]+)"\)', trace())
    if commits != ["中文"]:
        raise RuntimeError(f"Unexpected IME commits: {commits}")
    print(f"Fcitx 5 candidate window followed {start} -> {moved}, commit and cancel verified", flush=True)
