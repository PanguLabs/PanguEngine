#!/usr/bin/env bash
# 兼容 macOS 自带 Bash 3.2；构建依赖与增量判断全部交给 CMake/Ninja。
set -euo pipefail

usage() {
    cat <<'EOF'
PanguEngine 本机构建（Linux / macOS / iOS）
用法：bash Scripts/build.sh <操作> [选项]
      bash Scripts/build.sh --action <操作> [选项]
无参数仅显示帮助，不执行构建。详细说明见 Scripts/README.md。

操作          可选目标平台       用途
help          —                 显示构建清单与参数（也可用 --help / --list）
configure     Linux/macOS/iOS   仅配置 CMake
build         Linux/macOS/iOS   配置并构建所选平台的默认目标，或 --target 指定目标
runtime       Linux/macOS/iOS   关闭测试、基准，仅构建正式引擎目标
fast          Linux/macOS       配置、准备并运行快速测试集合
precommit     Linux/macOS       配置、准备并运行提交前测试集合
full          Linux/macOS       配置、准备并运行完整测试集合
benchmarks    Linux/macOS       构建 Module / Log / Meta 基准，不自动采样
mobile-link   iOS               编译根工程并验证真实 Module 最终链接，仅支持 Release

选项
  --platform linux|macos|ios           默认当前桌面宿主；iOS 为 ARM64/iOS18.0
  --config Release|Debug               默认 Release
  --link-mode Modular|Monolithic      桌面默认 Modular，iOS 默认 Monolithic
  --target <目标名>                    仅用于 build，传入实际 CMake Target 名
  --project <目录或 Project.toml>     构建一个桌面项目（Editor Modular、Game Modular/Monolithic）
  --kind Editor|Game                  桌面默认 Editor，Monolithic 与 iOS 默认 Game
  --jobs <正整数>                      可选构建并行数，省略时沿用现有 Preset/环境
  --fresh                             显式请求 cmake --fresh 重新配置
  --dry-run                           只显示命令，不检查工具链或执行构建

前置条件：CMake 4.0+、Ninja、LLVM_ROOT（Clang 23）；Linux 需要匹配的 libc++。
macOS/iOS 使用 MacPorts LLVM；iOS 还需要独立 iPhoneOS SDK，见 PANGU_IOS_SDK_PATH。
Linux 源码：/home/moozen/WindowsGit/PanguEngine；macOS/iOS：/Users/moozen/WindowsGit/PanguEngine。
产物目录：$HOME/PanguEngineBuild/{Linux,macOS,iOS}/<用途>/<链接模式>/<配置>，按宿主本地文件系统隔离。
普通桌面构建开启测试；iOS 默认关闭测试。每个操作显式复位基准开关。
操作会切换本平台 BuildRoot 配置，请勿与其他使用同一 BuildRoot 的任务并发运行。
mobile-link 不运行设备程序，不代表打包或签名；源码锁校验沿用现有正式验证入口。

示例：
  bash Scripts/build.sh fast
  bash Scripts/build.sh build --config Debug --target PanguEngineHost
  bash Scripts/build.sh build --kind Game --target PanguGame
  bash Scripts/build.sh full --link-mode Monolithic --dry-run
  bash Scripts/build.sh build --platform ios
  bash Scripts/build.sh mobile-link --platform ios --link-mode Modular
EOF
}

fail() {
    printf '错误：%s；使用 bash Scripts/build.sh help 查看用法。\n' "$*" >&2
    exit 2
}

case "$(uname -s)" in
    Linux) host_platform=linux ;;
    Darwin) host_platform=macos ;;
    *) fail '此入口需要 Linux/macOS 宿主，Windows 请使用 build.ps1' ;;
esac

action=help
action_set=0
platform=$host_platform
config=Release
link_mode=''
target=''
project=''
kind=''
jobs=''
fresh=0
dry_run=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --help|-h|--list) action=help; action_set=1; shift ;;
        --fresh) fresh=1; shift ;;
        --dry-run) dry_run=1; shift ;;
        --action|--platform|--config|--link-mode|--target|--jobs|--project|--kind)
            option=$1
            [ "$#" -ge 2 ] && [ -n "$2" ] && [[ $2 != -* ]] || fail "$option 需要参数值"
            case "$option" in
                --action)
                    [ "$action_set" -eq 0 ] || fail '请只指定一个操作'
                    action=$2; action_set=1 ;;
                --platform) platform=$2 ;;
                --config) config=$2 ;;
                --link-mode) link_mode=$2 ;;
                --target) target=$2 ;;
                --project) project=$2 ;;
                --kind) kind=$2 ;;
                --jobs) jobs=$2 ;;
            esac
            shift 2 ;;
        -*) fail "未知选项 $1" ;;
        *)
            [ "$action_set" -eq 0 ] || fail '请只指定一个操作'
            action=$1; action_set=1; shift ;;
    esac
done

case "$action" in
    help|configure|build|runtime|fast|precommit|full|benchmarks|mobile-link) ;;
    *) fail "未知操作 $action" ;;
esac
case "$platform" in
    linux|macos|ios) ;;
    *) fail 'Platform 必须为 linux、macos 或 ios' ;;
esac
case "$config" in Release|Debug) ;; *) fail 'Config 必须为 Release 或 Debug' ;; esac
case "$link_mode" in ''|Modular|Monolithic) ;; *) fail 'LinkMode 必须为 Modular 或 Monolithic' ;; esac
if [ -n "$jobs" ] && ! [[ $jobs =~ ^[1-9][0-9]*$ ]]; then fail 'Jobs 必须为正整数'; fi
if [ -n "$target" ] && [ "$action" != build ]; then fail 'Target 仅用于 build'; fi
case "$kind" in ''|Editor|Game) ;; *) fail 'Kind 必须为 Editor 或 Game' ;; esac
if [ "$action" = help ]; then usage; exit 0; fi

case "$host_platform:$platform" in
    linux:linux|macos:macos|macos:ios) ;;
    *) fail "宿主 $host_platform 不能使用目标 $platform" ;;
esac
mobile=0
[ "$platform" != ios ] || mobile=1
test_action=0
case "$action" in fast|precommit|full) test_action=1 ;; esac
if [ "$mobile" -eq 1 ]; then
    case "$action" in fast|precommit|full|benchmarks) fail "$action 仅用于桌面平台" ;; esac
fi
if [ "$action" = mobile-link ] && { [ "$mobile" -ne 1 ] || [ "$config" != Release ]; }; then
    fail 'mobile-link 仅用于 iOS 的现有 Release 链接验证夹具'
fi
if [ -z "$link_mode" ]; then
    if [ "$mobile" -eq 1 ]; then link_mode=Monolithic; else link_mode=Modular; fi
fi
if [ -n "$project" ] && { [ "$action" != build ] || [ "$mobile" -eq 1 ]; }; then
    fail '--project 仅用于 Linux/macOS build'
fi
if [ -z "$kind" ]; then
    if [ "$mobile" -eq 1 ] || [ "$link_mode" = Monolithic ]; then kind=Game; else kind=Editor; fi
fi
if [ "$kind" = Editor ]; then
    [ "$mobile" -eq 0 ] || fail 'iOS 仅支持 Kind Game'
    [ "$link_mode" = Modular ] || fail 'Kind Editor 仅支持 Modular 链接模式'
fi

source_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
case "$platform" in
    linux) preset=linux; build_root=$HOME/PanguEngineBuild/Linux ;;
    macos) preset=macos; build_root=$HOME/PanguEngineBuild/macOS ;;
    ios) preset=ios-arm64; build_root=$HOME/PanguEngineBuild/iOS ;;
esac

run() {
    printf '> '
    printf '%q ' "$@"
    printf '\n'
    if [ "$dry_run" -eq 0 ]; then "$@"; fi
}

if [ "$dry_run" -eq 0 ]; then
    command -v cmake >/dev/null 2>&1 || { printf '缺少 cmake，请检查 PATH。\n' >&2; exit 127; }
    if [ "$test_action" -eq 1 ]; then
        command -v ctest >/dev/null 2>&1 || { printf '缺少 ctest，请检查 PATH。\n' >&2; exit 127; }
    fi
fi

if [ -n "$project" ]; then
    case "$project" in /*) ;; *) project="$PWD/$project" ;; esac
    run cmake "-Dmanifest=$project" "-Dconfig=$config" "-Dtarget=$target" "-Dkind=$kind" \
        "-DlinkMode=$link_mode" "-Djobs=$jobs" "-Dfresh=$fresh" -P "$source_root/cmake/BuildDesktopProject.cmake"
    exit 0
fi

testing=ON
if [ "$action" = runtime ] || { [ "$mobile" -eq 1 ] && [ "$action" != mobile-link ]; }; then testing=OFF; fi
benchmarks=OFF
[ "$action" != benchmarks ] || benchmarks=ON
configure_args=(--preset "$preset" "-DCMAKE_BUILD_TYPE=$config" "-DPANGU_LINK_MODE=$link_mode"
    "-DBUILD_TESTING=$testing" "-DPANGU_BUILD_ENGINE_TESTS=$testing"
    "-DPANGU_BUILD_BENCHMARKS=$benchmarks" "-DPANGU_BUILD_META_BENCHMARKS=$benchmarks")
[ "$fresh" -eq 0 ] || configure_args+=(--fresh)
explicit_graph=0
if [ "$mobile" -eq 1 ] || [ "$config" != Release ] || [ "$kind" = Game ]; then
    explicit_graph=1
fi
native_graph="$build_root/$kind/$link_mode/$config"
configure_args=("-DplatformRoot=$build_root" "-Dkind=$kind" "-Dmode=$link_mode" "-Dconfig=$config"
    -P "$source_root/cmake/ConfigureEngineRoot.cmake" -- "${configure_args[@]}"
    "-DPANGU_TARGET_KIND=$kind" -B "$native_graph")

printf '源码：%s\n构建：%s；%s / %s / %s；操作 %s\n' "$source_root" "$build_root" "$config" "$kind" "$link_mode" "$action"
cd -- "$source_root"
run cmake "${configure_args[@]}"
if [ "$action" != configure ]; then
    build_preset=$preset
    [ "$test_action" -eq 0 ] || build_preset=$preset-$action
    build_args=(--build --preset "$build_preset")
    if [ "$explicit_graph" -eq 1 ]; then
        build_args=(--build "$native_graph")
        case "$action" in
            fast) build_args+=(--target PanguTestsFast) ;;
            precommit) build_args+=(--target PanguTestsPrecommit) ;;
            full) build_args+=(--target PanguTestsFull) ;;
        esac
        if [ "$test_action" -eq 1 ] && [ -z "$jobs" ]; then build_args+=(--parallel 1); fi
    fi
    [ -z "$jobs" ] || build_args+=(--parallel "$jobs")
    if [ -n "$target" ]; then build_args+=(--target "$target")
    elif [ "$action" = benchmarks ]; then
        build_args+=(--target PanguModuleBenchmarks PanguLogBenchmarks PanguMetaAccessBenchmarks)
    fi
    run cmake "${build_args[@]}"
fi
if [ "$test_action" -eq 1 ]; then
    test_args=(--preset "$preset-$action")
    [ "$explicit_graph" -eq 0 ] || test_args+=(--test-dir "$native_graph")
    run ctest "${test_args[@]}"
fi
if [ "$action" = mobile-link ]; then
    link_args=("-DPANGU_ENGINE_SOURCE_DIR=$source_root"
        "-DPANGU_TEST_ROOT=$build_root/Tests/ModuleLinkModes/$link_mode" "-DPANGU_TARGET_PRESET=$preset"
        "-DPANGU_LINK_MODE=$link_mode" "-DPANGU_ENGINE_BUILD_ROOT=$native_graph")
    [ -z "$jobs" ] || link_args+=("-DPANGU_TEST_BUILD_JOBS=$jobs")
    run cmake "${link_args[@]}" -P Tests/BuildSystem/ProjectIntegration/CrossCompileTests.cmake
fi
