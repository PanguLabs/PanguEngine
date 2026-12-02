cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(fixture "${PANGU_TEST_ROOT}/F")
foreach(name IN ITEMS X1Game X2Game)
    set(project "${fixture}/Projects/${name}")
    set(module "${project}/Source/${name}")
    file(MAKE_DIRECTORY "${module}")
    file(WRITE "${project}/Project.toml" "[project]\nname = '${name}'\n[modules]\ngame = '${name}'\n")
    string(SUBSTRING "${name}" 0 2 label)
    file(
        COPY
            "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}/Source/${name}/${name}Module.h"
            "${CMAKE_CURRENT_LIST_DIR}/GameEntryFixture.h"
        DESTINATION "${module}"
    )
    configure_file("${CMAKE_CURRENT_LIST_DIR}/GameEntryModule.cpp.in" "${module}/${name}Module.cpp" @ONLY)
endforeach()
file(
    WRITE "${fixture}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(GameEntry LANGUAGES C CXX)
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}" Engine EXCLUDE_FROM_ALL)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake")
set(ENV{HOME} "${CMAKE_CURRENT_SOURCE_DIR}")
pangu_add_projects(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
]=]
)
function(configure mode kind)
    set(binary "${PANGU_TEST_ROOT}/${kind}-${mode}")
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        -S
        "${fixture}"
        -B
        "${binary}"
        -G
        Ninja
        ${projectCompilerArgs}
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
        "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
        -DCMAKE_BUILD_TYPE=Release
        -DBUILD_TESTING=OFF
        "-DPANGU_LINK_MODE=${mode}"
        "-DPANGU_TARGET_KIND=${kind}"
    )
    set(binary "${binary}" PARENT_SCOPE)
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
        "${hosts}"
        --project
        "${fixture}/Projects/${name}/Project.toml"
        --scene
        "${scene}"
    )
    check_events("${commandStdout}" "${expected}")
endfunction()

configure(Modular Game)
_pangu_build_project_fixture(PanguGame)
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
endif()
file(GLOB_RECURSE hosts "${binary}/PanguGame${suffix}")
list(LENGTH hosts count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected one Modular Game host, found '${hosts}'")
endif()
set(ENV{HOME} "${fixture}")
unset(ENV{PANGU_GAME_ENTRY_FIXTURE})
check_game(X2Game FailStart FAIL "game X2 start X2Game FailStart;game X2 destroy;game X2 unload;EngineHost closed")
set(ENV{PANGU_GAME_ENTRY_FIXTURE} missing)
_pangu_run_project_command(
    FAIL
    "Game entry failed"
    "${hosts}"
    --project
    "${fixture}/Projects/X2Game/Project.toml"
)
set(ENV{PANGU_GAME_ENTRY_FIXTURE} duplicate)
_pangu_run_project_command(
    FAIL
    "EngineHost startup failed"
    "${hosts}"
    --project
    "${fixture}/Projects/X2Game/Project.toml"
)
unset(ENV{PANGU_GAME_ENTRY_FIXTURE})

set(noDevice OFF)
if(CMAKE_HOST_APPLE)
    execute_process(
        COMMAND
            "${hosts}" --project "${fixture}/Projects/X1Game/Project.toml" --scene Main
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        TIMEOUT 30
    )
    if(result EQUAL 1 AND error MATCHES "No renderer device available")
        check_events(
            "${output}"
            "game X1 start X1Game Main;game X1 stop;game X1 destroy;game X1 unload;EngineHost closed"
        )
        set(noDevice ON)
    endif()
endif()
if(NOT noDevice)
    check_game(
        X1Game
        Main
        PASS
        "game X1 start X1Game Main;game X1 frame;game X1 present requested;game X1 stop;game X1 destroy;game X1 unload;EngineHost closed"
    )
    check_game(
        X2Game
        "主场景"
        PASS
        "game X2 start X2Game 主场景;game X2 frame;game X2 present requested;game X2 stop;game X2 destroy;game X2 unload;EngineHost closed"
    )
    check_game(
        X2Game
        FailFrame
        FAIL
        "game X2 start X2Game FailFrame;game X2 frame;game X2 stop;game X2 destroy;game X2 unload;EngineHost closed"
    )
endif()

configure(Monolithic Game)
_pangu_build_project_fixture(X2GameGameHost)
if(CMAKE_HOST_WIN32)
    set(projectBuild "${fixture}/Projects/X2Game/Build/Windows")
else()
    set(projectBuild "${fixture}/PanguProjectBuild/X2Game")
endif()
file(GLOB_RECURSE monolithic "${projectBuild}/X2Game${suffix}")
list(LENGTH monolithic count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected the X2Game Monolithic host, found '${monolithic}'")
endif()
if(CMAKE_HOST_WIN32)
    # 同一可执行程序从同一份业务静态库再链接一次，核对首次链接没有覆盖其输入。
    file(RENAME "${monolithic}" "${monolithic}.first-link")
    _pangu_build_project_fixture(X2GameForGame)
    if(NOT EXISTS "${monolithic}")
        message(FATAL_ERROR "Second link did not restore the X2Game fixture executable")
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
        "game X2 start X2Game Main;game X2 stop;game X2 destroy;EngineHost closed;game X2 unload"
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
        "game X2 start X2Game Main;game X2 frame;game X2 present requested;game X2 stop;game X2 destroy;EngineHost closed;game X2 unload"
    )
endif()

configure(Modular Editor)
_pangu_build_project_fixture(PanguEditor)
file(GLOB_RECURSE editorHost "${binary}/PanguEditor${suffix}")
list(LENGTH editorHost count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected one Modular Editor host, found '${editorHost}'")
endif()
_pangu_run_project_command(
    PASS
    "X2Game activated"
    "${editorHost}"
    --project
    "${fixture}/Projects/X2Game/Project.toml"
)
_pangu_reject_test_text("${commandStdout}" "game X2 start")
if(noDevice)
    message(STATUS "GameEntry builds and lifecycle checks passed; no Metal device for Present")
endif()
