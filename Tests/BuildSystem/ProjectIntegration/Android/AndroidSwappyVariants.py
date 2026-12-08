"""验证不兼容 ABI 不修改已发布状态，等价 Prefab 和仅换归档的实际原生构建边界。"""

from pathlib import Path
from copy import copy
import os
import subprocess
import sys
import time
import zipfile

from AndroidPackage import active_build, cache, check_packaged_native, check_swappy, digest
from NinjaActions import engine_actions


def rejected(command, cwd):
    result = subprocess.run(command, cwd=cwd, capture_output=True, encoding="utf-8", errors="replace")
    diagnostic = result.stdout + result.stderr
    assert result.returncode and "COMPILER_TARGET" in diagnostic, diagnostic
    assert "aarch64-none-linux-android30" in diagnostic and "aarch64-none-linux-android29" in diagnostic, diagnostic


def check_abi(engine, work, prefab, project, project_name):
    producer = work / "Api30"
    ndk = Path(os.environ["ANDROID_NDK_HOME"])
    args = ["cmake", "-G", "Ninja", "-S", engine / "cmake/ProjectConsumer", "-DPANGU_LINK_MODE=Monolithic",
            "-DPANGU_TARGET_KIND=Game", "-DCMAKE_BUILD_TYPE=Release", "-DANDROID_ABI=arm64-v8a", "-DANDROID_STL=c++_shared",
            f"-DCMAKE_TOOLCHAIN_FILE={ndk.as_posix()}/build/cmake/android.toolchain.cmake",
            f"-DPANGU_ENGINE_SOURCE_DIR={engine}", f"-DPANGU_ENGINE_BUILD_ROOT={producer}",
            f"-DPANGU_PROJECT_MANIFEST={project}/Project.toml"]
    subprocess.run([*args, "-B", work / "Valid", "-DANDROID_PLATFORM=android-30"], check=True)
    subprocess.run(["cmake", "--build", producer, "--target", "PanguFoundation"], check=True)

    def published():
        paths = [producer / "Lib/libPanguFoundation.a", producer / "build.ninja", producer / "compile_commands.json"]
        objects = list((producer / "Targets/Source/Runtime/Foundation").rglob("*.o"))
        assert objects
        paths.extend(objects)
        for directory in ("Generated/Engine", "Swappy"):
            paths.extend(p for p in (producer / directory).rglob("*") if p.is_file())
        return {p: digest(p) for p in paths}

    expected = published()
    original_actions = actions(producer)
    rejected([*args, "-B", work / "Rejected", "-DANDROID_PLATFORM=android-29", "-DPANGU_FORGE_USE_PREFAB_SWAPPY=ON",
              f"-DCMAKE_FIND_ROOT_PATH={prefab}"], engine)
    assert published() == expected, "被拒绝的消费请求修改了生产者"
    rejected(["cmake", "--preset", "android-arm64", "-B", producer], engine)
    assert published() == expected, "不兼容的 CLI 改写了成功导出或已编译的库"
    subprocess.run(["cmake", "--build", work / "Valid", "--target", f"{project_name}ForGame"], check=True)
    rejected(["cmake", "--preset", "android-arm64", "-B", producer], engine)
    subprocess.run(["cmake", "-S", engine / "cmake/ProjectConsumer", "-B", work / "Valid"], check=True)
    subprocess.run(["cmake", "--build", work / "Valid", "--target", f"{project_name}ForGame"], check=True)
    assert cache(producer)["ANDROID_PLATFORM"] == "android-30"
    assert all(digest(path) == value for path, value in expected.items() if path.suffix in {".o", ".a"})
    final_actions = actions(producer)
    assert all(final_actions.get(out) == value for out, value in original_actions.items())


def make_aars(work, engine, producer):
    cache_root = Path(os.environ.get("GRADLE_USER_HOME", Path.home() / ".gradle")) / "caches/modules-2/files-2.1"
    original = os.environ.get("PANGU_SWAPPY_AAR") or next((cache_root / "androidx.games/games-frame-pacing/2.1.3").glob("*/*.aar"))
    bundled = engine / "Source/ThirdParty/TheForge/Repo/Common_3/OS/ThirdParty/OpenSource/agdk"
    same = bundled / "libs/arm64-v8a_cpp_static_Release/libswappy_static.a"
    # 在可选输入恰与 bundled 相同时也保有真正不同的有效 arm64 归档。
    different = work / "changed.a"
    prefix = "prefab/modules/swappy_static/"
    archive_member = prefix + "libs/android.arm64-v8a/libswappy_static.a"
    with zipfile.ZipFile(original) as source:
        different.write_bytes(source.read(archive_member))
    if digest(different) == digest(same):
        cpp = work / "archive-input.c"
        cpp.write_text("int pangu_archive_input(void) { return 4; }\n", encoding="utf-8")
        ndk = Path(cache(producer)["CMAKE_ANDROID_NDK"]) / "toolchains/llvm/prebuilt/windows-x86_64/bin"
        subprocess.run([ndk / "clang.exe", "--target=aarch64-linux-android29", "-c", cpp, "-o", work / "input.o"], check=True)
        subprocess.run([ndk / "llvm-ar.exe", "rcs", different, work / "input.o"], check=True)
    aars = []
    for archive in (same, different):
        result = work / (archive.stem + ".aar")
        with zipfile.ZipFile(original) as source, zipfile.ZipFile(result, "w") as target:
            for entry in source.infolist():
                data = source.read(entry)
                if entry.filename.startswith(prefix + "include/"):
                    replacement = bundled / entry.filename.removeprefix(prefix)
                    if replacement.is_file():
                        data = replacement.read_bytes()
                elif entry.filename == archive_member:
                    data = archive.read_bytes()
                target.writestr(copy(entry), data)
        aars.append(result)
    return aars


def actions(producer):
    return engine_actions((producer / ".ninja_log").read_bytes(), (b".o", b".a", b".so"))


def run(engine, work, builtin, builtin_name, external, external_name, gradle, native_staging, native_root):
    # 从这次正式运行实际使用的模型取得 Prefab 路径。
    builtin_staging = native_root / builtin_name / "Modular"
    receipts = builtin_staging.glob("Debug/*/arm64-v8a/CMakeFiles/ProjectBuildInputs.bin")
    current = max(receipts, key=lambda p: p.stat().st_mtime_ns).parent.parent
    check_abi(engine, work, cache(current)["CMAKE_FIND_ROOT_PATH"], builtin, builtin_name)
    aars = make_aars(work, engine, engine / "Build/Android/Game/Modular/Debug")
    bad = work / "bad.aar"
    bad_archive = work / "bad-archive.aar"
    with zipfile.ZipFile(aars[0]) as source:
        for path in (bad, bad_archive):
            with zipfile.ZipFile(path, "w") as target:
                for item in source.infolist():
                    contents = source.read(item)
                    if path == bad and item.filename == "prefab/modules/swappy_static/include/swappy/swappyVk.h":
                        contents = b'#include "unavailable-test-swappy.h"\n' + contents
                    if path == bad_archive and item.filename.endswith("swappy_static/libs/android.arm64-v8a/libswappy_static.a"):
                        wrong = item.filename.replace("android.arm64-v8a", "android.x86_64")
                        contents = source.read(wrong) if wrong in source.namelist() else b"invalid archive"
                    target.writestr(copy(item), contents)
    for mode in ("Modular", "Monolithic"):
        producer = engine / "Build/Android/Game" / mode / "Debug"
        cli = builtin / "Build/Android/Game" / mode / "Debug"
        gradle_root = external / "Build/Android/Gradle" / mode
        staging = native_root / external_name / mode
        command = [
            gradle, "-p", engine / "Templates/Android", "-I", native_staging, f"-DpanguIntegrationNativeRoot={staging}",
            f"-PpanguProject={external}", f"-PpanguLinkMode={mode}",
        ]
        previous_build = None
        if mode == "Modular":
            store = producer / "Swappy"
            before = {p: digest(p) for p in store.rglob("*") if p.is_file()}
            for path, diagnostic in [(bad, b"unavailable-test-swappy.h"), (bad_archive, b"Swappy native archive")]:
                result = subprocess.run([*command, f"-PpanguSwappyAar={path}", ":app:assembleAgdkDebug", "--rerun-tasks"],
                                        capture_output=True)
                assert result.returncode and diagnostic in result.stdout + result.stderr, result.stdout + result.stderr
                assert before == {p: digest(p) for p in store.rglob("*") if p.is_file()}, "损坏的 AAR 写入了生产者"
            subprocess.run(["cmake", "-S", engine, "-B", producer], check=True)
            subprocess.run(["cmake", "--build", producer, "--target", "PanguRenderer"], check=True)
            default_aar = os.environ.get("PANGU_SWAPPY_AAR")
            selection = [f"-PpanguSwappyAar={default_aar}"] if default_aar else []
            subprocess.run([*command, *selection, ":app:assembleAgdkDebug", "--rerun-tasks"], check=True)
        for index, aar in enumerate(aars):
            before = actions(producer)
            start = time.time_ns()
            invocation = [*command, f"-PpanguSwappyAar={aar}"]
            subprocess.run([*invocation, ":app:assembleAgdkDebug", "--rerun-tasks"], check=True)
            build = active_build(staging, start)
            assert producer.samefile(cache(build)["PANGU_ENGINE_BUILD_ROOT"])
            assert previous_build is None or build.samefile(previous_build), "AAR 切换未覆盖同一 AGP 原生图"
            previous_build = build
            native = check_swappy(engine, producer, cli, build, mode, builtin_name)
            ndk = Path(cache(build)["CMAKE_ANDROID_NDK"])
            check_packaged_native(gradle_root, native, ndk, work, external_name, mode)
            changed = [out for out, value in actions(producer).items() if before.get(out) != value]
            assert all(index == 1 and mode == "Modular" and out.startswith(b"Bin/Swappy/") for out in changed), changed
            if index == 1 and mode == "Modular":
                entry = next(build.rglob("libPanguPackagedGame.so"))
                owner = (producer / ".pangu-build-owner").read_bytes()
                state = actions(producer)
                subprocess.run([*invocation, ":app:externalNativeBuildCleanAgdkDebug"], check=True)
                assert not entry.exists() and native.is_file() and state == actions(producer)
                assert owner != (producer / ".pangu-build-owner").read_bytes(), "AGP clean 没有取得生产者锁"
            print(f"{mode} {aar.name} Engine 新动作 {changed}")


if __name__ == "__main__":
    engine, work, builtin, builtin_name, external, external_name, gradle, native_staging, native_root = sys.argv[1:]
    run(Path(engine), Path(work), Path(builtin), builtin_name, Path(external), external_name,
        Path(gradle), Path(native_staging), Path(native_root))
