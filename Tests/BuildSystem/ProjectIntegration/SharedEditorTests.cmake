cmake_minimum_required(VERSION 4.0)
set(testKind Editor)
set(testPreset windows)
include("${CMAKE_CURRENT_LIST_DIR}/SharedProjectFixture.cmake")
_pangu_run_project_command(
    PASS
    ""
    ${build}
    -Project
    "${engine}/Projects/OriginGame"
    -Target
    OriginGameForEditor
)
set(host "${binary}/Bin/PanguEditor.exe")
set(runtime "${binary}/Bin/PanguFoundation.dll")
set(nativeModule
    "${engine}/Projects/OriginGame/Build/Windows/Editor/Modular/Release/Native/Bin/PanguEditor-OriginGame.dll"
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
file(READ "${external}/Build/Windows/Editor/Modular/Release/Native/Project.run.json" runManifest)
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
    "${engine}/cmake/SharedEditorProject"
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
    "Incompatible shared Editor producer environment"
    ${build}
    -Project
    "${engine}/Projects/OriginGame"
)
set(ENV{LIB} "${previousLib}")
