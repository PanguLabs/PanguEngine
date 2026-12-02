cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")

# 公开头的失效用例需要可修改的 Runtime 和自己的 Git 锁，第三方依赖与宿主工具源码只读。
set(engine "${PANGU_TEST_ROOT}/E")
set(external "${PANGU_TEST_ROOT}/X1Game")
file(
    MAKE_DIRECTORY
        "${engine}/Source"
        "${engine}/Projects"
        "${engine}/Scripts"
)
file(
    COPY
        "${PANGU_SOURCE_ROOT}/CMakeLists.txt"
        "${PANGU_SOURCE_ROOT}/CMakePresets.json"
        "${PANGU_SOURCE_ROOT}/cmake"
    DESTINATION "${engine}"
)
file(COPY "${PANGU_SOURCE_ROOT}/Scripts/build.ps1" DESTINATION "${engine}/Scripts")
file(COPY "${PANGU_SOURCE_ROOT}/Source/Runtime" DESTINATION "${engine}/Source")
foreach(directory IN ITEMS Source/ThirdParty BuildTools Tests Shaders)
    set(ENV{PANGU_FIXTURE_LINK} "${engine}/${directory}")
    set(ENV{PANGU_FIXTURE_TARGET} "${PANGU_SOURCE_ROOT}/${directory}")
    execute_process(
        COMMAND
            powershell.exe -NoProfile -Command
            [=[New-Item -ItemType Junction -Path $env:PANGU_FIXTURE_LINK -Target $env:PANGU_FIXTURE_TARGET -ErrorAction Stop | Out-Null]=]
        COMMAND_ERROR_IS_FATAL ANY
    )
endforeach()
file(COPY "${PANGU_SOURCE_ROOT}/Projects/OriginGame" DESTINATION "${engine}/Projects" PATTERN Build EXCLUDE)
file(COPY "${PANGU_SOURCE_ROOT}/Projects/X1Game" DESTINATION "${PANGU_TEST_ROOT}" PATTERN Build EXCLUDE)
file(COPY "${CMAKE_CURRENT_LIST_DIR}/FixtureEnginePlugins/Physics" DESTINATION "${engine}/Plugins")
file(
    APPEND "${engine}/Plugins/Physics/CMakeLists.txt"
    "\ntarget_link_libraries(FixtureEnginePhysicsHeaders INTERFACE ThirdParty::NlohmannJson)\n"
)
# 同一插件中未请求的模块不应进入共享编辑器的构建依赖。
file(WRITE "${engine}/Plugins/Physics/Unselected.cpp" "#error Unselected plugin module was built\n")
file(APPEND "${engine}/Plugins/Physics/CMakeLists.txt" [=[
add_library(FixtureUnselected SHARED Unselected.cpp)
pangu_configure_module(FixtureUnselected)
pangu_export_module_query(TARGET FixtureUnselected ID pg::unused::kId ID_HEADER Unselected.h
    QUERY pg::unused::QueryModule HEADER Unselected.h)
]=])
file(
    MAKE_DIRECTORY
        "${engine}/Plugins/Headers"
        "${external}/cmake/PanguProject"
)
file(WRITE "${engine}/Plugins/Headers/Plugin.toml" "[plugin]\nid = 'fixture.headers'\n")
file(
    WRITE "${engine}/Plugins/Headers/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguPlatform.cmake")
add_library(FixtureHeaders INTERFACE)
target_compile_definitions(FixtureHeaders INTERFACE FIXTURE_HEADERS=1)
]=]
)
file(
    WRITE "${external}/cmake/PanguProject/Project.cmake"
    "target_link_libraries(X1Game_X1Game PRIVATE FixtureHeaders)\n"
)
file(APPEND "${external}/Source/X1Game/X1GameModule.cpp" "\nstatic_assert(FIXTURE_HEADERS == 1);\n")
file(READ "${external}/Project.toml" manifest)
string(
    REPLACE "editor = ["
    "editor = [{ id = 'fixture.physics', modules = ['FixtureEnginePhysics'] }, { id = 'fixture.headers', modules = [] }, "
    manifest
    "${manifest}"
)
file(WRITE "${external}/Project.toml" "${manifest}")
set(header Source/Runtime/Foundation/Public/ModuleDescriptor.h)
execute_process(
    COMMAND
        git init -q "${engine}"
    COMMAND_ERROR_IS_FATAL ANY
)
file(WRITE "${engine}/.gitignore" "Build/\n")
execute_process(
    COMMAND
        git -C "${engine}" add -- .gitignore CMakeLists.txt CMakePresets.json cmake Scripts Source/Runtime Projects
        Plugins
    COMMAND_ERROR_IS_FATAL ANY
)
function(_pangu_pin_fixture_revision)
    execute_process(
        COMMAND
            git -C "${engine}" add -- CMakeLists.txt "${header}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND
            git -C "${engine}" -c user.name=Pangu -c user.email=test@localhost -c commit.gpgsign=false commit -qm
            "test: 更新夹具版本"
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND
            git -C "${engine}" rev-parse HEAD
        OUTPUT_VARIABLE revision
        OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY
    )
    file(WRITE "${external}/Engine.commit" "${revision}\n")
endfunction()
_pangu_pin_fixture_revision()

set(binary "${engine}/Build/Windows/${testKind}/Modular/Release/Native")
set(projectVariant "${external}/Build/Windows/${testKind}/Modular/Release")
set(projectBinary "${projectVariant}/Native")
set(legacyProjectBinary "${projectVariant}/Intermediate")
file(
    MAKE_DIRECTORY
        "${projectBinary}"
        "${legacyProjectBinary}"
)
file(WRITE "${projectBinary}/.pangu-owner" "${legacyProjectBinary}")
file(WRITE "${legacyProjectBinary}/legacy-state" "旧构建状态\n")

function(_pangu_require_shared_project_tree)
    foreach(file IN ITEMS CMakeCache.txt build.ninja compile_commands.json Project.run.json)
        if(NOT EXISTS "${projectBinary}/${file}")
            message(FATAL_ERROR "Missing ${testKind} file in the external Native build tree: ${file}")
        endif()
    endforeach()
    file(READ "${projectBinary}/.pangu-owner" owner)
    if(NOT owner STREQUAL projectBinary)
        message(FATAL_ERROR "External Native build tree still belongs to '${owner}'")
    endif()
    file(READ "${legacyProjectBinary}/legacy-state" legacyState)
    if(NOT legacyState STREQUAL "旧构建状态\n" OR EXISTS "${legacyProjectBinary}/CMakeCache.txt")
        message(FATAL_ERROR "External project build modified or reused the legacy build tree")
    endif()
endfunction()

set(build
    powershell.exe
    -NoProfile
    -ExecutionPolicy
    Bypass
    -File
    "${engine}/Scripts/build.ps1"
    build
    -Jobs
    "${PANGU_TEST_BUILD_JOBS}"
)
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --preset
    "${testPreset}"
    -S
    "${engine}"
    -B
    "${binary}"
    -DPANGU_BUILD_ENGINE_TESTS=OFF
    "-DPANGU_META_TOOL_SOURCE_DIR=${PANGU_SOURCE_ROOT}/BuildTools/PanguMetaTool"
    "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
)
