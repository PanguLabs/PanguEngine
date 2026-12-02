cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(fixture "${PANGU_TEST_ROOT}/F")
foreach(name IN ITEMS OriginGame X1Game X2Game)
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/${name}" DESTINATION "${fixture}/Projects" PATTERN Build EXCLUDE)
endforeach()
file(
    WRITE "${fixture}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(EditorActivation LANGUAGES C CXX)
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}" Engine EXCLUDE_FROM_ALL)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake")
set(ENV{HOME} "${CMAKE_CURRENT_SOURCE_DIR}")
pangu_add_projects(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
]=]
)
set(binary "${PANGU_TEST_ROOT}/B")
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
    -DCMAKE_BUILD_TYPE=Release
    -DBUILD_TESTING=OFF
    -DPANGU_LINK_MODE=Modular
    -DPANGU_TARGET_KIND=Editor
)
_pangu_build_project_fixture(PanguEditor)
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
endif()
file(GLOB_RECURSE hosts "${binary}/PanguEditor${suffix}")
list(LENGTH hosts count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected one shared PanguEditor executable, found '${hosts}'")
endif()
set(ENV{HOME} "${fixture}")
_pangu_run_project_command(PASS "" "${hosts}")
foreach(name IN ITEMS OriginGame X1Game X2Game)
    _pangu_run_project_command(
        PASS
        "${name}"
        "${hosts}"
        --project
        "${fixture}/Projects/${name}/Project.toml"
    )
    if(name STREQUAL OriginGame)
        _pangu_require_test_text("${commandOutput}" "OriginEditor registered for OriginGame")
        _pangu_require_test_text("${commandOutput}" "OriginEditor activated")
        _pangu_require_test_text("${commandOutput}" "OriginGame activated")
    elseif(name STREQUAL X1Game)
        _pangu_require_test_text("${commandOutput}" "X1Inspector activated")
    else()
        _pangu_reject_test_text("${commandOutput}" "X1Inspector")
    endif()
endforeach()
file(GLOB_RECURSE manifests "${fixture}/Project.run.json")
foreach(manifest IN LISTS manifests)
    file(READ "${manifest}" json)
    string(JSON project GET "${json}" project)
    if(project STREQUAL X2Game)
        set(selectedRoot "${fixture}/Projects/X2Game")
        set(otherRoot "${fixture}/Other/X2Game")
        file(MAKE_DIRECTORY "${otherRoot}")
        string(
            JSON misplaced
            SET "${json}"
            sourceRoot
            "\"${otherRoot}\""
        )
        string(
            JSON misplaced
            SET "${misplaced}"
            modules
            "[]"
        )
        file(WRITE "${manifest}" "${misplaced}")
        _pangu_run_project_command(
            FAIL
            "Project source owner mismatch"
            "${hosts}"
            --project
            "${selectedRoot}/Project.toml"
        )
        _pangu_require_test_text("${commandOutput}" "selected=${selectedRoot}")
        _pangu_require_test_text("${commandOutput}" "deployed=${otherRoot}")
        string(
            JSON modulePath
            GET "${json}"
            modules
            0
            path
        )
        cmake_path(GET manifest PARENT_PATH directory)
        cmake_path(ABSOLUTE_PATH modulePath BASE_DIRECTORY "${directory}" NORMALIZE)
        # 合法的 16 字节身份与真实 Query 不匹配，应在 Module 接纳阶段失败。
        set(wrongId "\"00000000000000000000000000000001\"")
        string(
            JSON wrong
            SET "${json}"
            modules
            0
            id
            "${wrongId}"
        )
        string(
            JSON wrong
            SET "${wrong}"
            gameModuleId
            "${wrongId}"
        )
        file(WRITE "${manifest}" "${wrong}")
        _pangu_run_project_command(
            FAIL
            "EngineHost startup failed"
            "${hosts}"
            --project
            "${fixture}/Projects/X2Game/Project.toml"
        )
        file(WRITE "${manifest}" "${json}")
        file(RENAME "${modulePath}" "${modulePath}.missing")
        _pangu_run_project_command(
            FAIL
            "${modulePath}"
            "${hosts}"
            --project
            "${fixture}/Projects/X2Game/Project.toml"
        )
        return()
    endif()
endforeach()
message(FATAL_ERROR "Missing X2Game deployment manifest")
