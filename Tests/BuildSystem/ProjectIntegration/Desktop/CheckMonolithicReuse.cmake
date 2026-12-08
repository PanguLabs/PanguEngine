cmake_minimum_required(VERSION 4.0)
set(testKind Game)
set(testLinkMode Monolithic)
set(testPreset windows-game-monolithic)
set(PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE OFF)
set(sharedProjectFixtureIntegration ON)
include("${projectIntegrationTests}/SharedProjectFixture.cmake")
set(origin "${builtIn}")
# 本阶段只验证单体链接和包身份，呈现清屏无需项目 Shader。
file(REMOVE "${origin}/Shaders/FSL/Graph.frag.fsl" "${external}/Shaders/FSL/Graph.frag.fsl")
set(physics "${engine}/Plugins/Physics")
file(COPY "${PANGU_SOURCE_ROOT}/Tests/Meta/Fixtures/MetaActor.h" DESTINATION "${physics}/Public")
file(WRITE "${physics}/Private/Label.h" [=[
#pragma once

namespace pg::fixture
{
[[nodiscard]] const char* PhysicsLabel() noexcept;
} // namespace pg::fixture
]=])
file(WRITE "${physics}/Private/Label.cpp" [=[
#include "Label.h"

namespace pg::fixture
{
const char* PhysicsLabel() noexcept { return "Physics helper"; }
} // namespace pg::fixture
]=])
file(READ "${physics}/Private/Physics.cpp" implementation)
string(REPLACE [[kPhysicsDeclaration, "Physics"]] [[kPhysicsDeclaration, PhysicsLabel()]] implementation "${implementation}")
file(WRITE "${physics}/Private/Physics.cpp" "#include \"Label.h\"\n${implementation}")
file(APPEND "${physics}/CMakeLists.txt" [=[
add_library(FixturePhysicsLabel STATIC Private/Label.cpp)
target_link_libraries(FixtureEnginePhysics PRIVATE FixturePhysicsLabel)
pangu_meta_headers(TARGET FixtureEnginePhysics ROOT "${CMAKE_CURRENT_SOURCE_DIR}/Public"
    VISIBILITY public EMIT check HEADERS MetaActor.h)
]=])
file(APPEND "${external}/cmake/PanguProject/Project.cmake" [=[
pangu_meta_consume(TARGET FixtureGameB_FixtureGameB MODULE FixtureEnginePhysics HEADERS Public/MetaActor.h EMIT typed_access)
target_link_libraries(FixtureGameB_FixtureGameB PRIVATE FixtureEnginePhysicsHeaders)
]=])
file(APPEND "${external}/Source/FixtureGameB/FixtureGameBModule.cpp"
    "\n#include <MetaActor.gen.h>\nstatic_assert(pg::meta::TypeTraits<pg::test::meta_fixture::Actor>::HasTypedAccess);\n")
file(APPEND "${external}/Project.toml"
    "\ngame = [{ id = 'fixture.physics', modules = ['FixtureEnginePhysics'] }, { id = 'fixture.headers', modules = [] }]\n")
file(COPY "${PANGU_SOURCE_ROOT}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${external}")
file(APPEND "${external}/CMakeLists.txt" [=[
add_custom_target(TopLevelProbe COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/TopLevelProbe.stamp")
]=])
set(embedded "${PANGU_TEST_ROOT}/EmbeddedProject")
set(legacyRoot "${embedded}/Build/Windows/Game/Monolithic/Release")
file(MAKE_DIRECTORY "${embedded}/Source/OldGame" "${legacyRoot}")
file(WRITE "${embedded}/Project.toml" "[project]\nname='OldGame'\n[modules]\ngame='OldGame'\n")
file(WRITE "${legacyRoot}/.pangu-embedded-owner" "${embedded}\n")
file(WRITE "${legacyRoot}/CMakeCache.txt" "# Old embedded Project cache\n")
file(WRITE "${legacyRoot}/user.txt" "keep this project file\n")
file(APPEND "${engine}/.gitignore" "Source/ThirdParty\nBuildTools\nTests\nShaders\n")
execute_process(COMMAND git -C "${engine}" add -- .gitignore Plugins Projects COMMAND_ERROR_IS_FATAL ANY)
_pangu_pin_fixture_revision()
file(COPY "${external}/Engine.commit" DESTINATION "${embedded}")
file(WRITE "${external}/.gitignore" "Build/\n")
execute_process(COMMAND git init -q "${external}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND git -C "${external}" add . COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND git -C "${external}" -c user.name=Pangu -c user.email=test@localhost -c commit.gpgsign=false
    commit -qm "test: 固定外部游戏" COMMAND_ERROR_IS_FATAL ANY)
foreach(root IN ITEMS "${engine}" "${external}")
    execute_process(COMMAND git -C "${root}" status --porcelain OUTPUT_VARIABLE dirty COMMAND_ERROR_IS_FATAL ANY)
    if(dirty)
        message(FATAL_ERROR "Dirty fixture checkout: ${root}: ${dirty}")
    endif()
endforeach()

function(build_game project name)
    _pangu_run_project_command(PASS "" ${build} -Project "${project}" -Kind Game -LinkMode Monolithic -Target "${name}DeployGame")
    set(buildOutput "${commandOutput}" PARENT_SCOPE)
endfunction()
function(run_game root name other)
    string(SUBSTRING "${name}" 11 1 label)
    find_program(ninja NAMES ninja REQUIRED)
    execute_process(COMMAND "${ninja}" -C "${root}" -t commands -s "Bin/${name}.exe"
        OUTPUT_FILE "${PANGU_TEST_ROOT}/${name}.link" COMMAND_ERROR_IS_FATAL ANY)
    _pangu_run_project_command(PASS "game ${label} present requested" "${root}/Deploy/${name}.exe" --scene Present)
    _pangu_require_test_text("${commandOutput}" "${name} activated")
    _pangu_require_test_text("${commandOutput}" "game ${label} start ${name} Present")
    _pangu_reject_test_text("${commandOutput}" "${other} activated")
    if(name STREQUAL FixtureGameB)
        _pangu_require_test_text("${commandOutput}" "Physics activated")
    else()
        _pangu_reject_test_text("${commandOutput}" "Physics activated")
    endif()
endfunction()
set(layout Build/Windows/Game/Monolithic/Release)
set(a "${origin}/${layout}")
set(b "${external}/${layout}")
# 预热一个共用归档，让恢复旧嵌入入口时第一轮就能报告实际重复归档。
_pangu_build_project_fixture(PanguFoundation)
file(COPY_FILE "${binary}/.ninja_log" "${PANGU_TEST_ROOT}/EngineWarm.ninja.log")
build_game("${origin}" FixtureGameA)
if(buildOutput MATCHES "Linking CXX static library [^\r\n]*PanguFoundation[.]lib")
    message(FATAL_ERROR "Repeated Engine archive action: ${CMAKE_MATCH_0}")
endif()
file(COPY_FILE "${binary}/.ninja_log" "${PANGU_TEST_ROOT}/EngineAfterFixtureGameA.ninja.log")
run_game("${a}" FixtureGameA FixtureGameB)
build_game("${external}" FixtureGameB)
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -S "${external}" -B "${b}")
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" --build "${b}" --target TopLevelProbe)
if(NOT EXISTS "${b}/TopLevelProbe.stamp")
    message(FATAL_ERROR "The project's top-level target did not run in the script's build tree")
endif()
file(COPY_FILE "${binary}/.ninja_log" "${PANGU_TEST_ROOT}/EngineAfterFixtureGameB.ninja.log")
file(COPY_FILE "${binary}/compile_commands.json" "${PANGU_TEST_ROOT}/EngineAfterFixtureGameB-compile.json")
run_game("${b}" FixtureGameB FixtureGameA)
file(RENAME "${external}" "${PANGU_TEST_ROOT}/MovedGame")
build_game("${origin}" FixtureGameA)
run_game("${a}" FixtureGameA FixtureGameB)
file(SHA256 "${legacyRoot}/CMakeCache.txt" previousCache)
file(SHA256 "${legacyRoot}/user.txt" previousUserFile)
_pangu_run_project_command(FAIL "Pangu configuration root migration" ${build} -Project "${embedded}" -Kind Game -LinkMode Monolithic)
file(SHA256 "${legacyRoot}/CMakeCache.txt" currentCache)
file(SHA256 "${legacyRoot}/user.txt" currentUserFile)
if(NOT previousCache STREQUAL currentCache OR NOT previousUserFile STREQUAL currentUserFile)
    message(FATAL_ERROR "Legacy graph rejection modified project files")
endif()
find_program(python NAMES python REQUIRED)
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -E env --unset=PYTHONOPTIMIZE
    "PYTHONPATH=${projectIntegrationTests}" "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/MonolithicReuse.py"
    "${PANGU_TEST_ROOT}" "${engine}" "${binary}" "${a}" "${PANGU_TEST_ROOT}/MovedGame/${layout}")
message(STATUS "${commandOutput}")
