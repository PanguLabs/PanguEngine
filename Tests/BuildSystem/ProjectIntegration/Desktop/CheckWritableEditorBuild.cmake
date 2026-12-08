cmake_minimum_required(VERSION 4.0)
set(testKind Editor)
set(testPreset windows)
set(sharedProjectFixtureIntegration ON)
include("${projectIntegrationTests}/SharedProjectFixture.cmake")
set(origin "${builtIn}")
file(COPY "${PANGU_SOURCE_ROOT}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${external}")
set(nativeBuild "${origin}/Build/Windows/Editor/Modular/Release")
_pangu_run_project_command(PASS "" ${build} -Project "${origin}" -Target FixtureGameAForEditor)
# 清单切换与后面的公开头失效共用这个可写 Engine 和同一个 Editor。
_pangu_build_project_fixture(PanguEngineTargets)
block()
    set(PANGU_TEST_ROOT "${PANGU_TEST_ROOT}/Switch")
    set(sharedBinary "${binary}")
    set(sharedSource "${engine}")
    set(sharedKind Editor)
    set(sharedProjectA "${builtIn}")
    set(sharedProjectB "${external}")
    set(sharedCompilerArgs "${projectCompilerArgs}")
    set(sharedToolArgs
        "-DPANGU_META_TOOL_SOURCE_DIR=${PANGU_SOURCE_ROOT}/BuildTools/PanguMetaTool"
        "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
    )
    file(STRINGS "${external}/Engine.commit" sharedRevision LIMIT_COUNT 1)
    file(MAKE_DIRECTORY "${PANGU_TEST_ROOT}")
    file(READ "${external}/Project.toml" externalManifest)
    set(module "${external}/Source/FixtureGameB/FixtureGameBModule.cpp")
    file(READ "${module}" pluginSource)
    string(REPLACE "\nstatic_assert(FIXTURE_HEADERS == 1);\n" "\n" plainSource "${pluginSource}")
    file(WRITE "${module}" "${plainSource}")
    string(REGEX REPLACE "\\[plugins\\][^\n]*\n(.|\n)*$" "" withoutPlugins "${externalManifest}")
    file(WRITE "${external}/Project.toml" "${withoutPlugins}")
    file(RENAME "${external}/cmake/PanguProject/Project.cmake" "${external}/cmake/PanguProject/Project.cmake.disabled")
    include("${CMAKE_CURRENT_LIST_DIR}/CheckSharedEditorBuild.cmake")
    file(RENAME "${external}/cmake/PanguProject/Project.cmake.disabled" "${external}/cmake/PanguProject/Project.cmake")
    file(WRITE "${external}/Project.toml" "${externalManifest}")
    file(WRITE "${module}" "${pluginSource}")
endblock()
set(host "${binary}/Bin/PanguEditor.exe")
set(runtime "${binary}/Bin/PanguFoundation.dll")
set(nativeModule
    "${engine}/Projects/FixtureGameA/Build/Windows/Editor/Modular/Release/Bin/PanguEditor-FixtureGameA.dll"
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
    FixtureGameBForEditor
)
_pangu_require_shared_project_tree()
_pangu_require_test_text("${commandOutput}" "FixtureGameBModule.cpp.obj")
if(commandOutput MATCHES "Building CXX object [^\n]*Pangu(Foundation|Application|EngineHost|ProjectHost)\\.dir")
    message(FATAL_ERROR "Selecting a different project recompiled shared engine objects")
endif()
_pangu_run_project_command(
    PASS
    "FixtureEditor activated"
    "${host}"
    --project
    "${engine}/Projects/FixtureGameA/Project.toml"
)
_pangu_run_project_command(
    PASS
    "FixtureGameB activated"
    "${host}"
    --project
    "${external}/Project.toml"
)
_pangu_require_test_text("${commandOutput}" "Physics activated")
file(READ "${external}/Build/Windows/Editor/Modular/Release/Project.run.json" runManifest)
_pangu_require_test_text("${runManifest}" "FixtureEnginePhysics")

_pangu_run_project_command(PASS "no work to do" "${CMAKE_COMMAND}" --build "${projectBinary}" --target FixtureGameBForEditor)
if(commandOutput MATCHES "Building CXX object|Linking (CXX|C) ")
    message(FATAL_ERROR "Repeated external Editor build did extra work: ${commandOutput}")
endif()
set(source "${external}/Source/FixtureGameB/FixtureGameBModule.cpp")
file(READ "${source}" contents)
string(
    REPLACE "DisplayName = \"FixtureGameB\""
    "DisplayName = \"FixtureGameBUpdated\""
    contents
    "${contents}"
)
file(WRITE "${source}" "${contents}")
_pangu_run_project_command(
    PASS
    "FixtureGameBModule.cpp.obj"
    ${build}
    -Project
    "${external}"
)
_pangu_run_project_command(
    PASS
    "FixtureGameBUpdated activated"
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
    "FixtureGameBUpdated activated"
    "${host}"
    --project
    "${external}/Project.toml"
)
