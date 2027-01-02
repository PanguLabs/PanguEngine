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
benchmarks    Linux/macOS       构建当前配置的全部基准，不自动采样

选项
  --platform linux|macos|ios           默认当前桌面宿主；iOS 为 ARM64/iOS18.0
  --config Release|Debug               默认 Release
  --link-mode Modular|Monolithic      桌面默认 Modular，iOS 默认 Monolithic
  --target <目标名>                    仅用于 build，传入实际 CMake Target 名
  --project <目录或 Project.toml>     构建一个桌面项目（Editor Modular、Game Modular/Monolithic）
  --kind Editor|Game                  桌面默认 Editor，Monolithic 与 iOS 默认 Game
  --jobs <正整数>                      可选构建并行数，省略时沿用现有 Preset/环境
  --area <领域[,领域...]>             按领域构建并运行 fast/precommit/full
  --affected [--base <提交>]           按 Git 变更选择 fast/precommit 的领域
  --list-areas                       配置并列出当前桌面测试领域
  --fresh                             显式请求 cmake --fresh 重新配置
  --dry-run                           只显示命令，不检查工具链或执行构建

前置条件：CMake 4.0+、Ninja、LLVM_ROOT（Clang 23）；Linux 需要匹配的 libc++。
macOS/iOS 使用 MacPorts LLVM；iOS 还需要独立 iPhoneOS SDK，见 PANGU_IOS_SDK_PATH。
Linux 源码：/home/moozen/WindowsGit/PanguEngine；macOS/iOS：/Users/moozen/WindowsGit/PanguEngine。
产品目录：$HOME/PanguEngineBuild/{Linux,macOS,iOS}/<用途>/<链接模式>/<配置>，按宿主本地文件系统隔离。
桌面测试使用 Tests/Engine。基准使用 Benchmarks/<链接模式>/<配置>，关闭测试。
同一构建目录一次运行一个任务。每个操作显式复位基准开关。
独立测试专项的 cmake -P 命令见 Tests/BuildSystem/README.md。

示例：
  bash Scripts/build.sh fast
  bash Scripts/build.sh build --config Debug --target PanguEngineHost
  bash Scripts/build.sh build --kind Game --target PanguGame
  bash Scripts/build.sh full --link-mode Monolithic --dry-run
  bash Scripts/build.sh build --platform ios
EOF
}

fail() {
    printf '错误：%s；使用 bash Scripts/build.sh help 查看用法。\n' "$*" >&2
    exit 2
}

affected_error() {
    printf '错误：%s\n' "$*" >&2
    exit 1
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
areas=
list_areas=0
fresh=0
dry_run=0
affected=0
base=

while [ "$#" -gt 0 ]; do
    case "$1" in
        --help|-h|--list) action=help; action_set=1; shift ;;
        --list-areas) list_areas=1; shift ;;
        --area)
            [ "$#" -ge 2 ] && [[ $2 =~ ^[a-z0-9][a-z0-9-]*(,[a-z0-9][a-z0-9-]*)*$ ]] || fail '无效的 --area 参数'
            areas=${areas:+$areas,}$2
            shift 2 ;;
        --fresh) fresh=1; shift ;;
        --dry-run) dry_run=1; shift ;;
        --affected) affected=1; shift ;;
        --action|--platform|--config|--link-mode|--target|--jobs|--project|--kind|--base)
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
                --base)
                    [[ $2 =~ [^[:space:]] ]] || fail '--base 需要参数值'
                    [ -z "$base" ] || fail '只能指定一个 --base'
                    base=$2 ;;
            esac
            shift 2 ;;
        -*) fail "未知选项 $1" ;;
        *)
            [ "$action_set" -eq 0 ] || fail '请只指定一个操作'
            action=$1; action_set=1; shift ;;
    esac
done

case "$action" in
    help|configure|build|runtime|fast|precommit|full|benchmarks) ;;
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
if [ "$list_areas" -eq 1 ]; then
    [ "$action_set" -eq 0 ] && [ -z "$areas" ] || fail '--list-areas 不能与操作或 --area 同用'
    action=list-areas
fi
if [ -n "$areas" ]; then
    case "$action" in fast|precommit|full) ;; *) fail '--area 仅用于 fast/precommit/full' ;; esac
fi
[ -z "$base" ] || [ "$affected" -eq 1 ] || fail '--base 需要 --affected'
if [ "$affected" -eq 1 ]; then
    case "$action" in fast|precommit) ;; *) fail '--affected 仅用于桌面 fast/precommit' ;; esac
fi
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
    case "$action" in fast|precommit|full|benchmarks|list-areas) fail "$action 仅用于桌面平台" ;; esac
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

if [ "$affected" -eq 1 ]; then
    if [ -n "$areas" ]; then
        IFS=, read -r -a manual <<< "$areas"
        areas=
        for area in "${manual[@]}"; do
            [[ ,$areas, == *",$area,"* ]] || areas=${areas:+$areas,}$area
        done
    fi
    source "$source_root/Scripts/affected-git.sh"
    snapshot_args=("$source_root" "$action")
    [ -z "$base" ] || snapshot_args+=("$base")
    snapshot=$(get_affected_snapshot "${snapshot_args[@]}") || exit 1
    docs_only=0
    test_affected_docs_only "$source_root" "$snapshot" || docs_only=$?
    [ "$docs_only" -le 1 ] || exit 1
    print_affected_snapshot_summary "$action" "$snapshot"
    if [ "$docs_only" -eq 0 ] && [ -z "$areas" ]; then
        printf 'skip | 无变更或只有普通文档变更\n'
        exit 0
    fi
fi

run() {
    printf '> '
    printf '%q ' "$@"
    printf '\n'
    if [ "$dry_run" -eq 1 ]; then return 0; fi
    if [ "$test_action" -eq 0 ]; then "$@"; return; fi
    # Bash 3.2 的 time 计墙钟时间，命令输出仍实时写回原来的两个流。
    local TIMEFORMAT='%R' elapsed code=0
    elapsed=$( { time "$@" >&3 2>&4; } 2>&1 ) || code=$?
    elapsed=${elapsed/,/.}
    if [ "$1" = ctest ]; then
        local python
        local report_args=("--areas=$areas")
        if [ "$affected" -eq 1 ]; then report_args+=(--selection "$affected_report"); fi
        if ! IFS= read -r python < "$graph/PanguTestPython.txt" ||
           ! "$python" -B "$source_root/Scripts/test-performance.py" "$junit" "$platform" "$action" \
                "$config" "$kind" "$link_mode" "$code" "$configure_time" "$build_time" "$elapsed" "${report_args[@]}"; then
            printf '警告：测试性能报告生成失败\n' >&2
        fi
    elif [ "$2" = --build ]; then
        build_time=$elapsed
    else
        configure_time=$elapsed
    fi
    return "$code"
} 3>&1 4>&2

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

test_graph=$test_action
if [ "$list_areas" -eq 1 ]; then test_graph=1; fi
benchmarks=OFF
if [ "$action" = benchmarks ]; then
    benchmarks=ON
fi
testing=OFF
if [ "$test_graph" -eq 1 ]; then testing=ON; fi
configure_preset=$preset
graph="$build_root/$kind/$link_mode/$config"
launcher_args=("-DplatformRoot=$build_root" "-Dkind=$kind" "-Dmode=$link_mode" "-Dconfig=$config")
if [ "$test_graph" -eq 1 ]; then
    configure_preset=$preset-tests
    graph="$build_root/Tests/Engine"
    launcher_args+=(-DtestGraph=ON)
elif [ "$action" = benchmarks ]; then
    graph="$build_root/Benchmarks/$link_mode/$config"
    launcher_args+=(-DbenchmarkGraph=ON "-Djobs=$jobs")
fi
configure_args=(--preset "$configure_preset" "-DCMAKE_BUILD_TYPE=$config" "-DPANGU_LINK_MODE=$link_mode"
    "-DBUILD_TESTING=$testing" "-DPANGU_BUILD_ENGINE_TESTS=$testing"
    "-DPANGU_BUILD_BENCHMARKS=$benchmarks" "-DPANGU_BUILD_META_BENCHMARKS=$benchmarks")
[ "$fresh" -eq 0 ] || configure_args+=(--fresh)
explicit_product_graph=0
if [ "$mobile" -eq 1 ] || [ "$config" != Release ] || [ "$kind" = Game ]; then
    explicit_product_graph=1
fi
if [ "$affected" -eq 1 ]; then
    analyzer="$graph/BuildTools/PanguBuildTool/PanguBuildTool"
    analysis_args=(affected-tests --manifest "$graph/Affected/Manifest.json" --tier "$action"
        --platform "$platform" --config "$config" --kind "$kind" --mode "$link_mode")
    [ -z "$areas" ] || analysis_args+=(--area "$areas")
    if [ "$dry_run" -eq 1 ]; then
        if [ "$fresh" -eq 1 ] || [ ! -x "$analyzer" ]; then
            printf 'fallback | 预览 %s 完整层级：请求 Fresh 或缺少宿主分析器；手选领域尚未验证\n' "$action"
            exit 0
        fi
        analysis_args+=(--preview)
    else
        run_id="$(date +%s)-$$-$RANDOM-$RANDOM"
        affected_report="$graph/Affected/$run_id.json"
        [ ! -e "$affected_report" ] && [ ! -L "$affected_report" ] || affected_error '本次影响决定路径已存在'
        trap 'rm -f -- "$affected_report" || :' EXIT
        launcher_args+=("-DaffectedRunId=$run_id")
        analysis_args+=(--run-id "$run_id" --report "$affected_report")
    fi
fi
configure_args=("${launcher_args[@]}"
    -P "$source_root/cmake/ConfigureEngineRoot.cmake" -- "${configure_args[@]}"
    "-DPANGU_TARGET_KIND=$kind" -B "$graph")

printf '源码：%s\n构建：%s；%s / %s / %s；操作 %s\n' "$source_root" "$graph" "$config" "$kind" "$link_mode" "$action"
cd -- "$source_root"
if [ "$affected" -eq 0 ] || [ "$dry_run" -eq 0 ]; then run cmake "${configure_args[@]}"; fi
if [ "$affected" -eq 1 ]; then
    if [ "$dry_run" -eq 0 ]; then
        current=$(get_affected_snapshot "${snapshot_args[@]}") || exit 1
        [ "$snapshot" = "$current" ] || affected_error '配置期间 Git 快照已变化，请重试'
    fi
    # 保留最后一个换行，并转换 Bash 命令替换会丢弃的 NUL，使正则拒绝它。
    control=$(printf '%s\n' "$snapshot" | "$analyzer" "${analysis_args[@]}" | tr '\000' '\001' && printf '.') || exit "$?"
    [[ $control == *$'\n.' ]] || affected_error '影响分析器的控制行缺少终止换行'
    control=${control%$'\n.'}
    control=${control%$'\r'}
    slug='[a-z0-9][a-z0-9-]*'
    target_pattern='[a-zA-Z0-9_.+-]+'
    selected_pattern="^v1\|selected\|($slug(,$slug)*)\|($target_pattern(,$target_pattern)*)$"
    if [[ $control =~ $selected_pattern ]]; then
        selection_mode=selected
        selected=${BASH_REMATCH[1]}
        reported_targets=${BASH_REMATCH[3]}
    elif [ "$control" = 'v1|fallback||' ]; then
        selection_mode=fallback
        selected=
        reported_targets=
    else
        affected_error '影响分析器的控制行无效'
    fi
    if [ "$dry_run" -eq 0 ]; then
        IFS= read -r python < "$graph/PanguTestPython.txt" || affected_error '缺少配置的 Python 路径'
        IFS=$'\t' read -r version branch head strategy base_oid <<< "${snapshot%%$'\n'*}"
        "$python" -B "$source_root/Scripts/affected_decision.py" "$affected_report" "$run_id" "$control" \
            "$action" "$platform" "$config" "$kind" "$link_mode" "$branch" "$head" "$strategy" "$base_oid" \
            "${snapshot##*$'\t'}" "--manual=$areas" || affected_error '影响决定验证失败'
    fi

    # 回退仍校验手选领域，但整层构建和发现均不使用局部限制。
    areas_to_validate=${selected:-$areas}
    if [ "$selection_mode" = selected ] && [ -n "$areas" ]; then
        IFS=, read -r -a manual <<< "$areas"
        for area in "${manual[@]}"; do
            [[ ,$selected, == *",$area,"* ]] || affected_error "影响决定缺少手选领域 $area"
        done
    fi
    if [ -n "$areas_to_validate" ] && { [ "$dry_run" -eq 0 ] || [ "$selection_mode" = selected ]; }; then
        catalog="$graph/PanguTestAreas.txt"
        IFS=, read -r -a requested <<< "$areas_to_validate"
        area_targets=()
        seen_areas=,
        unmatched=,$reported_targets,
        for area in "${requested[@]}"; do
            [[ $seen_areas != *",$area,"* ]] || affected_error "影响决定重复选择领域 $area"
            seen_areas+="$area,"
            entry=$(awk -v area="$area" -v tier="$action" '
                $1==area && $2==tier {sub(/\r$/, ""); print}
            ' "$catalog")
            entry_pattern="^$area $action ($target_pattern)$"
            [[ $entry =~ $entry_pattern ]] || affected_error "测试领域目录缺少唯一的目标 [$area $action]"
            area_target=${BASH_REMATCH[1]}
            if [ "$selection_mode" = selected ]; then
                [[ $unmatched == *",$area_target,"* ]] || affected_error '影响分析器的目标与测试领域目录不一致'
                unmatched=${unmatched/",$area_target,"/,}
            fi
            area_targets+=("$area_target")
        done
        [ "$selection_mode" != selected ] || [ "$unmatched" = , ] ||
            affected_error '影响分析器的目标与测试领域目录不一致'
    fi
    areas=$selected
    printf '%s | %s\n' "$selection_mode" "${areas:-$action}"
    [ "$dry_run" -eq 0 ] || exit 0
elif [ "$list_areas" -eq 1 ] || [ -n "$areas" ]; then
    catalog="$graph/PanguTestAreas.txt"
    if [ "$list_areas" -eq 1 ]; then
        run awk '!seen[$1]++ {print $1}' "$catalog"
        exit 0
    fi
    IFS=, read -r -a requested <<< "$areas"
    area_targets=()
    for area in "${requested[@]}"; do
        if [ "$dry_run" -eq 1 ]; then
            area_target=$(awk -F '-' '{for(i=1;i<=NF;i++) printf "%s%s",toupper(substr($i,1,1)),substr($i,2)}' <<< "pangu-tests-$action-area-$area")
        else
            area_target=$(awk -v area="$area" -v tier="$action" '$1==area && $2==tier {print $3}' "$catalog")
            [ -n "$area_target" ] || fail "Area '$area' 在 $action 无可用测试，请用 --list-areas 查看当前领域"
        fi
        area_targets+=("$area_target")
    done
fi
if [ "$action" != configure ] && [ "$action" != benchmarks ]; then
    build_preset=$preset
    [ "$test_action" -eq 0 ] || build_preset=$preset-$action
    build_args=(--build --preset "$build_preset")
    if [ "$test_action" -eq 0 ] && { [ "$test_graph" -eq 1 ] || [ "$explicit_product_graph" -eq 1 ]; }; then
        build_args=(--build "$graph")
    fi
    [ -z "$jobs" ] || build_args+=(--parallel "$jobs")
    if [ -n "$target" ]; then build_args+=(--target "$target"); fi
    if [ -n "$areas" ]; then build_args+=(--target "${area_targets[@]}"); fi
    run cmake "${build_args[@]}"
fi
if [ "$test_action" -eq 1 ]; then
    test_args=(--preset "$preset-$action")
    junit="$graph/PanguTest-$$-$RANDOM-$RANDOM.xml"
    if [ -n "$areas" ]; then
        PANGU_CTEST_SELECTION="$action,$areas" run ctest "${test_args[@]}" -L "^area[.](${areas//,/|})$" --output-junit "$junit"
    elif [ "$affected" -eq 1 ]; then
        (unset PANGU_CTEST_SELECTION; run ctest "${test_args[@]}" --output-junit "$junit")
    else
        run ctest "${test_args[@]}" --output-junit "$junit"
    fi
fi
