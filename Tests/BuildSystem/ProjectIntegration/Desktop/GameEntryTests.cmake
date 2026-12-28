cmake_minimum_required(VERSION 4.0)

set(desktopTestName GameEntry)
include("${CMAKE_CURRENT_LIST_DIR}/DesktopTestSetup.cmake")

# Windows 的 DXC 要在夹具内写入 Overlay Shader 中间产物。
set(fixture "${PANGU_TEST_ROOT}/Engine")
include("${projectIntegrationTests}/NativeEngineFixture.cmake")
include("${projectIntegrationTests}/CheckProjectConsumerGraph.cmake")
include("${projectIntegrationTests}/IntegrationProjectFixture.cmake")
_pangu_prepare_native_engine_fixture("${PANGU_ENGINE_SOURCE_DIR}" "${fixture}" fixtureToolArgs Shaders)
_pangu_prepare_integration_projects("${fixture}" "${PANGU_TEST_ROOT}" entryProjectFixtureGameA entryProjectFixtureGameB)
_pangu_pin_integration_projects("${fixture}" "${entryProjectFixtureGameB}")
set(entryHome "${PANGU_TEST_ROOT}/Home")
file(MAKE_DIRECTORY "${entryHome}")
set(entryEnvironment "${CMAKE_COMMAND}" -E env "HOME=${entryHome}")

function(configure mode kind fixtureRoot name)
    set(project "${entryProject${name}}")
    set(launcher "${fixtureRoot}/cmake/ProjectConsumer")
    if(name STREQUAL "FixtureGameB")
        set(launcher "${project}")
    endif()
    if(CMAKE_HOST_WIN32)
        set(projectPlatform "${project}/Build/Windows")
    elseif(CMAKE_HOST_APPLE)
        set(projectPlatform "${entryHome}/PanguProjectBuild/${name}/macOS")
    else()
        set(projectPlatform "${entryHome}/PanguProjectBuild/${name}/Linux")
    endif()
    set(binary "${projectPlatform}/${kind}/${mode}/Release")
    set(producer "${PANGU_TEST_ROOT}/Producer/${kind}-${mode}")
    _pangu_run_project_command(PASS ""
        "${CMAKE_COMMAND}" -S "${launcher}" -B "${binary}" -G Ninja
        ${projectCompilerArgs} ${fixtureToolArgs}
        "-DPANGU_ENGINE_SOURCE_DIR=${fixtureRoot}" "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
        "-DPANGU_PROJECT_MANIFEST=${project}/Project.toml"
        -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF "-DPANGU_LINK_MODE=${mode}" "-DPANGU_TARGET_KIND=${kind}")
    _pangu_check_project_consumer_graph("${binary}" "${producer}")
    set(binary "${binary}" PARENT_SCOPE)
    set(producer "${producer}" PARENT_SCOPE)
endfunction()

function(check_events stdout expected)
    string(
        REGEX MATCHALL "game [^\r\n]+|EngineHost closed"
        events
        "${stdout}"
    )
    if(NOT events STREQUAL expected)
        message(FATAL_ERROR "Expected '${expected}', got '${events}'\n${stdout}")
    endif()
endfunction()

function(check_game name scene exit expected)
    _pangu_run_project_command(
        "${exit}"
        ""
        ${entryEnvironment} "${hosts}"
        --project
        "${entryProject${name}}/Project.toml"
        --scene
        "${scene}"
    )
    check_events("${commandStdout}" "${expected}")
endfunction()

foreach(name IN ITEMS FixtureGameA FixtureGameB)
    configure(Modular Game "${fixture}" "${name}")
    _pangu_build_project_fixture("${name}ForGame")
endforeach()
set(hosts "${producer}/Bin/PanguGame${suffix}")
unset(ENV{PANGU_GAME_ENTRY_FIXTURE})
check_game(FixtureGameB FailStart FAIL "game B start FixtureGameB FailStart;game B destroy;game B unload;EngineHost closed")
set(ENV{PANGU_GAME_ENTRY_FIXTURE} missing)
_pangu_run_project_command(
    FAIL
    "Game entry failed"
    ${entryEnvironment} "${hosts}"
    --project
    "${entryProjectFixtureGameB}/Project.toml"
)
set(ENV{PANGU_GAME_ENTRY_FIXTURE} duplicate)
_pangu_run_project_command(
    FAIL
    "EngineHost startup failed"
    ${entryEnvironment} "${hosts}"
    --project
    "${entryProjectFixtureGameB}/Project.toml"
)
unset(ENV{PANGU_GAME_ENTRY_FIXTURE})

set(noDevice OFF)
if(CMAKE_HOST_APPLE)
    execute_process(
        COMMAND
            ${entryEnvironment} "${hosts}" --project "${entryProjectFixtureGameA}/Project.toml" --scene Main
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        TIMEOUT 30
    )
    if(result EQUAL 1 AND error MATCHES "No renderer device available")
        check_events(
            "${output}"
            "game A start FixtureGameA Main;game A stop;game A destroy;game A unload;EngineHost closed"
        )
        set(noDevice ON)
    endif()
endif()
if(NOT noDevice)
    check_game(
        FixtureGameA
        Main
        PASS
        "game A start FixtureGameA Main;game A frame;game A present requested;game A stop;game A destroy;game A unload;EngineHost closed"
    )
    check_game(
        FixtureGameB
        "主场景"
        PASS
        "game B start FixtureGameB 主场景;game B frame;game B present requested;game B stop;game B destroy;game B unload;EngineHost closed"
    )
    check_game(
        FixtureGameB
        FailFrame
        FAIL
        "game B start FixtureGameB FailFrame;game B frame;game B stop;game B destroy;game B unload;EngineHost closed"
    )
endif()

configure(Monolithic Game "${fixture}" FixtureGameB)
_pangu_build_project_fixture(FixtureGameBGameHost)
set(monolithic "${binary}/Bin/FixtureGameB${suffix}")
if(NOT EXISTS "${monolithic}")
    message(FATAL_ERROR "Missing the FixtureGameB Monolithic host: ${monolithic}")
endif()
if(CMAKE_HOST_WIN32)
    # 同一可执行程序从同一份业务静态库再链接一次，核对首次链接没有覆盖其输入。
    file(RENAME "${monolithic}" "${monolithic}.first-link")
    _pangu_build_project_fixture(FixtureGameBForGame)
    if(NOT EXISTS "${monolithic}")
        message(FATAL_ERROR "Second link did not restore the FixtureGameB fixture executable")
    endif()
endif()
if(noDevice)
    _pangu_run_project_command(
        FAIL
        "No renderer device available"
        "${monolithic}"
        --scene
        Main
    )
    check_events(
        "${commandStdout}"
        "game B start FixtureGameB Main;game B stop;game B destroy;EngineHost closed;game B unload"
    )
else()
    _pangu_run_project_command(
        PASS
        ""
        "${monolithic}"
        --scene
        Main
    )
    check_events(
        "${commandStdout}"
        "game B start FixtureGameB Main;game B frame;game B present requested;game B stop;game B destroy;EngineHost closed;game B unload"
    )
endif()

include("${CMAKE_CURRENT_LIST_DIR}/CheckEditorActivation.cmake")
if(noDevice)
    message(STATUS "No Metal device for Present; checked graphics startup failure and shutdown")
endif()
message(STATUS "Project integration GameEntry passed: ${PANGU_TEST_ROOT}")
