cmake_minimum_required(VERSION 4.0)

if(NOT IS_DIRECTORY "${PANGU_SOURCE_ROOT}/Scripts" OR NOT DEFINED PANGU_TEST_ROOT)
    message(FATAL_ERROR "BuildScriptsTests requires PANGU_SOURCE_ROOT and PANGU_TEST_ROOT")
endif()

if(CMAKE_HOST_WIN32)
    find_program(shell NAMES powershell REQUIRED)
    set(script "${PANGU_SOURCE_ROOT}/Scripts/build.ps1")
    set(launcher
        "${shell}"
        -NoProfile
        -ExecutionPolicy
        Bypass
        -File
    )
    set(platform windows)
    set(mobile android)
    set(foreign macos)
    set(dry -DryRun)
    set(platformFlag -Platform)
    set(configFlag -Config)
    set(modeFlag -LinkMode)
    set(targetFlag -Target)
    set(jobsFlag -Jobs)
    set(freshFlag -Fresh)
else()
    find_program(shell NAMES bash REQUIRED)
    set(script "${PANGU_SOURCE_ROOT}/Scripts/build.sh")
    set(launcher "${shell}")
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        set(platform macos)
        set(mobile ios)
        set(foreign linux)
    else()
        set(platform linux)
        set(mobile ios)
        set(foreign macos)
    endif()
    set(dry --dry-run)
    set(platformFlag --platform)
    set(configFlag --config)
    set(modeFlag --link-mode)
    set(targetFlag --target)
    set(jobsFlag --jobs)
    set(freshFlag --fresh)
endif()

if(NOT EXISTS "${script}")
    message(FATAL_ERROR "Missing build entry: ${script}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DtestRoot=${PANGU_TEST_ROOT}/benchmark-layout"
    -P "${CMAKE_CURRENT_LIST_DIR}/BenchmarkRootTests.cmake" COMMAND_ERROR_IS_FATAL ANY)

# 仅复制脚本到带空格的最小假仓库，验证 CLI 边界，不复制或编译引擎源码。
set(fixture "${PANGU_TEST_ROOT}/repository with spaces")
set(stubs "${PANGU_TEST_ROOT}/stub tools")
set(log "${PANGU_TEST_ROOT}/calls.log")
file(
    MAKE_DIRECTORY
        "${fixture}/Scripts"
        "${stubs}"
        "${PANGU_TEST_ROOT}/caller"
)
file(COPY "${script}" "${PANGU_SOURCE_ROOT}/Scripts/test-performance.py"
    "${PANGU_SOURCE_ROOT}/Scripts/affected_decision.py" DESTINATION "${fixture}/Scripts")
find_package(Python3 COMPONENTS Interpreter REQUIRED)
execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_LIST_DIR}/TestPerformance.py"
    "${fixture}/Scripts/test-performance.py" "${PANGU_TEST_ROOT}" COMMAND_ERROR_IS_FATAL ANY)
file(WRITE "${fixture}/CMakePresets.json" "{}\n")
if(NOT CMAKE_HOST_WIN32)
    set(ENV{HOME} "${PANGU_TEST_ROOT}/home")
endif()
get_filename_component(scriptName "${script}" NAME)
set(script "${fixture}/Scripts/${scriptName}")

function(_pangu_run_build_script expected)
    execute_process(
        COMMAND
            ${launcher} "${script}" ${ARGN}
        WORKING_DIRECTORY "${PANGU_TEST_ROOT}/caller"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        TIMEOUT 30
    )
    if(NOT "${result}" STREQUAL "${expected}")
        message(FATAL_ERROR "Unexpected exit ${result}, expected ${expected}: ${ARGN}\n${output}\n${error}")
    endif()
    set(output "${output}\n${error}" PARENT_SCOPE)
endfunction()

function(_pangu_require_build_output needle)
    string(
        FIND "${output}"
        "${needle}"
        index
    )
    if(index LESS 0)
        message(FATAL_ERROR "Missing '${needle}':\n${output}")
    endif()
endfunction()

function(_pangu_reject_build_output needle)
    string(
        FIND "${output}"
        "${needle}"
        index
    )
    if(NOT index LESS 0)
        message(FATAL_ERROR "Unexpected '${needle}':\n${output}")
    endif()
endfunction()

# PATH 替身用于观察真实进程调用顺序及失败传播；无参数帮助和预览也不得执行它们。
set(ENV{PANGU_STUB_LOG} "${log}")
set(ENV{PANGU_STUB_FAIL} "")
if(CMAKE_HOST_WIN32)
    set(ENV{PATH} "${stubs};$ENV{PATH}")
    file(
        WRITE "${stubs}/cmake.cmd"
        [=[@echo off
set stage=configure
if "%~1"=="--build" set stage=build
echo %stage%>>"%PANGU_STUB_LOG%"
echo %CD%>>"%PANGU_STUB_LOG%"
if "%PANGU_STUB_FAIL%"=="%stage%" exit /b 37
exit /b 0
]=]
    )
    file(
        WRITE "${stubs}/ctest.ps1"
        [=[Add-Content -LiteralPath $env:PANGU_STUB_LOG -Value 'test'
$junitIndex = [Array]::IndexOf($args, '--output-junit')
if ($junitIndex -ge 0) { Copy-Item -LiteralPath $env:PANGU_STUB_XML -Destination $args[$junitIndex + 1] -Force }
if ($env:PANGU_STUB_FAIL -eq 'test') { exit 37 }
exit 0
]=]
    )
else()
    set(ENV{PATH} "${stubs}:$ENV{PATH}")
    file(
        WRITE "${stubs}/cmake"
        [=[#!/bin/sh
stage=configure
if [ "$1" = --build ]; then stage=build; fi
printf '%s\n%s\n' "$stage" "$PWD" >> "$PANGU_STUB_LOG"
if [ "$PANGU_STUB_FAIL" = "$stage" ]; then exit 37; fi
]=]
    )
    file(
        WRITE "${stubs}/ctest"
        [=[#!/bin/sh
printf 'test\n' >> "$PANGU_STUB_LOG"
while [ "$#" -gt 1 ]; do
    if [ "$1" = --output-junit ]; then cp "$PANGU_STUB_XML" "$2"; break; fi
    shift
done
if [ "$PANGU_STUB_FAIL" = test ]; then exit 37; fi
exit 0
]=]
    )
    file(
        CHMOD
            "${stubs}/cmake"
            "${stubs}/ctest"
        PERMISSIONS
            OWNER_READ
            OWNER_WRITE
            OWNER_EXECUTE
            GROUP_READ
            GROUP_EXECUTE
            WORLD_READ
            WORLD_EXECUTE
    )
endif()
file(WRITE "${log}" "")

_pangu_run_build_script(0)
foreach(
    action
    IN
    ITEMS
        configure
        build
        runtime
        fast
        precommit
        full
        benchmarks
)
    _pangu_require_build_output("${action}")
endforeach()
_pangu_run_build_script(0 help)
foreach(
    action
    IN
    ITEMS
        configure
        build
        runtime
        fast
        precommit
        full
        benchmarks
)
    _pangu_run_build_script(
        0
        "${action}"
        "${dry}"
    )
    _pangu_require_build_output("--preset")
    _pangu_require_build_output("${platform}")
    _pangu_require_build_output("-DCMAKE_BUILD_TYPE=Release")
    _pangu_require_build_output("-DPANGU_LINK_MODE=Modular")
    _pangu_require_build_output("ConfigureEngineRoot.cmake")
    string(REPLACE "\\" "/" normalizedOutput "${output}")
    if(action MATCHES "^(fast|precommit|full)$")
        _pangu_require_build_output("--preset ${platform}-tests")
        _pangu_require_build_output("-DtestGraph=ON")
        if(NOT normalizedOutput MATCHES "-B [^\n]*Tests/Engine[' ]*\r?\n")
            message(FATAL_ERROR "Test configure must select the fixed Engine test root: ${output}")
        endif()
        _pangu_require_build_output("-DBUILD_TESTING=ON")
        _pangu_require_build_output("-DPANGU_BUILD_ENGINE_TESTS=ON")
    elseif(action STREQUAL "benchmarks")
        _pangu_require_build_output("-DbenchmarkGraph=ON")
        _pangu_require_build_output("-DBUILD_TESTING=OFF")
        _pangu_require_build_output("-DPANGU_BUILD_ENGINE_TESTS=OFF")
        if(NOT normalizedOutput MATCHES "Benchmarks/Modular/Release")
            message(FATAL_ERROR "Incorrect benchmark configuration root: ${output}")
        endif()
    else()
        _pangu_reject_build_output("-DtestGraph=ON")
        if(NOT normalizedOutput MATCHES "-B [^\n]*Editor/Modular/Release[' ]*\r?\n")
            message(FATAL_ERROR "Default configure must select the formal Editor configuration root: ${output}")
        endif()
        _pangu_require_build_output("-DBUILD_TESTING=OFF")
        _pangu_require_build_output("-DPANGU_BUILD_ENGINE_TESTS=OFF")
    endif()
    _pangu_reject_build_output("PANGU_BUILD_SAMPLES")
    if(action STREQUAL "benchmarks")
        _pangu_require_build_output("-DPANGU_BUILD_BENCHMARKS=ON")
        _pangu_require_build_output("-DPANGU_BUILD_META_BENCHMARKS=ON")
    else()
        _pangu_require_build_output("-DPANGU_BUILD_BENCHMARKS=OFF")
        _pangu_require_build_output("-DPANGU_BUILD_META_BENCHMARKS=OFF")
    endif()
    if(action MATCHES "^(fast|precommit|full)$")
        _pangu_require_build_output("${platform}-${action}")
        _pangu_require_build_output("ctest")
    else()
        _pangu_reject_build_output("ctest --preset")
    endif()
    if(action MATCHES "^(configure|benchmarks)$")
        _pangu_reject_build_output("--build")
    else()
        _pangu_require_build_output("--build")
    endif()
endforeach()
_pangu_run_build_script(
    2
    samples
    "${dry}"
)
_pangu_run_build_script(
    0
    build
    "${dry}"
    "${targetFlag}"
    PanguEngineHost
)
_pangu_require_build_output("PanguEngineHost")
_pangu_require_build_output("-DPANGU_BUILD_ENGINE_TESTS=OFF")
_pangu_reject_build_output("PANGU_BUILD_SAMPLES")
_pangu_run_build_script(
    0
    build
    "${dry}"
    "${configFlag}"
    Debug
    "${modeFlag}"
    Monolithic
    "${freshFlag}"
    "${jobsFlag}"
    2
    "${targetFlag}"
    "Target With Spaces"
)
_pangu_require_build_output("-DCMAKE_BUILD_TYPE=Debug")
_pangu_require_build_output("-DPANGU_LINK_MODE=Monolithic")
_pangu_require_build_output("--fresh")
_pangu_require_build_output("--parallel")
if(CMAKE_HOST_WIN32)
    _pangu_require_build_output("'Target With Spaces'")
    _pangu_require_build_output([=[Game\Monolithic\Debug]=])
    _pangu_reject_build_output([=[Game\Monolithic\Debug\Native]=])
    set(projectFlag -Project)
    set(kindFlag -Kind)
else()
    _pangu_require_build_output("Target\\ With\\ Spaces")
    _pangu_require_build_output("Game/Monolithic/Debug")
    _pangu_reject_build_output("Game/Monolithic/Debug/Native")
    set(projectFlag --project)
    set(kindFlag --kind)
endif()
_pangu_require_build_output("-DPANGU_TARGET_KIND=Game")
_pangu_run_build_script(0 build ${dry} ${projectFlag} "game with spaces/Project.toml" ${kindFlag} Game ${targetFlag} MyGameDeployGame)
_pangu_require_build_output("-Dkind=Game")
_pangu_require_build_output("-Dtarget=MyGameDeployGame")
if(CMAKE_HOST_WIN32)
    _pangu_require_build_output([=[caller\game with spaces\Project.toml]=])
else()
    _pangu_require_build_output("caller/game\\ with\\ spaces/Project.toml")
endif()
_pangu_run_build_script(0 build ${dry} ${projectFlag} MyGame)
if(CMAKE_HOST_WIN32)
    _pangu_require_build_output([=[caller\MyGame]=])
else()
    _pangu_require_build_output("caller/MyGame")
endif()
_pangu_require_build_output("-Dkind=Editor")
_pangu_require_build_output("-DlinkMode=Modular")
file(
    TO_NATIVE_PATH
    "Game/Modular/Release"
    gameModularPath
)
file(
    TO_NATIVE_PATH
    "Game/Modular/Debug"
    gameModularDebugPath
)
_pangu_run_build_script(
    0
    build
    ${dry}
    ${kindFlag}
    Game
    ${targetFlag}
    PanguGame
)
_pangu_require_build_output("-DPANGU_TARGET_KIND=Game")
_pangu_require_build_output("-DPANGU_LINK_MODE=Modular")
_pangu_require_build_output("${gameModularPath}")
_pangu_require_build_output("--target PanguGame")
_pangu_run_build_script(
    0
    configure
    ${dry}
    ${kindFlag}
    Game
    ${configFlag}
    Debug
)
_pangu_require_build_output("${gameModularDebugPath}")
_pangu_reject_build_output("--build")
_pangu_run_build_script(
    0
    fast
    ${dry}
    ${kindFlag}
    Game
)
_pangu_require_build_output("-DPANGU_TARGET_KIND=Game")
_pangu_require_build_output("--build --preset ${platform}-fast")
_pangu_require_build_output("ctest --preset ${platform}-fast")
string(REPLACE "\\" "/" normalizedOutput "${output}")
if(NOT normalizedOutput MATCHES "-B [^\n]*Tests/Engine[' ]*\r?\n")
    message(FATAL_ERROR "Explicit target kind must select the same Engine test root: ${output}")
endif()
_pangu_run_build_script(0 full ${dry} ${configFlag} Debug ${modeFlag} Monolithic ${kindFlag} Game ${jobsFlag} 2 ${freshFlag})
_pangu_require_build_output("-DCMAKE_BUILD_TYPE=Debug")
_pangu_require_build_output("-DPANGU_LINK_MODE=Monolithic")
_pangu_require_build_output("-DPANGU_TARGET_KIND=Game")
_pangu_require_build_output("--fresh")
_pangu_require_build_output("--parallel 2")
string(REPLACE "\\" "/" normalizedOutput "${output}")
if(NOT normalizedOutput MATCHES "-B [^\n]*Tests/Engine[' ]*\r?\n")
    message(FATAL_ERROR "Changing the configuration must select the same Engine test root: ${output}")
endif()
_pangu_run_build_script(
    0
    build
    ${dry}
    ${kindFlag}
    Editor
)
_pangu_require_build_output("--build --preset ${platform}")
_pangu_run_build_script(
    2
    build
    ${dry}
    ${kindFlag}
    Editor
    ${modeFlag}
    Monolithic
)
_pangu_require_build_output("Kind Editor 仅支持 Modular")
_pangu_run_build_script(
    2
    build
    ${dry}
    ${kindFlag}
    Server
)
_pangu_run_build_script(2 build ${dry} ${projectFlag} MyGame ${kindFlag} Server)
_pangu_run_build_script(
    0
    build
    ${dry}
    ${projectFlag}
    MyGame
    ${kindFlag}
    Game
    ${modeFlag}
    Monolithic
    ${targetFlag}
    MyGameDeployGame
)
_pangu_require_build_output("-Dkind=Game")
_pangu_require_build_output("-DlinkMode=Monolithic")
_pangu_require_build_output("-Dtarget=MyGameDeployGame")
_pangu_require_build_output("BuildDesktopProject.cmake")
_pangu_run_build_script(
    0
    build
    ${dry}
    ${projectFlag}
    MyGame
    ${modeFlag}
    Monolithic
)
_pangu_require_build_output("-Dkind=Game")
_pangu_require_build_output("-DlinkMode=Monolithic")
_pangu_run_build_script(
    2
    build
    ${dry}
    ${projectFlag}
    MyGame
    ${kindFlag}
    Editor
    ${modeFlag}
    Monolithic
)
_pangu_require_build_output("Kind Editor 仅支持 Modular")

if(CMAKE_HOST_WIN32 OR CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
    foreach(mode IN ITEMS Modular Monolithic)
        foreach(config IN ITEMS Debug Release)
            _pangu_run_build_script(0 build ${dry} ${platformFlag} ${mobile} ${modeFlag} ${mode} ${configFlag} ${config})
            string(REPLACE "\\" "/" output "${output}")
            if(NOT output MATCHES "-B [^\n]*Game/${mode}/${config}[' ]*\r?\n"
                OR NOT output MATCHES "--build [^\n]*Game/${mode}/${config}[' ]*\r?\n")
                message(FATAL_ERROR "Configure and build must select the same mobile configuration root: ${output}")
            endif()
        endforeach()
    endforeach()
    _pangu_run_build_script(
        0
        build
        "${dry}"
        "${platformFlag}"
        "${mobile}"
    )
    _pangu_require_build_output("${mobile}-arm64")
    _pangu_require_build_output("-DPANGU_LINK_MODE=Monolithic")
    _pangu_require_build_output("-DBUILD_TESTING=OFF")
    _pangu_run_build_script(
        0
        build
        ${dry}
        ${platformFlag}
        ${mobile}
        ${kindFlag}
        Game
    )
    _pangu_require_build_output("${mobile}-arm64")
    _pangu_run_build_script(
        2
        build
        ${dry}
        ${platformFlag}
        ${mobile}
        ${kindFlag}
        Editor
    )
    _pangu_require_build_output("仅支持 Kind Game")
    _pangu_run_build_script(
        2
        mobile-link
        "${dry}"
        "${platformFlag}"
        "${mobile}"
    )
    _pangu_require_build_output("未知操作 mobile-link")
    foreach(
        action
        IN
        ITEMS
            fast
            precommit
            full
            samples
            benchmarks
    )
        _pangu_run_build_script(
            2
            "${action}"
            "${dry}"
            "${platformFlag}"
            "${mobile}"
        )
    endforeach()
endif()
_pangu_run_build_script(
    2
    build
    "${dry}"
    "${platformFlag}"
    "${foreign}"
)
_pangu_run_build_script(
    2
    mobile-link
    "${dry}"
)
_pangu_require_build_output("未知操作 mobile-link")
_pangu_run_build_script(
    2
    full
    "${dry}"
    "${targetFlag}"
    PanguFoundation
)
_pangu_run_build_script(
    2
    configure
    "${dry}"
    "${targetFlag}"
    PanguFoundation
)
_pangu_run_build_script(
    2
    build
    "${dry}"
    "${jobsFlag}"
    0
)
_pangu_run_build_script(
    2
    build
    "${dry}"
    "${configFlag}"
    Unsupported
)
_pangu_run_build_script(
    2
    build
    "${dry}"
    "${modeFlag}"
    Unsupported
)
_pangu_run_build_script(2 unknown-action)
_pangu_run_build_script(2 --unknown-option)
if(NOT CMAKE_HOST_WIN32)
    _pangu_run_build_script(
        2
        build
        --platform
    )
endif()
file(READ "${log}" calls)
if(NOT calls STREQUAL "")
    message(FATAL_ERROR "Help/dry-run/rejected input executed tools: ${calls}")
endif()

if(CMAKE_HOST_WIN32)
    set(graph "${fixture}/Build/Windows/Tests/Engine")
elseif(platform STREQUAL "linux")
    set(graph "$ENV{HOME}/PanguEngineBuild/Linux/Tests/Engine")
else()
    set(graph "$ENV{HOME}/PanguEngineBuild/macOS/Tests/Engine")
endif()
file(MAKE_DIRECTORY "${graph}")
file(WRITE "${graph}/PanguTestPython.txt" "${Python3_EXECUTABLE}\n")
set(exampleXml "${PANGU_TEST_ROOT}/example.xml")
cmake_path(NATIVE_PATH exampleXml nativeXml)
set(ENV{PANGU_STUB_XML} "${nativeXml}")
file(WRITE "${exampleXml}" [=[<testsuite><testcase name="Example" time="0.25">
<properties><property name="cmake_labels" value="area.scene-graph;run.fast"/></properties>
</testcase></testsuite>]=])
foreach(failure IN ITEMS configure build test none)
    file(WRITE "${log}" "")
    set(ENV{PANGU_STUB_FAIL} "${failure}")
    if(failure STREQUAL "none")
        _pangu_run_build_script(0 fast)
    else()
        _pangu_run_build_script(37 fast)
    endif()
    file(STRINGS "${log}" calls)
    if(CMAKE_HOST_WIN32)
        string(
            REPLACE "/"
            "\\"
            expectedRoot
            "${fixture}"
        )
    else()
        set(expectedRoot "${fixture}")
    endif()
    set(expected
        configure
        "${expectedRoot}"
    )
    if(NOT failure STREQUAL "configure")
        list(
            APPEND expected
            build
            "${expectedRoot}"
        )
    endif()
    if(failure STREQUAL "test" OR failure STREQUAL "none")
        list(APPEND expected test)
        _pangu_require_build_output("Test Summary")
        _pangu_require_build_output("Slowest tests")
        file(READ "${graph}/Testing/Performance/fast.json" report)
        string(JSON code GET "${report}" exit_code)
        if((failure STREQUAL "test" AND NOT code EQUAL 37) OR (failure STREQUAL "none" AND NOT code EQUAL 0))
            message(FATAL_ERROR "Performance report lost CTest exit code: ${code}")
        endif()
    endif()
    if(NOT calls STREQUAL expected)
        message(FATAL_ERROR "Wrong phase order/root for ${failure}: '${calls}', expected '${expected}'")
    endif()
endforeach()

if(CMAKE_HOST_WIN32)
    set(areaFlag -Area)
    set(listFlag -ListAreas)
    set(affectedFlag -Affected)
    set(baseFlag -Base)
else()
    set(areaFlag --area)
    set(listFlag --list-areas)
    set(affectedFlag --affected)
    set(baseFlag --base)
endif()
file(WRITE "${graph}/PanguTestAreas.txt"
    "ecs fast PanguTestsFastAreaEcs\necs full PanguTestsFullAreaEcs\n"
    "scene-graph fast PanguTestsFastAreaSceneGraph\nwindow full PanguTestsFullAreaWindow\n")
file(WRITE "${log}" "")
_pangu_run_build_script(0 "${listFlag}")
_pangu_require_build_output("scene-graph")
_pangu_require_build_output("window")
_pangu_run_build_script(2 fast "${areaFlag}" "ecs,window")
_pangu_run_build_script(2 fast "${areaFlag}" unknown)
_pangu_run_build_script(2 fast "${areaFlag}" "ecs,")
_pangu_run_build_script(2 fast "${areaFlag}" "ecs|build")
_pangu_run_build_script(2 build "${areaFlag}" ecs)
_pangu_run_build_script(2 fast "${listFlag}")
_pangu_run_build_script(2 full "${affectedFlag}")
_pangu_run_build_script(2 fast "${baseFlag}" HEAD)
_pangu_run_build_script(2 fast "${affectedFlag}" "${baseFlag}" HEAD "${baseFlag}" HEAD)
_pangu_run_build_script(2 "${listFlag}" "${affectedFlag}")
file(STRINGS "${log}" calls REGEX "^(build|test)$")
if(calls)
    message(FATAL_ERROR "Listing or invalid selection started a build/test: ${calls}")
endif()
_pangu_run_build_script(0 fast "${areaFlag}" "scene-graph")
_pangu_require_build_output("--target PanguTestsFastAreaSceneGraph")
file(READ "${graph}/Testing/Performance/fast.json" report)
string(JSON area GET "${report}" scope areas 0)
if(NOT area STREQUAL "scene-graph")
    message(FATAL_ERROR "Area selection missing in performance report")
endif()
_pangu_run_build_script(0 fast "${areaFlag}" "ecs,scene-graph")
_pangu_require_build_output("--target PanguTestsFastAreaEcs PanguTestsFastAreaSceneGraph")
_pangu_require_build_output("ctest --preset ${platform}-fast -L")
string(REPLACE "\\" "" output "${output}")
_pangu_require_build_output("^area[.](ecs|scene-graph)$")
file(WRITE "${exampleXml}" "broken")
_pangu_run_build_script(0 precommit)
set(ENV{PANGU_STUB_FAIL} test)
_pangu_run_build_script(37 precommit)

message(STATUS "Build script CLI, preview, configuration isolation and failure propagation passed (${platform})")
