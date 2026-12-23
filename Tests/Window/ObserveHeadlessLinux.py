"""记录 Ubuntu glibc 动态加载器在受测进程整个生命周期中的事件。"""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--headless", action="store_true")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    if not args.command:
        parser.error("缺少受测进程")

    env = os.environ.copy()
    for key in ("LD_LIBRARY_PATH", "LD_PRELOAD", "LD_AUDIT"):
        env.pop(key, None)
    if args.headless:
        env.pop("DISPLAY", None)
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("WAYLAND_SOCKET", None)
    with tempfile.TemporaryDirectory(prefix="loader-", dir=Path.cwd()) as directory:
        trace = Path(directory) / "trace"
        env.update(LD_DEBUG="libs", LD_DEBUG_OUTPUT=str(trace))
        with subprocess.Popen(args.command, env=env) as process:
            try:
                status = process.wait(timeout=60)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
                raise
            log = trace.with_suffix(f".{process.pid}").read_text(encoding="utf-8", errors="replace")
        if "initialize program:" not in log:
            raise RuntimeError("未取得受测进程的动态加载记录")
        for operation, library in re.findall(r"calling (init|fini):[ \t]+([^\r\n]+)", log):
            print(f"{'loaded' if operation == 'init' else 'unloaded'} {library.strip()}", file=sys.stderr)
    return status if status >= 0 else 128 - status


if __name__ == "__main__":
    sys.exit(main())
