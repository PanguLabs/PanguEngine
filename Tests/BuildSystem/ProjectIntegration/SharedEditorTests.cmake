cmake_minimum_required(VERSION 4.0)
set(testKind Editor)
set(testPreset windows)
include("${CMAKE_CURRENT_LIST_DIR}/SharedProjectFixture.cmake")
set(origin "${engine}/Projects/OriginGame")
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
        set(name X1Game)
        set(emit typed_access)
        set(capability HasTypedAccess)
    else()
        set(name OriginGame)
        set(emit description)
        set(capability HasDescription)
    endif()
    file(APPEND "${${project}}/cmake/PanguProject/Project.cmake"
        "\npangu_meta_consume(TARGET ${name}_${name} MODULE FixtureEnginePhysics HEADERS Public/MetaActor.h EMIT ${emit})\n"
        "target_link_libraries(${name}_${name} PRIVATE FixtureEnginePhysicsHeaders)\n")
    file(APPEND "${${project}}/Source/${name}/${name}Module.cpp"
        "\n#include <MetaActor.gen.h>\nstatic_assert(pg::meta::TypeTraits<pg::test::meta_fixture::Actor>::${capability});\n")
endforeach()
file(APPEND "${external}/Source/X1Game/X1GameModule.cpp" [=[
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
target_compile_definitions(X1Game_X1Game PRIVATE USE_DIALOGUE_VERSION)
target_link_libraries(X1Game_X1Game PRIVATE FixtureDialogue)
file(GLOB dialogueMarker CONFIGURE_DEPENDS "${PANGU_ENGINE_BUILD_ROOT}/Generated/Dialogue.ready")
if(dialogueMarker)
    target_compile_definitions(X1Game_X1Game PRIVATE USE_LATE_DIALOGUE)
    target_link_libraries(X1Game_X1Game PRIVATE FixtureLateDialogue)
endif()
add_custom_target(OFF DEPENDS "$<TARGET_LINKER_FILE:FixtureOffDialogue>")
]=])
set(buildExternal "${CMAKE_COMMAND}" --build "${projectBinary}" --target X1GameForEditor)
_pangu_run_project_command(PASS "Extra.cpp.obj" ${buildExternal})
_pangu_require_test_text("${commandOutput}" "Late.cpp.obj")
_pangu_run_project_command(PASS "X1Game activated" "${binary}/Bin/PanguEditor.exe" --project "${external}/Project.toml")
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
    "${engine}/Projects/OriginGame"
    -Target
    OriginGameForEditor
)
if(commandOutput MATCHES "Building CXX object [^\n]*Pangu(Foundation|Application|EngineHost|ProjectHost)\\.dir")
    message(FATAL_ERROR "Meta upgrade rebuilt unrelated Runtime objects")
endif()
set(host "${binary}/Bin/PanguEditor.exe")
set(runtime "${binary}/Bin/PanguFoundation.dll")
set(nativeModule
    "${engine}/Projects/OriginGame/Build/Windows/Editor/Modular/Release/Bin/PanguEditor-OriginGame.dll"
)
file(
    TIMESTAMP "${nativeModule}"
    nativeStamp
    "%s%f"
)
file(
    TIMESTAMP "${runtime}"
    engineStamp
    "%s%f"
)
file(
    TIMESTAMP "${host}"
    hostStamp
    "%s%f"
)
_pangu_run_project_command(
    PASS
    ""
    ${build}
    -Project
    "${external}/Project.toml"
    -Target
    X1GameForEditor
)
_pangu_require_shared_project_tree()
_pangu_require_test_text("${commandOutput}" "X1GameModule.cpp.obj")
if(commandOutput MATCHES "Building CXX object [^\n]*Pangu(Foundation|Application|EngineHost|ProjectHost)\\.dir")
    message(FATAL_ERROR "Selecting a different project recompiled shared engine objects")
endif()
_pangu_run_project_command(
    PASS
    "OriginEditor activated"
    "${host}"
    --project
    "${engine}/Projects/OriginGame/Project.toml"
)
_pangu_run_project_command(
    PASS
    "X1Game activated"
    "${host}"
    --project
    "${external}/Project.toml"
)
_pangu_require_test_text("${commandOutput}" "X1Inspector activated")
file(READ "${external}/Build/Windows/Editor/Modular/Release/Project.run.json" runManifest)
_pangu_require_test_text("${runManifest}" "FixtureEnginePhysics")

set(source "${external}/Source/X1Game/X1GameModule.cpp")
file(READ "${source}" contents)
string(
    REPLACE "DisplayName = \"X1Game\""
    "DisplayName = \"X1Updated\""
    contents
    "${contents}"
)
file(WRITE "${source}" "${contents}")
_pangu_run_project_command(
    PASS
    "X1GameModule.cpp.obj"
    ${build}
    -Project
    "${external}"
)
_pangu_run_project_command(
    PASS
    "X1Updated activated"
    "${host}"
    --project
    "${external}/Project.toml"
)
file(
    TIMESTAMP "${runtime}"
    afterEngine
    "%s%f"
)
file(
    TIMESTAMP "${host}"
    afterHost
    "%s%f"
)
file(
    TIMESTAMP "${nativeModule}"
    afterNative
    "%s%f"
)
if(NOT afterEngine STREQUAL engineStamp OR NOT afterHost STREQUAL hostStamp OR NOT afterNative STREQUAL nativeStamp)
    message(FATAL_ERROR "Project-only change rebuilt the editor, runtime or native project")
endif()
set(hostSource "${engine}/Source/Runtime/ProjectHost/ProjectLaunch.cpp")
file(READ "${hostSource}" implementation)
string(REPLACE [=["Project " << name]=] [=["Updated project " << name]=] implementation "${implementation}")
file(WRITE "${hostSource}" "${implementation}")
_pangu_run_project_command(PASS "ProjectLaunch.cpp.obj" "${CMAKE_COMMAND}" --build "${nativeBuild}" --target OriginGameForEditor)
_pangu_run_project_command(PASS "Updated project OriginGame" "${host}" --project "${origin}/Project.toml")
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
_pangu_require_test_text("${commandOutput}" "X1GameModule.cpp.obj")
_pangu_run_project_command(
    PASS
    "X1Updated activated"
    "${host}"
    --project
    "${external}/Project.toml"
)
_pangu_run_project_command(
    FAIL
    "Shared Editor build environment differs"
    "${CMAKE_COMMAND}"
    -S
    "${engine}/cmake/ProjectConsumer"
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
    "${engine}/Projects/OriginGame"
)
set(ENV{LIB} "${previousLib}")
