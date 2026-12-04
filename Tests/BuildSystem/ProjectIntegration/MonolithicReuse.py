"""比较 A/B/A 的实际 Ninja 动作和两个独立消费图。"""

import json
import os
from pathlib import Path
import subprocess
import sys

from ProjectBuildOwnership import engine_actions


def actions(path):
    return {
        output: record for output, record in engine_actions(path.read_bytes()).items()
        if output.lower().endswith((b".lib", b".obj"))
    }


def check_reuse(before, after):
    changed = [name for name in before if before[name] != after.get(name)]
    assert not changed, f"引擎重复编译或归档 {changed}"
    print(f"已有对象 {sum(k.endswith(b'.obj') for k in before)}，归档 {sum(k.endswith(b'.lib') for k in before)}，重复动作 0")


work, producer, project_a, project_b = map(Path, sys.argv[1:])
warm, first, second = (actions(work / name) for name in ("warm.log", "a.log", "b.log"))
assert any(k.endswith(b"PanguFoundation.lib") for k in warm), warm.keys()
check_reuse(warm, first)
check_reuse(first, second)
extra = second.keys() - first.keys()
plugins = (b"FixtureEnginePhysics", b"FixturePhysicsLabel")
assert all(any(target in output for target in plugins) for output in extra), extra
for target in plugins:
    assert any(k.endswith(target + b".lib") for k in extra), extra
    assert any(target + b".dir" in k and k.endswith(b".obj") for k in extra), extra
print("B 补建 Physics、PhysicsLabel 的对象与归档")
final = actions(producer / ".ninja_log")
check_reuse(first, final)
# Ninja 重整日志时可移除已退出当前图的插件记录，仍在日志中的 B 输出没有重跑。
assert all(second.get(name) == record for name, record in final.items())
producer_sources = {Path(entry["file"]).resolve() for entry in json.loads((work / "b-compile.json").read_bytes())}
llvm_bin = Path(os.environ["LLVM_ROOT"]) / "bin"
for project, name, other in ((project_a, "OriginGame", "X1Game"), (project_b, "X1Game", "OriginGame")):
    commands = json.loads((project / "compile_commands.json").read_bytes())
    sources = {Path(entry["file"]).resolve() for entry in commands}
    assert not sources & producer_sources, sources & producer_sources
    assert not any(p.is_relative_to(work / "E/Source") for p in sources), sources
    assert any(p.name == name + "Module.cpp" for p in sources)
    assert not any(p.name == other + "Module.cpp" for p in sources)
    assert any(p.name == "StaticModuleCatalog.gen.cpp" for p in sources)
    link = (work / (name + ".link")).read_text(encoding="utf-8").replace("\\", "/")
    for library in ("PanguFoundation", "PanguEngineHost", "PanguGameHostSupport"):
        assert (producer / "Lib" / (library + ".lib")).as_posix() in link, link
    assert ("FixturePhysicsLabel.lib" in link) == (name == "X1Game"), link
    lib = project / "Lib"
    archive = lib / (name + ".lib")
    assert archive.is_file(), archive
    assert not (lib / "Modules").exists() and not (lib / "Host").exists(), lib
    members = subprocess.check_output([llvm_bin / "llvm-ar.exe", "t", archive], text=True)
    assert name + "Module.cpp.obj" in members, members
    exports = subprocess.check_output(
        [llvm_bin / "llvm-readobj.exe", "--coff-exports", project / "Bin" / (name + ".exe")], text=True
    )
    assert "Name: D3D12SDKVersion" in exports and "Name: D3D12SDKPath" in exports, exports
    manifest = json.loads((project / "Deploy/Project.run.json").read_bytes())
    assert manifest["project"] == name and manifest["modules"] == [], manifest
    assets = project / "Deploy/Assets"
    assert (assets / (name + ".txt")).read_text() == name and not (assets / (other + ".txt")).exists()
