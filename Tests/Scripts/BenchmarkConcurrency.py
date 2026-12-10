"""在正式桌面基准目录检查两个重叠的 Kind 切换请求，结束后恢复 Editor。"""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from subprocess import PIPE, STDOUT, Popen
from threading import Event
from time import monotonic
import sys


ROOT = Path(__file__).resolve().parents[2]


def build(kind, configuring):
    if sys.platform == "win32":
        command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                   "Scripts/build.ps1", "benchmarks", "-Kind", kind]
    else:
        command = ["bash", "Scripts/build.sh", "benchmarks", "--kind", kind]
    requested = started = finished = None
    with Popen(command, cwd=ROOT, stdout=PIPE, stderr=STDOUT) as process:
        for line in process.stdout:
            sys.stdout.buffer.write(line)
            if f"Acquiring benchmark build lock: {kind}/Modular/Release".encode() in line:
                requested = monotonic()
            if b"Pangu target:" in line:
                started = monotonic()
                configuring.set()
            if f"Built PanguBenchmarks: {kind}/Modular/Release".encode() in line:
                finished = monotonic()
        if process.wait() or requested is None or started is None or finished is None:
            raise RuntimeError(f"{kind} build did not complete")
    return requested, started, finished


def main():
    configuring = Event()
    with ThreadPoolExecutor(max_workers=2) as pool:
        game = pool.submit(build, "Game", configuring)
        while not configuring.wait(0.1):
            if game.done():
                game.result()
                raise RuntimeError("Game configure marker missing")
        editor = pool.submit(build, "Editor", Event())
        _, game_started, game_finished = game.result()
        editor_requested, editor_started, _ = editor.result()
    if not game_started <= editor_requested < game_finished:
        raise RuntimeError("No competing request reached the build lock during the Game build")
    if editor_started < game_finished:
        raise RuntimeError("Editor reconfigured the tree before Game finished building")


if __name__ == "__main__":
    main()
