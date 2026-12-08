cmake_minimum_required(VERSION 4.0)
include("${projectFixtures}/ProjectTestHelpers.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
_pangu_prepare_behavior_fixture()
include("${projectFixtures}/EcsArtifactChecks.cmake")

function(_pangu_check_flecs_resolution path artifactKind hostPath flecsPath)
    # 各镜像独立解析已确认的直接依赖，避免把其他镜像的搜索路径或同名库当作证据。
    file(
        GET_RUNTIME_DEPENDENCIES
        ${artifactKind}
        "${path}"
        BUNDLE_EXECUTABLE "${hostPath}"
        RESOLVED_DEPENDENCIES_VAR resolved
        UNRESOLVED_DEPENDENCIES_VAR unresolved
        PRE_INCLUDE_REGEXES
            "(^|/)libPanguThirdPartyFlecs[.](so|dylib)$"
        PRE_EXCLUDE_REGEXES
            ".*"
    )
    list(LENGTH resolved count)
    if(unresolved OR NOT count EQUAL 1)
        message(
            FATAL_ERROR
            "Expected one resolved flecs dependency of ${path}: resolved=${resolved}; unresolved=${unresolved}"
        )
    endif()
    file(REAL_PATH "${resolved}" actual)
    file(REAL_PATH "${flecsPath}" expected)
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Unexpected flecs dependency of ${path}: ${actual}; expected ${expected}")
    endif()
    message(STATUS "ECS resolved flecs dependency: ${path} -> ${actual}")
endfunction()

_pangu_configure_behavior_fixture(
    "EcsWorld-${PANGU_LINK_MODE}"
    "fixture.physics;mygame.gameplay"
    PASS
    ""
    -DPANGU_FIXTURE_BUILD_ECS_HOST=ON
    "-DPANGU_LINK_MODE=${PANGU_LINK_MODE}"
)
_pangu_build_project_fixture(MyGameEcsHost)

include("${binary}/EcsArtifacts.cmake")
foreach(
    artifact
    IN
    ITEMS
        host
        gameplay
        consumer
        ecs
        flecs
)
    if(NOT IS_ABSOLUTE "${${artifact}}" OR NOT EXISTS "${${artifact}}")
        message(FATAL_ERROR "Missing ECS Project artifact ${artifact}: ${${artifact}}")
    endif()
    message(STATUS "ECS artifact ${artifact}=${${artifact}}")
endforeach()

_pangu_inspect_native_dependencies("${host}")
foreach(dependency IN LISTS dependencies)
    if(dependency MATCHES "^(lib)?MyGameEcs(Gameplay|Consumer)[.]")
        message(FATAL_ERROR "ECS Host imports a business library: ${dependency}")
    endif()
endforeach()
if(PANGU_LINK_MODE STREQUAL "Modular")
    cmake_path(GET flecs FILENAME flecsName)
    cmake_path(GET ecs FILENAME ecsName)
    foreach(artifact IN ITEMS host gameplay consumer ecs)
        if(artifact STREQUAL "host")
            set(artifactKind EXECUTABLES)
        else()
            set(artifactKind LIBRARIES)
            _pangu_inspect_native_dependencies("${${artifact}}")
        endif()
        if(NOT flecsName IN_LIST dependencies OR (NOT artifact STREQUAL "ecs" AND NOT ecsName IN_LIST dependencies))
            message(FATAL_ERROR "Missing direct ECS/flecs dependencies of ${${artifact}}: ${dependencies}")
        endif()
        if(NOT CMAKE_HOST_WIN32)
            _pangu_check_flecs_resolution("${${artifact}}" "${artifactKind}" "${host}" "${flecs}")
        endif()
    endforeach()
    if(CMAKE_HOST_WIN32)
        cmake_path(GET host PARENT_PATH runtime)
        file(SHA256 "${flecs}" builtHash)
        file(SHA256 "${runtime}/${flecsName}" stagedHash)
        if(NOT stagedHash STREQUAL builtHash)
            message(FATAL_ERROR "Windows Host did not stage the flecs target used by both business DLLs")
        endif()
    endif()
else()
    foreach(dependency IN LISTS dependencies)
        if(dependency MATCHES "^(lib)?Pangu(ThirdPartyFlecs|ECS)[.]")
            message(FATAL_ERROR "Monolithic ECS Host has a dynamic ECS/flecs dependency: ${dependency}")
        endif()
    endforeach()
    if(CMAKE_HOST_WIN32)
        # llvm-nm 检查各库的符号归属；链接映射确认符号确实进入最终 PE。
        set(nm "$ENV{LLVM_ROOT}/bin/llvm-nm.exe")
        _pangu_run_project_command(
            PASS
            "QueryEcsGameplay"
            "${nm}"
            --defined-only
            --demangle
            "${gameplay}"
        )
        _pangu_run_project_command(
            PASS
            "QueryEcsConsumer"
            "${nm}"
            --defined-only
            --demangle
            "${consumer}"
        )
        _pangu_run_project_command(
            PASS
            "QueryEcsModule"
            "${nm}"
            --defined-only
            --demangle
            "${ecs}"
        )
        _pangu_run_project_command(
            PASS
            "ecs_progress"
            "${nm}"
            --defined-only
            "${flecs}"
        )
        file(READ "${binary}/MyGameEcsHost.map" symbols)
    else()
        _pangu_run_project_command(
            PASS
            ""
            "$ENV{LLVM_ROOT}/bin/llvm-nm"
            --defined-only
            --demangle
            "${host}"
        )
        set(symbols "${commandStdout}")
    endif()
    foreach(
        symbol
        IN
        ITEMS
            QueryEcsGameplay
            QueryEcsConsumer
            QueryEcsModule
            ecs_init
            ecs_progress
    )
        _pangu_require_test_text("${symbols}" "${symbol}")
    endforeach()
endif()

_pangu_run_project_command(PASS "ECS Position binding and owner dtor preserved" "${host}")
_pangu_require_test_text("${commandOutput}" "ECS Progress position=8 observer=1")
_pangu_require_test_text("${commandOutput}" "ECS World A destroyed; World B usable")
_pangu_require_test_text("${commandOutput}" "ECS Failed World rolled back; World B usable")
_pangu_require_test_text("${commandOutput}" "ECS Second Host usable after World close and rollback")
_pangu_require_test_text("${commandOutput}" "ECS First Host drained; second Host usable")
_pangu_require_test_text("${commandOutput}" "ECS World callbacks cleaned after install resources")
if(PANGU_LINK_MODE STREQUAL "Modular")
    _pangu_require_test_text("${commandOutput}" "ECS World cleanup preceded Gameplay NativeUnload")
endif()
message(STATUS "ECS Project results:\n${commandStdout}")
