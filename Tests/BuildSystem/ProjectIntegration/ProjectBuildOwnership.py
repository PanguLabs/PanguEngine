"""从独立的 CMake 构建进程观察共享引擎与项目的写入边界。"""

import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time


def wait_for(path, process=None):
    deadline = time.monotonic() + 240
    while not path.exists():
        if time.monotonic() > deadline or (process and process.poll() is not None):
            raise RuntimeError(f"等待屏障失败 {path}")
        time.sleep(0.1)


def stage(point, engine):
    barrier = os.environ.get("PANGU_TEST_OWNERSHIP_BARRIER")
    phase = os.environ.get("PANGU_TEST_OWNERSHIP_PHASE")
    product = engine / "producer.state"
    if point == "producer":
        product.write_text("partial")
    if point == phase:
        gate = Path(barrier)
        if point == "producer":
            # POST_BUILD 的最近 Ninja 祖先即实际链接生产目标的可执行文件。
            query = (
                f"$idToCheck={os.getpid()}; while ($idToCheck) {{ "
                "$p=Get-CimInstance Win32_Process -Filter \"ProcessId=$idToCheck\"; "
                "if ($p.Name -eq 'ninja.exe') { [Console]::Write($p.ExecutablePath); exit 0 }; "
                "$idToCheck=$p.ParentProcessId }; exit 1"
            )
            actual = subprocess.check_output(["powershell.exe", "-NoProfile", "-Command", query], timeout=30, text=True)
            (gate / "ninja.path").write_text(actual)
            assert Path(actual).samefile(Path(os.environ["PANGU_TEST_PRODUCER_NINJA"])), actual
        (gate / "entered").touch()
        wait_for(gate / "release")
        if os.environ.get("PANGU_TEST_OWNERSHIP_FAIL"):
            raise RuntimeError("injected producer failure")
    if point == "producer":
        product.write_text("complete")
    elif product.read_text() != "complete":
        raise RuntimeError("部署读取了未完成的生产输出")


def snapshot(paths):
    return {path: (path.stat().st_mtime_ns, hashlib.sha256(path.read_bytes()).hexdigest()) for path in paths}


def engine_actions(log, suffixes=(b".obj", b".dll", b".lib", b".exe")):
    # Ninja 会重整历史记录；每一编译、链接输出最后一次实际动作应当保持一致。
    actions = {}
    for line in log.splitlines():
        fields = line.split(b"\t")
        if len(fields) == 5 and fields[3].lower().endswith(suffixes):
            actions[fields[3]] = fields[:3] + fields[4:]
    assert actions, "没有可比对的 Engine 编译或链接动作"
    return actions


def exercise(cmake, engine, project, other, work, source):
    processes = []

    def start(label, args, env=None):
        with (work / f"{label}.log").open("wb") as log:
            child = subprocess.Popen(
                [cmake, *args],
                stdout=log, stderr=subprocess.STDOUT, env=env,
                creationflags=subprocess.CREATE_NO_WINDOW,
            )
        processes.append(child)
        return child

    def build(label, root, target, *flags, env=None):
        return start(label, ["--build", root, *flags, "--target", target], env)

    def finish(child, expected=0):
        status = child.wait(timeout=300)
        if (status == 0) != (expected == 0):
            raise RuntimeError(f"构建退出 {status}，期望 {expected}，命令 {child.args}，日志 {work}")

    def race(label, phase, target, contenders, fail=False):
        gate = work / label
        gate.mkdir()
        env = dict(os.environ, PANGU_TEST_OWNERSHIP_PHASE=phase, PANGU_TEST_OWNERSHIP_BARRIER=str(gate))
        env["PANGU_TEST_PRODUCER_NINJA"] = str(work / "ProducerNinja/ninja.exe")
        if fail:
            env["PANGU_TEST_OWNERSHIP_FAIL"] = "1"
        owner = build(label, project, target, env=env)
        waiting = []
        configuring = []
        try:
            wait_for(gate / "entered", owner)
            for name, root in contenders:
                marker = root / "writer.entered"
                marker.unlink(missing_ok=True)
                waiting.append((marker, build(f"{label}-{name}", root, "OwnershipWriter")))
            if phase == "deploy":
                for root, entry in [(engine, work / "E"), (other / "Release", work / "E/cmake/ProjectConsumer")]:
                    count = root / "configure.count"
                    before = count.read_bytes()
                    process = start(f"{label}-configure-{len(configuring)}", ["-S", entry, "-B", root])
                    configuring.append((count, before, process))
                parallel = other / "Debug"
                finish(build("parallel", parallel, "OwnershipWriter"))
                assert (parallel / "writer.entered").is_file(), "不同配置未能在 A 部署中进入"
            until = time.monotonic() + 4
            while time.monotonic() < until:
                for marker, child in waiting:
                    assert child.poll() is None and not marker.exists(), f"写方越过 {phase} 屏障 {marker}"
                for count, before, child in configuring:
                    assert child.poll() is None and count.read_bytes() == before, f"配置越过部署屏障 {count}"
                time.sleep(0.1)
        finally:
            (gate / "release").touch()
            finish(owner, int(fail))
            for marker, child in waiting:
                finish(child)
                assert marker.is_file()
            for count, before, child in configuring:
                finish(child)
                assert count.read_bytes() != before

    try:
        request = json.loads((project / "Generated/EngineRequest.json").read_bytes())
        assert Path(request["engineNinja"]).samefile(work / "ProducerNinja/ninja.exe")
        assert not Path(request["ninja"]).samefile(request["engineNinja"])
        extension = work / "X1Game/cmake/PanguProject/Project.cmake"
        content = extension.read_bytes()
        before_help = snapshot([engine / "CMakeCache.txt", project / "CMakeCache.txt", project / "build.ninja"])
        replies = engine / ".cmake/api/v1/reply"
        published = list(replies.glob("index-*.json"))
        project_replies = project / ".cmake/api/v1/reply"
        project_index = list(project_replies.glob("index-*.json"))
        assert published and project_index
        try:
            with extension.open("ab") as config:
                config.write(b'\nmessage(FATAL_ERROR "help regenerated the consumer")\n')
            finish(build("help", project, "help"))
            assert "CompileDialogue" in (work / "help.log").read_text()
            assert snapshot(before_help) == before_help and list(replies.glob("index-*.json")) == published
            assert list(project_replies.glob("index-*.json")) == project_index
            assert not (project / "Dialogue.bin").exists() and not (engine / "Bin/PanguGame.exe").exists()
        finally:
            extension.write_bytes(content)
        # 首次实际补建时根 preset 的生成工具入口必须等待同一把锁。
        race("first", "producer", "X1GameDeployGame", [("root", engine)])
        b_root = other / "Release"
        finish(build("build-b", b_root, "OriginGameDeployGame"))
        race("deployment", "deploy", "X1GameDeployGame", [("b", b_root), ("root", engine)])
        engine_files = [engine / "Bin" / f for f in ("PanguGame.exe", "PanguFoundation.dll", "PanguRenderer.dll")]
        b_files = [b_root / ".ninja_log", b_root / "Project.run.json", *(
            path for path in (b_root / "Deploy").rglob("*") if path.is_file()
        )]
        protected = snapshot(engine_files + b_files)
        log = engine / ".ninja_log"
        before = log.read_bytes()
        outputs = [project / name for name in ("Project.run.json", "Bin/PanguGame-X1Game.dll", "Dialogue.bin", "Deploy/PanguGame.exe")]
        assert all(path.is_file() for path in outputs)
        extension = work / "X1Game/cmake/PanguProject/Project.cmake"
        extension.touch()
        user_file = project / "Deploy/user.txt"
        user_file.write_text("user")
        replies = engine / ".cmake/api/v1/reply"
        published = list(replies.glob("index-*.json"))
        finish(build("clean-a", project, "clean"))
        assert not any(path.exists() for path in outputs), "项目 Clean 遗留项目产物"
        assert list(replies.glob("index-*.json")) == published and user_file.read_text() == "user"
        assert snapshot(protected) == protected and before == log.read_bytes(), "项目 Clean 写入了 Engine 或 B"
        finish(build("deploy-again", project, "X1GameDeployGame"))
        finish(build("clean-first", project, "X1GameForGame", "--clean-first"))
        assert all(path.is_file() for path in outputs[:-1]) and not outputs[-1].exists()
        assert snapshot(protected) == protected, "项目重建改动了 Engine 或 B 的产物或 B 的 Ninja 动作"
        previous = engine_actions(before)
        current = engine_actions(log.read_bytes())
        changed = [name for name in current.keys() | previous.keys() if current.get(name) != previous.get(name)]
        assert not changed, f"项目重建引起 Engine 编译或链接 {changed}"
        source.touch()
        race("failure", "producer", "X1GameDeployGame", [], fail=True)
        assert not outputs[-1].exists() and (engine / "producer.state").read_text() == "partial"
        finish(build("retry", project, "X1GameDeployGame"))
        assert outputs[-1].is_file() and (engine / "producer.state").read_text() == "complete"
        package = project / "Deploy"
        neighbor = b_root / "Deploy"
        owned = project / "Generated/GameDeployment/Owned"
        original = project / "own-package"
        saved = project / "own-records"
        package.rename(original)
        owned.rename(saved)
        try:
            junction_env = dict(os.environ, PANGU_LINK=str(package), PANGU_DEST=str(neighbor))
            subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                            "New-Item -ItemType Junction -Path $env:PANGU_LINK -Target $env:PANGU_DEST -ErrorAction Stop"],
                           env=junction_env, timeout=15, check=True)
            b_manifest = snapshot([neighbor / "Project.run.json"])
            finish(build("redirected-clean", project, "clean"), 1)
            assert b"owner mismatch" in (work / "redirected-clean.log").read_bytes() and snapshot(b_manifest) == b_manifest
            launcher = project / "BuildTools/PanguBuildTool/Launcher/PanguProjectBuildLauncher.exe"
            raw = subprocess.run([launcher, "-C", project, "-t", "clean"], timeout=30, capture_output=True)
            (work / "redirected-tool.log").write_bytes(raw.stdout + raw.stderr)
            assert raw.returncode and b"owner mismatch" in raw.stdout + raw.stderr and snapshot(b_manifest) == b_manifest
            native = subprocess.run([request["ninja"], "-C", project, "-t", "clean"], timeout=30, capture_output=True)
            assert native.returncode == 0 and snapshot(b_manifest) == b_manifest
        finally:
            if package.is_dir() and package.resolve() == neighbor.resolve():
                package.rmdir()
            original.rename(package)
            saved.rename(owned)
        gate = work / "cancel"
        gate.mkdir()
        env = dict(os.environ, PANGU_TEST_OWNERSHIP_PHASE="deploy", PANGU_TEST_OWNERSHIP_BARRIER=str(gate))
        canceled = build("cancel", project, "X1GameDeployGame", env=env)
        try:
            wait_for(gate / "entered", canceled)
            writer = build("after-cancel", engine, "OwnershipWriter")
            subprocess.run(["taskkill", "/PID", str(canceled.pid), "/T", "/F"], check=True, timeout=15)
            finish(canceled, 1)
            finish(writer)
        finally:
            (gate / "release").touch()
        finish(build("resume", project, "X1GameDeployGame"))
    finally:
        for child in processes:
            if child.poll() is None:
                subprocess.run(["taskkill", "/PID", str(child.pid), "/T", "/F"], timeout=15, check=False)


if __name__ == "__main__":
    if sys.argv[1] == "exercise":
        exercise(sys.argv[2], *map(Path, sys.argv[3:]))
    else:
        stage(sys.argv[1], Path(sys.argv[2]))
