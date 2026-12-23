cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguWindowTests requires Clang.")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_executable(PanguWindowTests WindowModuleTests.cpp)
get_property(windowTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
if(WIN32)
    set(windowNativeHeaders "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Private/Win32")
    target_sources(PanguWindowTests PRIVATE WindowMetricsTests.cpp)
    target_include_directories(PanguWindowTests PRIVATE "${windowNativeHeaders}")
    add_executable(PanguWindowNativeTests NativeWindowTests.cpp TextInputTests.cpp NativeControlTests.cpp)
    target_compile_definitions(PanguWindowNativeTests PRIVATE PG_WINDOW_NATIVE_TEXT_TEST)
    pangu_attach_desktop_adapter(PanguWindowNativeTests)
    target_include_directories(PanguWindowNativeTests PRIVATE "${windowNativeHeaders}")
    target_link_libraries(PanguWindowNativeTests PRIVATE PanguBuildOptions Pangu::Window ThirdParty::GoogleTestMain user32)
    pangu_stage_host_runtime(TARGET PanguWindowNativeTests)
    pangu_register_gtest(TARGET PanguWindowNativeTests AREA window BOUNDARY system TIER full REQUIRES window)
    include("${PROJECT_SOURCE_DIR}/cmake/PanguProjectRun.cmake")
    set(fixture "${CMAKE_CURRENT_BINARY_DIR}/Launch")
    file(MAKE_DIRECTORY "${fixture}/Source/Game" "${fixture}/Assets/输入")
    file(CONFIGURE OUTPUT "${fixture}/Assets/输入/主 映射.INPUT.JSON" CONTENT "{}" @ONLY)
    file(CONFIGURE OUTPUT "${fixture}/Project.toml" CONTENT [=[
[project]
name='LaunchFixture'
[modules]
game='Game'
[window]
title='项目 "标题" $<CONFIG>'
width=1280
height=600
mode='Borderless'
resizable=false
[assets]
inputMappings=[
    {id='00000000000000000000000000000002',path='second.input.json'},
    {id='00000000000000000000000000000001',path='输入/主 映射.input.json'}
]
[input]
initialMappings=[{id='00000000000000000000000000000001',priority=-7},{id='00000000000000000000000000000002',priority=3}]
]=] @ONLY)
    file(SHA256 "${fixture}/Project.toml" manifestHash)
    execute_process(COMMAND "${windowTool}" projects --engine-root "${fixture}" --project "${fixture}/Project.toml"
        OUTPUT_VARIABLE projects COMMAND_ERROR_IS_FATAL ANY ENCODING UTF-8)
    string(JSON description GET "${projects}" 0)
    pangu_project_desktop_settings(desktopSettingsJson "${description}")
    file(CONFIGURE OUTPUT "${fixture}/desktop.json" CONTENT "@desktopSettingsJson@" @ONLY)
    set(projectGameModule game)
    set(PANGU_PROJECT_NAME LaunchFixture)
    set(shaderInitializers "{}")
    file(CONFIGURE OUTPUT "${fixture}/gameModule.h" CONTENT [=[
#pragma once
#include <ModuleIdentity.h>
#include <cstddef>
namespace pg::project::game { inline constexpr module::ModuleId kModuleId{.Bytes = {std::byte{1}}}; }
]=] @ONLY)
    pangu_configure_linked_game("${fixture}/LinkedGame.cpp")
    file(CONFIGURE OUTPUT "${fixture}/identity" CONTENT "PanguModuleIdV0101000000000000000000000000000000" @ONLY)
    file(CONFIGURE OUTPUT "${fixture}/recipe.json" CONTENT [=[{"modules":[{"object":"@fixture@/identity"}]}]=] @ONLY)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DdesktopRecipe=${fixture}/desktop.json" "-Drecipe=${fixture}/recipe.json"
        "-Doutput=${fixture}/Project.run.json" -P "${PROJECT_SOURCE_DIR}/cmake/WriteProjectRun.cmake" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${fixture}/Project.toml" after)
    if(NOT after STREQUAL manifestHash)
        message(FATAL_ERROR "Desktop settings generation changed Project.toml")
    endif()
    add_executable(PanguDesktopHostTests LaunchTests.cpp KeyboardPointerTests.cpp TextInputTests.cpp GamepadTests.cpp RequestQueueTests.cpp WindowControllerTests.cpp DesktopInputTests.cpp "${fixture}/LinkedGame.cpp")
    target_sources(PanguDesktopHostTests PRIVATE SurfaceTests.cpp GameHostTests.cpp HostWiringTests.cpp DesktopOrderTests.cpp)
    add_dependencies(PanguDesktopHostTests PanguInputParityAssets)
    target_compile_definitions(PanguDesktopHostTests PRIVATE PG_INPUT_PARITY_ROOT="${CMAKE_CURRENT_BINARY_DIR}/../Input/Parity")
    target_link_libraries(PanguDesktopHostTests PRIVATE Pangu::EngineHost)
    pangu_attach_desktop_adapter(PanguDesktopHostTests GAME)
    target_include_directories(PanguDesktopHostTests PRIVATE "${fixture}" "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost")
    target_compile_definitions(PanguDesktopHostTests PRIVATE PG_WINDOW_RUN_JSON="${fixture}/Project.run.json")
    _pangu_attach_desktop_settings(PanguDesktopHostTests)
    target_link_libraries(PanguDesktopHostTests PRIVATE PanguBuildOptions Pangu::Application Pangu::Foundation ThirdParty::NlohmannJson ThirdParty::GoogleTestMain)
    pangu_stage_host_runtime(TARGET PanguDesktopHostTests)
    pangu_register_gtest(TARGET PanguDesktopHostTests AREA application BOUNDARY integration TIER precommit)
elseif(LINUX)
    set(windowNativeHeaders "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Private/Wayland")
    add_executable(PanguDesktopHostTests WaylandKeyboardTests.cpp WaylandPointerTests.cpp DesktopOrderTests.cpp
        RequestQueueTests.cpp WindowControllerTests.cpp WaylandTextTests.cpp WaylandClipboardTests.cpp LinuxGamepadTests.cpp
        WaylandHostTests.cpp DesktopInputTests.cpp SurfaceTests.cpp)
    pangu_attach_desktop_adapter(PanguDesktopHostTests GAME)
    _pangu_attach_desktop_settings(PanguDesktopHostTests)
    target_sources(PanguDesktopHostTests PRIVATE
        "${PROJECT_SOURCE_DIR}/Source/Editor/SceneEditor/Frontend/EditorPlay.cpp")
    target_include_directories(PanguDesktopHostTests PRIVATE
        "${PROJECT_SOURCE_DIR}/Source/Editor/SceneEditor/Frontend" "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost")
    target_link_libraries(PanguDesktopHostTests PRIVATE PanguBuildOptions Pangu::EngineHost PanguSceneEditorCore
        ThirdParty::GoogleTestMain ThirdParty::NlohmannJson ThirdParty::WaylandWindow)
    pangu_stage_host_runtime(TARGET PanguDesktopHostTests)
    pangu_register_gtest(TARGET PanguDesktopHostTests AREA application BOUNDARY integration TIER precommit)
    target_sources(PanguWindowTests PRIVATE WaylandWindowTests.cpp WaylandMetricsTests.cpp)
    target_include_directories(PanguWindowTests PRIVATE "${windowNativeHeaders}")
    target_link_libraries(PanguWindowTests PRIVATE ThirdParty::WaylandWindow)
    add_executable(PanguWindowNativeTests WaylandWindowTests.cpp)
    target_compile_definitions(PanguWindowNativeTests PRIVATE PG_WINDOW_WAYLAND_NATIVE_TEST)
    target_include_directories(PanguWindowNativeTests PRIVATE "${windowNativeHeaders}")
    target_link_libraries(PanguWindowNativeTests
        PRIVATE PanguBuildOptions Pangu::Window ThirdParty::GoogleTestMain ThirdParty::WaylandWindow)
    pangu_stage_host_runtime(TARGET PanguWindowNativeTests)
    pangu_register_gtest(TARGET PanguWindowNativeTests AREA window BOUNDARY system TIER full REQUIRES window)
    pangu_register_test(NAME Window.WaylandObserver
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/WaylandObserverTests.py"
        AREA window BOUNDARY unit TIER fast REQUIRES subprocess)
endif()
pangu_register_test(NAME Window.Settings
    COMMAND "${CMAKE_COMMAND}" "-DPANGU_TOOL_EXE=${windowTool}" "-DPANGU_ENGINE_ROOT=${PROJECT_SOURCE_DIR}"
        "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/Window.Settings"
        -P "${PROJECT_SOURCE_DIR}/Tests/BuildTools/PanguBuildTool/WindowSettingsTests.cmake"
    AREA window BOUNDARY integration TIER precommit REQUIRES subprocess)
target_link_libraries(PanguWindowTests PRIVATE PanguBuildOptions Pangu::Window ThirdParty::GoogleTestMain)
pangu_stage_host_runtime(TARGET PanguWindowTests)
pangu_register_gtest(TARGET PanguWindowTests AREA window BOUNDARY unit TIER fast)
if(WIN32 OR LINUX)
    pangu_register_test(NAME Window.GameAcceptance
        COMMAND "${CMAKE_COMMAND}" "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Window.GameAcceptance" "-Dpython=${Python3_EXECUTABLE}" "-Dlinux=${LINUX}"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}" -P "${CMAKE_CURRENT_SOURCE_DIR}/WindowAcceptance.cmake"
        AREA window BOUNDARY system TIER full
        REQUIRES window gpu subprocess nested-build PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 2400)
    set_property(TEST Window.GameAcceptance PROPERTY RUN_SERIAL TRUE)
endif()
if(WIN32)
    add_library(PanguWindowLoadFixture SHARED WindowLoadFixture.cpp)
    target_link_libraries(PanguWindowLoadFixture PRIVATE PanguBuildOptions)
    set_target_properties(PanguWindowLoadFixture PROPERTIES OUTPUT_NAME PanguWindow
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LoadFixture"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LoadFixture")
    add_executable(PanguHeadlessObserver HeadlessObserver.cpp)
    target_link_libraries(PanguHeadlessObserver PRIVATE PanguBuildOptions)
    add_dependencies(PanguHeadlessObserver PanguWindowLoadFixture)
    pangu_test_build_dependencies(TIER full TARGETS PanguHeadlessObserver)
    pangu_register_test(NAME Window.IndependentProject
        COMMAND "${CMAKE_COMMAND}" "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Window.IndependentProject"
            "-Dobserver=$<TARGET_FILE:PanguHeadlessObserver>"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}" -P "${CMAKE_CURRENT_SOURCE_DIR}/IndependentProject.cmake"
        AREA window BOUNDARY system TIER full BUILD_TARGETS PanguHeadlessObserver
        REQUIRES subprocess nested-build window gpu PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 2400)
    set_property(TEST Window.IndependentProject PROPERTY RUN_SERIAL TRUE)
elseif(LINUX)
    find_program(windowReadelf readelf REQUIRED)
    add_library(HeadlessProbeLibrary SHARED HeadlessLoadFixture.cpp)
    target_compile_definitions(HeadlessProbeLibrary PRIVATE PG_HEADLESS_LOAD_LIBRARY)
    set_target_properties(HeadlessProbeLibrary PROPERTIES OUTPUT_NAME PanguWindow
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/LoadFixture"
        CXX_VISIBILITY_PRESET default)
    add_executable(HeadlessHeaderFixture HeadlessLoadFixture.cpp)
    target_compile_definitions(HeadlessHeaderFixture PRIVATE PG_HEADLESS_WINDOW_HEADER)
    target_include_directories(HeadlessHeaderFixture PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Public")
    add_executable(HeadlessLinkFixture HeadlessLoadFixture.cpp)
    target_compile_definitions(HeadlessLinkFixture PRIVATE PG_HEADLESS_LINK_LIBRARY)
    target_link_libraries(HeadlessLinkFixture PRIVATE HeadlessProbeLibrary)
    add_executable(HeadlessLoadFixture HeadlessLoadFixture.cpp)
    target_compile_definitions(HeadlessLoadFixture PRIVATE "PG_HEADLESS_PROBE_LIBRARY=\"$<TARGET_FILE:HeadlessProbeLibrary>\"")
    target_link_libraries(HeadlessLoadFixture PRIVATE ${CMAKE_DL_LIBS})
    foreach(target IN ITEMS HeadlessProbeLibrary HeadlessHeaderFixture HeadlessLinkFixture HeadlessLoadFixture)
        target_link_libraries("${target}" PRIVATE PanguBuildOptions)
    endforeach()
    pangu_register_test(NAME Window.IndependentProject
        COMMAND "${CMAKE_COMMAND}" "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Window.IndependentProject"
            "-DcontrolGraph=${CMAKE_BINARY_DIR}" "-Dpython=${Python3_EXECUTABLE}" "-Dreadelf=${windowReadelf}"
            "-DheadlessLinkFixture=$<TARGET_FILE:HeadlessLinkFixture>"
            "-DheadlessLoadFixture=$<TARGET_FILE:HeadlessLoadFixture>"
            "-DcookTool=${windowTool}"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}" -P "${CMAKE_CURRENT_SOURCE_DIR}/IndependentProject.cmake"
        AREA window BOUNDARY system TIER full BUILD_TARGETS HeadlessHeaderFixture HeadlessLinkFixture HeadlessLoadFixture
        REQUIRES subprocess nested-build window gpu PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 2400)
    set_property(TEST Window.IndependentProject PROPERTY RUN_SERIAL TRUE)
endif()
