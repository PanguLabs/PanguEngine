cmake_minimum_required(VERSION 4.0)
set(testKind Editor)
set(testPreset windows)
set(sharedProjectFixtureIntegration ON)
include("${projectFixtures}/SharedProjectFixture.cmake")
set(origin "${builtIn}")
file(COPY "${PANGU_SOURCE_ROOT}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${external}")
set(nativeBuild "${origin}/Build/Windows/Editor/Modular/Release")
set(physics "${engine}/Plugins/Physics")
file(COPY "${PANGU_SOURCE_ROOT}/Tests/Meta/Fixtures/MetaActor.h" DESTINATION "${physics}/Public")
file(WRITE "${physics}/Extra.cpp" "extern \"C\" int DialogueVersion() { return 4; }\n")
file(WRITE "${physics}/Late.cpp" "extern \"C\" int LateDialogue() { return 5; }\n")
file(WRITE "${physics}/Off.cpp" "int OffDialogue() { return 0; }\n")
file(APPEND "${physics}/CMakeLists.txt" [=[
add_library(FixtureDialogue STATIC Extra.cpp)
add_library(FixtureLateDialogue STATIC Late.cpp)
add_library(FixtureOffDialogue STATIC Off.cpp)
add_custom_command(TARGET FixtureDialogue POST_BUILD COMMAND "${CMAKE_COMMAND}" -E touch
    "${CMAKE_BINARY_DIR}/Generated/Dialogue.ready" VERBATIM)
pangu_meta_headers(TARGET FixtureEnginePhysics ROOT "${CMAKE_CURRENT_SOURCE_DIR}/Public"
    VISIBILITY public EMIT check HEADERS MetaActor.h)
]=])
file(APPEND "${origin}/Project.toml" "\n[plugins]\neditor=[{id='fixture.physics',modules=['FixtureEnginePhysics']}]\n")
file(MAKE_DIRECTORY "${origin}/cmake/PanguProject")
foreach(project IN ITEMS external origin)
    if(project STREQUAL "external")
        set(name FixtureGameB)
        set(emit typed_access)
        set(capability HasTypedAccess)
    else()
        set(name FixtureGameA)
        set(emit description)
        set(capability HasDescription)
    endif()
    file(APPEND "${${project}}/cmake/PanguProject/Project.cmake"
        "\npangu_meta_consume(TARGET ${name}_${name} MODULE FixtureEnginePhysics HEADERS Public/MetaActor.h EMIT ${emit})\n"
        "target_link_libraries(${name}_${name} PRIVATE FixtureEnginePhysicsHeaders)\n")
    file(APPEND "${${project}}/Source/${name}/${name}Module.cpp"
        "\n#include <MetaActor.gen.h>\nstatic_assert(pg::meta::TypeTraits<pg::test::meta_fixture::Actor>::${capability});\n")
endforeach()
file(APPEND "${external}/Source/FixtureGameB/FixtureGameBModule.cpp" [=[
#ifdef USE_DIALOGUE_VERSION
extern "C" int DialogueVersion();
const int kDialogueVersion = DialogueVersion();
#endif
#ifdef USE_LATE_DIALOGUE
extern "C" int LateDialogue();
const int kLateDialogue = LateDialogue();
#endif
]=])
execute_process(COMMAND git -C "${engine}" add -- Plugins Projects COMMAND_ERROR_IS_FATAL ANY)
_pangu_pin_fixture_revision()
_pangu_build_external_direct()
file(GLOB_RECURSE extra "${binary}/*FixtureDialogue.lib")
if(extra)
    message(FATAL_ERROR "Unused plugin helper was built: ${extra}")
endif()
# 清单与插件选择不变，唯一新增的依赖来自已 include 的扩展。
file(APPEND "${external}/cmake/PanguProject/Project.cmake" [=[
target_compile_definitions(FixtureGameB_FixtureGameB PRIVATE USE_DIALOGUE_VERSION)
target_link_libraries(FixtureGameB_FixtureGameB PRIVATE FixtureDialogue)
file(GLOB dialogueMarker CONFIGURE_DEPENDS "${PANGU_ENGINE_BUILD_ROOT}/Generated/Dialogue.ready")
if(dialogueMarker)
    target_compile_definitions(FixtureGameB_FixtureGameB PRIVATE USE_LATE_DIALOGUE)
    target_link_libraries(FixtureGameB_FixtureGameB PRIVATE FixtureLateDialogue)
endif()
add_custom_target(OFF DEPENDS "$<TARGET_LINKER_FILE:FixtureOffDialogue>")
]=])
set(buildExternal "${CMAKE_COMMAND}" --build "${projectBinary}" --target FixtureGameBForEditor)
_pangu_run_project_command(PASS "Extra.cpp.obj" ${buildExternal})
_pangu_require_test_text("${commandOutput}" "Late.cpp.obj")
_pangu_run_project_command(PASS "FixtureGameB activated" "${binary}/Bin/PanguEditor.exe" --project "${external}/Project.toml")
_pangu_run_project_command(PASS "no work to do" ${buildExternal})
if(commandOutput MATCHES "Building CXX object|Linking (CXX|C) ")
    message(FATAL_ERROR "Repeated build did extra work: ${commandOutput}")
endif()
if(EXISTS "${binary}/Lib/FixtureOffDialogue.lib")
    message(FATAL_ERROR "The default project target built an unrelated helper")
endif()
_pangu_run_project_command(PASS "Off.cpp.obj" "${CMAKE_COMMAND}" --build "${projectBinary}" --target OFF)
set(extension "${external}/cmake/PanguProject/Project.cmake")
file(READ "${extension}" validExtension)
file(READ "${external}/Dialogue.txt" validDialogue)
file(WRITE "${external}/Dialogue.txt" "unpublished dialogue\n")
file(APPEND "${extension}" "\nmessage(FATAL_ERROR \"Invalid dialogue extension\")\n")
_pangu_run_project_command(FAIL "Invalid dialogue extension" ${buildExternal})
file(READ "${projectBinary}/Dialogue.bin" compiledDialogue)
if(NOT compiledDialogue STREQUAL validDialogue)
    message(FATAL_ERROR "Failed consumer regeneration executed a stale project graph")
endif()
file(WRITE "${extension}" "${validExtension}")
file(WRITE "${external}/Dialogue.txt" "${validDialogue}")
_pangu_run_project_command(PASS "" ${buildExternal})
# HEAD 单独改变时项目 Ninja 图没有时间戳提示。先校验版本，再允许刷新生产者。
file(READ "${external}/Engine.commit" pinned)
string(STRIP "${pinned}" pinned)
file(WRITE "${engine}/cmake/RunProjectBuild.cmake"
    "message(FATAL_ERROR \"Ran the other checkout before checking Engine.commit\")\n")
execute_process(COMMAND git -C "${engine}" add -- cmake/RunProjectBuild.cmake COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND git -C "${engine}" -c user.name=Pangu -c user.email=test@localhost
    -c commit.gpgsign=false commit -qm "test: 模拟不同提交" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND git -C "${engine}" rev-parse HEAD OUTPUT_VARIABLE changed OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
file(SHA256 "${binary}/.ninja_log" beforeLock)
_pangu_run_project_command(FAIL "Git lock mismatch" ${buildExternal})
_pangu_require_test_text("${commandOutput}" "${pinned}")
_pangu_require_test_text("${commandOutput}" "${changed}")
load_cache("${projectBinary}" READ_WITH_PREFIX project_ CMAKE_MAKE_PROGRAM PANGU_REAL_NINJA)
set(runNinja "${CMAKE_COMMAND}" -E chdir "${projectBinary}" "${project_CMAKE_MAKE_PROGRAM}")
_pangu_run_project_command(PASS "" ${runNinja} --vers)
_pangu_run_project_command(PASS "" ${runNinja} -vnj4 CompileDialogue)
foreach(arguments IN ITEMS "--verb" "--qui" "-C;missing;-C;.")
    _pangu_run_project_command(FAIL "Git lock mismatch" ${runNinja} ${arguments} CompileDialogue)
endforeach()
if(EXISTS "${projectBinary}/BUILD.NINJA")
    _pangu_run_project_command(FAIL "Git lock mismatch" ${runNinja} -f BUILD.NINJA CompileDialogue)
endif()
set(outside "${CMAKE_COMMAND}" -E chdir "${PANGU_TEST_ROOT}" "${project_CMAKE_MAKE_PROGRAM}")
foreach(arguments IN ITEMS "--C;${projectBinary}" "--C=${projectBinary}" "-C=${projectBinary}"
        "--C=;${projectBinary}" "--vC=${projectBinary}")
    _pangu_run_project_command(FAIL "Git lock mismatch" ${outside} ${arguments} CompileDialogue)
    _pangu_require_test_text("${commandOutput}" "${pinned}")
    _pangu_require_test_text("${commandOutput}" "${changed}")
endforeach()
foreach(arguments IN ITEMS "--tlist" "--n;CompileDialogue" "--version=value")
    _pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -E chdir "${projectBinary}" "${project_PANGU_REAL_NINJA}" ${arguments})
    set(expectedOutput "${commandOutput}")
    _pangu_run_project_command(PASS "" ${runNinja} ${arguments})
    if(NOT commandOutput STREQUAL expectedOutput)
        message(FATAL_ERROR "Project launcher and Ninja query output differ: ${arguments}")
    endif()
endforeach()
_pangu_run_project_command(FAIL "Git lock mismatch" "${CMAKE_COMMAND}" -E env POSIXLY_CORRECT=1
    ${runNinja} CompileDialogue --n)
file(SHA256 "${binary}/.ninja_log" afterLock)
if(NOT beforeLock STREQUAL afterLock)
    message(FATAL_ERROR "Revision mismatch changed the engine build log")
endif()
execute_process(COMMAND git -C "${engine}" switch --detach "${pinned}" COMMAND_ERROR_IS_FATAL ANY)
_pangu_run_project_command(
    PASS
    ""
    ${build}
    -Project
    "${engine}/Projects/FixtureGameA"
    -Target
    FixtureGameAForEditor
)
if(commandOutput MATCHES "Building CXX object [^\n]*Pangu(Foundation|Application|EngineHost|ProjectHost)\\.dir")
    message(FATAL_ERROR "Meta upgrade rebuilt unrelated Runtime objects")
endif()
set(host "${binary}/Bin/PanguEditor.exe")
set(hostSource "${engine}/Source/Runtime/ProjectHost/ProjectLaunch.cpp")
file(READ "${hostSource}" implementation)
string(REPLACE [=["Project " << name]=] [=["Updated project " << name]=] implementation "${implementation}")
file(WRITE "${hostSource}" "${implementation}")
_pangu_run_project_command(PASS "ProjectLaunch.cpp.obj" "${CMAKE_COMMAND}" --build "${nativeBuild}" --target FixtureGameAForEditor)
_pangu_run_project_command(PASS "Updated project FixtureGameA" "${host}" --project "${origin}/Project.toml")
execute_process(COMMAND git -C "${engine}" add -- Source/Runtime/ProjectHost/ProjectLaunch.cpp COMMAND_ERROR_IS_FATAL ANY)
file(APPEND "${engine}/${header}" "\n// 触发公开头的跨图失效。\n")
_pangu_pin_fixture_revision()
_pangu_run_project_command(
    PASS
    "FoundationModule.cpp.obj"
    ${build}
    -Project
    "${external}"
)
_pangu_require_test_text("${commandOutput}" "FixtureGameBModule.cpp.obj")
_pangu_run_project_command(
    PASS
    "FixtureGameB activated"
    "${host}"
    --project
    "${external}/Project.toml"
)
_pangu_run_project_command(
    FAIL
    "Shared Editor build environment differs"
    "${CMAKE_COMMAND}"
    -S
    "${external}"
    -B
    "${projectBinary}"
    -DPANGU_ENABLE_ASSERTS=OFF
)
file(WRITE "${external}/Engine.commit" "0000000000000000000000000000000000000000\n")
_pangu_run_project_command(
    FAIL
    "Git lock mismatch"
    ${build}
    -Project
    "${external}"
)
set(previousLib "$ENV{LIB}")
set(ENV{LIB} "${previousLib};${PANGU_TEST_ROOT}")
_pangu_run_project_command(
    FAIL
    "Shared Editor build environment differs"
    ${build}
    -Project
    "${engine}/Projects/FixtureGameA"
)
set(ENV{LIB} "${previousLib}")
