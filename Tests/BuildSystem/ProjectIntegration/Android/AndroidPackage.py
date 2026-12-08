"""从 CMake/AGP 实际生成的模型、链接命令和 Ninja 日志核对同配置的复用范围。"""

import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import zipfile

from NinjaActions import engine_actions


def cache(root):
    pairs = re.findall(r"^([^#/\n][^:\n]*):\w+=(.*)$", (root / "CMakeCache.txt").read_text("utf-8"), re.M)
    return dict(pairs)


def compile_database(path):
    return {entry["output"]: entry for entry in json.loads(path.read_bytes())}


def final_link(root, target):
    ninja = cache(root)["PANGU_REAL_NINJA"]
    commands = subprocess.check_output([ninja, "-C", str(root), "-t", "commands", target], encoding="utf-8")
    return commands.splitlines()[-1].replace("\\", "/")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def packaged_apk(gradle_root, project_name, mode, build_type="Debug"):
    output = gradle_root / "app/outputs/apk/agdk" / build_type.lower()
    apk_name = f"{project_name}-{mode}-{build_type}.apk"
    application_id = f"org.panguengine.{project_name.lower()}"
    metadata = json.loads((output / "output-metadata.json").read_bytes())
    assert metadata["applicationId"] == application_id, metadata["applicationId"]
    assert [element["outputFile"] for element in metadata["elements"]] == [apk_name], metadata["elements"]
    return output / apk_name


def check_packaged_native(gradle_root, native, ndk, work, project_name, mode):
    with zipfile.ZipFile(packaged_apk(gradle_root, project_name, mode)) as apk:
        elf = work / native.name
        elf.write_bytes(apk.read("lib/arm64-v8a/" + native.name))
        assert "lib/arm64-v8a/libc++_shared.so" in apk.namelist()
    readelf = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readelf.exe"
    def build_id(path):
        notes = subprocess.check_output([readelf, "-n", path], encoding="utf-8")
        return re.search(r"Build ID: ([0-9a-f]+)", notes)[1]
    result = build_id(elf)
    assert result == build_id(native), "APK 打包了其他来源的原生库"
    print(f"APK {native.name} ELF Build ID {result}")
    return result


def active_build(native_root, start):
    active = [p.parent.parent for p in native_root.glob("Debug/*/arm64-v8a/CMakeFiles/ProjectBuildInputs.bin")
              if p.stat().st_mtime_ns >= start]
    assert len(active) == 1, f"实际执行 Pangu 依赖查询的 AGP 图 {active}"
    return active[0]


def vulkan_deps(producer, target, headers):
    database = compile_database(producer / "compile_commands.json")
    obj = next(Path(out) for out, entry in database.items()
               if target + ".dir" in Path(out).parts and entry["file"].endswith("Vulkan.c"))
    if obj.is_absolute():
        obj = obj.relative_to(producer)
    deps = subprocess.check_output([cache(producer)["PANGU_REAL_NINJA"], "-C", producer, "-t", "deps", obj.as_posix()],
                                   encoding="utf-8")
    files = [Path(line.strip()) for line in deps.splitlines() if line.startswith("    ")]
    return {p.relative_to(headers).as_posix(): digest(p) for p in files if p.is_relative_to(headers)}


def check_swappy(engine, producer, cli_project, build, mode, cli_name):
    model = json.loads((build / "android_gradle_build.json").read_bytes())
    config = next(Path(cache(build)["CMAKE_FIND_ROOT_PATH"]).rglob("games-frame-pacingConfig.cmake")).read_text("utf-8")
    target = config.split("set_target_properties(games-frame-pacing::swappy_static PROPERTIES")[1]
    archive = Path(re.search(r'IMPORTED_LOCATION "([^"]+)"', target)[1])
    headers = Path(re.search(r'INTERFACE_INCLUDE_DIRECTORIES "([^"]+)"', target)[1])
    receipt = (build / "Generated/AndroidSwappy.cmake").read_text("utf-8")
    assert archive.as_posix() in receipt and headers.as_posix() in receipt and digest(archive) in receipt
    bundled = engine / "Source/ThirdParty/TheForge/Repo/Common_3/OS/ThirdParty/OpenSource/agdk"
    cli_archive = bundled / "libs/arm64-v8a_cpp_static_Release/libswappy_static.a"
    saved = producer / "Swappy/Archives" / digest(archive) / "libswappy_static.a"
    assert digest(saved) == digest(archive)
    cli_headers = vulkan_deps(producer, "PanguForgeVulkan", bundled / "include")
    assert set(cli_headers) == {"swappy/swappyVk.h", "swappy/swappy_common.h", "common/gamesdk_common.h"}, cli_headers
    same_headers = all(digest(headers / name) == value for name, value in cli_headers.items())
    same_library = digest(archive) == digest(cli_archive)
    lib = next(v for v in model["libraries"].values() if v["artifactName"] == "PanguPackagedGame")
    native = Path(lib["output"])
    if mode == "Modular":
        staged = next(Path(p) for p in lib["runtimeFiles"] if Path(p).name == "libPanguRenderer.so")
        assert staged.samefile(build / "AndroidRuntime/libPanguRenderer.so"), staged
        inputs = subprocess.check_output([cache(build)["PANGU_REAL_NINJA"], "-C", build, "-t", "inputs", "-E", "-0",
                                          "AndroidRuntime/libPanguRenderer.so"]).decode("utf-8").split("\0")
        native, = [Path(p) for p in inputs if Path(p).name == "libPanguRenderer.so" and Path(p).is_absolute()]
        assert digest(staged) == digest(native)
        canonical = native.samefile(producer / "Bin/libPanguRenderer.so")
        assert canonical == (same_headers and same_library), native
        project_link = final_link(producer, "PanguRenderer" if canonical else "PanguRenderer_" + native.parent.name)
        cli_link = final_link(producer, "PanguRenderer")
    else:
        project_link = final_link(build, "PanguPackagedGame")
        cli_link = final_link(cli_project, f"{cli_name}GameHost")
        assert "StaticModuleCatalog.gen.cpp.o" in project_link
    assert cli_archive.as_posix() in cli_link
    if mode == "Modular" and same_headers and same_library:
        assert project_link == cli_link
    else:
        assert saved.relative_to(producer).as_posix() in project_link and cli_archive.as_posix() not in project_link
    vulkan = re.search(r"lib(PanguForgeVulkan(?:_[0-9a-f]+)?)[.]a", project_link)[1]
    assert (vulkan == "PanguForgeVulkan") == same_headers, vulkan
    compiled = bundled / "include" if same_headers else producer / "Swappy/Vulkan" / vulkan.split("_")[1]
    applied = vulkan_deps(producer, vulkan, compiled)
    assert applied == {name: digest(headers / name) for name in cli_headers}, applied
    print(f"Swappy CLI {digest(cli_archive)}, Prefab {digest(archive)}; Vk {cli_headers['swappy/swappyVk.h']}, {applied['swappy/swappyVk.h']}")
    return native


def requested_engine_inputs(project, producer):
    selector = project / "BuildTools/PanguBuildTool/PanguProjectBuildLauncher.exe"
    request = project / "Generated/EngineRequest.json"
    targets = subprocess.check_output(
        [selector, "--pangu-select", request, "CMakeFiles/ProjectBuildInputs.bin"], cwd=project, encoding="utf-8"
    ).splitlines()
    assert targets, f"项目未请求 Engine 产物 {project}"
    ninja = json.loads(request.read_bytes())["engineNinja"]
    inputs = subprocess.check_output([ninja, "-t", "inputs", "-E", "-0", "--", *targets], cwd=producer)
    return set(inputs.replace(b"\\", b"/").split(b"\0"))


def check(work, engine, cli_root, cli_project, gradle_root, mode, project_name, project, native_root):
    cli = cache(cli_root)
    producer = Path(cli["CMAKE_CACHEFILE_DIR"]).resolve(strict=True)
    expected = engine / "Build" / "Android" / "Game" / mode / "Debug"
    assert producer.samefile(expected) and producer.samefile(cache(cli_project)["PANGU_ENGINE_BUILD_ROOT"])
    start = (work / "Start").stat().st_mtime_ns
    # 只有实际经过分派器的目标才写入本轮 input 查询。旧 AGP hash 的模型可以并存。
    build = active_build(native_root, start)
    agp = cache(build)
    assert producer.samefile(agp["PANGU_ENGINE_BUILD_ROOT"])
    manifest = project / "Project.toml"
    assert manifest.samefile(cache(cli_project)["PANGU_PROJECT_MANIFEST"])
    assert manifest.samefile(agp["PANGU_PROJECT_MANIFEST"])
    model = json.loads((build / "android_gradle_build.json").read_bytes())
    command = model["buildTargetsCommandComponents"]
    assert Path(command[0]).samefile(agp["CMAKE_MAKE_PROGRAM"]) and Path(command[0]).name == "PanguProjectBuildLauncher.exe"
    assert command[1] == "-C" and Path(command[2]).samefile(build)
    request = json.loads((build / "Generated/EngineRequest.json").read_bytes())
    assert Path(request["engineNinja"]).samefile(cli["PANGU_REAL_NINJA"])
    assert Path(request["ninja"]).samefile(agp["PANGU_REAL_NINJA"])
    for key, value in {"CMAKE_BUILD_TYPE": "Debug", "ANDROID_ABI": "arm64-v8a", "ANDROID_STL": "c++_shared",
                       "ANDROID_PLATFORM": "android-29", "PANGU_LINK_MODE": mode}.items():
        assert cli[key] == agp[key] == value, (key, cli[key], agp[key], value)
    ndk = Path(cli["CMAKE_ANDROID_NDK"])
    assert ndk.samefile(agp["CMAKE_ANDROID_NDK"])
    for toolchain in model["toolchains"].values():
        assert Path(toolchain["cppCompilerExecutable"]).is_relative_to(ndk)
    before = compile_database(work / "cli-compile.json")
    after = compile_database(producer / "compile_commands.json")
    assert all(after.get(out) == entry for out, entry in before.items()), "已有生产目标编译命令改变"
    for entry in (next(e for e in before.values() if e["file"].endswith("EngineHost.cpp")),
                  next(e for e in compile_database(build / "compile_commands.json").values() if e["file"].endswith("AndroidGame.cpp"))):
        assert "aarch64-none-linux-android29" in entry["command"] and "--sysroot=" in entry["command"]
    baseline = engine_actions((work / "cli.log").read_bytes(), (b".o", b".a", b".so"))
    actual = engine_actions((producer / ".ninja_log").read_bytes(), (b".o", b".a", b".so"))
    changed = [out for out, action in actual.items() if baseline.get(out) != action]
    assert any(b"PanguFoundation" in out for out in baseline)
    assert all(b"PanguForgeVulkan_" in out or b"Swappy/" in out for out in changed), changed
    # 日志也含过往构建和 CLI 默认目标。只统计本次两份项目请求共同需要的对象与归档。
    shared_inputs = requested_engine_inputs(cli_project, producer) & requested_engine_inputs(build, producer)
    common = {out for out in baseline if out.replace(b"\\", b"/") in shared_inputs
              and out.endswith((b".o", b".a")) and b"PanguForgeVulkan" not in out}
    assert common and any(b"PanguFoundation.dir" in out for out in common), "缺少共同 Runtime 对象"
    assert all(baseline[out] == actual.get(out) for out in common)

    native = check_swappy(engine, producer, cli_project, build, mode, project_name)
    check_packaged_native(gradle_root, native, ndk, work, project_name, mode)
    entry = next(v for v in model["libraries"].values() if v["artifactName"] == "PanguPackagedGame")
    entry_path = Path(entry["output"])
    if not entry_path.samefile(native):
        check_packaged_native(gradle_root, entry_path, ndk, work, project_name, mode)
    readelf = ndk / "toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-readelf.exe"
    headers = subprocess.check_output([readelf, "-h", "--dyn-syms", "--wide", work / entry_path.name], encoding="utf-8")
    assert "AArch64" in headers and "ANativeActivity_onCreate" in headers, headers
    if mode == "Modular":
        business = next(Path(p) for p in entry["runtimeFiles"] if Path(p).name == f"libPanguGame-{project_name}.so")
        check_packaged_native(gradle_root, business, ndk, work, project_name, mode)
    print(f"{mode} Debug {producer}, NDK {ndk.name}, API 29 arm64-v8a c++_shared")
    print(f"共同已编译对象 {sum(out.endswith(b'.o') for out in common)}，共同已归档库 {sum(out.endswith(b'.a') for out in common)}，重复动作 0。引擎日志新增或变化 {changed}")


if __name__ == "__main__":
    check(*map(Path, sys.argv[1:6]), sys.argv[6], sys.argv[7], *map(Path, sys.argv[8:]))
