cmake_minimum_required(VERSION 4.0)

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)

add_executable(PanguSceneGraphTests CompositionTests.cpp DocumentTests.cpp HierarchyTests.cpp LoadTests.cpp RequestTests.cpp)
target_link_libraries(PanguSceneGraphTests PRIVATE PanguBuildOptions Pangu::ECS ThirdParty::GoogleTestMain)
set_target_properties(PanguSceneGraphTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
pangu_stage_host_runtime(TARGET PanguSceneGraphTests)
pangu_register_gtest(TARGET PanguSceneGraphTests AREA ecs BOUNDARY unit TIER fast)

pangu_register_test(
    NAME SceneGraph.OriginGameDoor
    COMMAND
        "${CMAKE_COMMAND}"
        "-DengineSource=${PROJECT_SOURCE_DIR}"
        "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.OriginGameDoor"
        "-Dplatform=${PANGU_TARGET_PLATFORM}"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
        "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
        "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/OriginGameDoor.cmake"
    AREA ecs
    BOUNDARY integration
    TIER full
    REQUIRES subprocess nested-build
    PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
    TIMEOUT 1800
)

if(TARGET PanguSceneEditorCore)
    add_executable(PanguSceneEditorCoreTests AssetIndexTests.cpp EditingTests.cpp PlayTests.cpp SceneSwitchTests.cpp)
    target_link_libraries(PanguSceneEditorCoreTests PRIVATE PanguBuildOptions PanguSceneEditorCore ThirdParty::GoogleTestMain)
    set_target_properties(PanguSceneEditorCoreTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguSceneEditorCoreTests)
    pangu_register_gtest(TARGET PanguSceneEditorCoreTests AREA ecs BOUNDARY unit TIER fast)

    add_executable(PanguSceneCookWorkspaceTest CookWorkspaceComparison.cpp)
    target_link_libraries(PanguSceneCookWorkspaceTest PRIVATE PanguBuildOptions PanguSceneEditorCore ThirdParty::GoogleTestMain)
    set_target_properties(PanguSceneCookWorkspaceTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguSceneCookWorkspaceTest)
    get_property(sceneCookTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
    pangu_register_test(
        NAME SceneCook.WorkspaceParity
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPANGU_TOOL_EXE=${sceneCookTool}"
            "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/SceneCook.WorkspaceParity"
            "-DPANGU_ENGINE_ROOT=${PROJECT_SOURCE_DIR}"
            "-DPANGU_WORKSPACE_COMPARE=$<TARGET_FILE:PanguSceneCookWorkspaceTest>"
            -P "${PROJECT_SOURCE_DIR}/Tests/BuildTools/PanguBuildTool/SceneCookTests.cmake"
        AREA ecs
        BOUNDARY integration
        TIER precommit
        BUILD_TARGETS PanguSceneCookWorkspaceTest
        REQUIRES subprocess
    )

    add_executable(PanguProjectSceneTest ProjectSceneTests.cpp)
    target_link_libraries(PanguProjectSceneTest PRIVATE PanguBuildOptions PanguSceneEditorCore ThirdParty::GoogleTestMain)
    set_target_properties(PanguProjectSceneTest PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguProjectSceneTest)
    set(projectSceneRequirements subprocess nested-build)
    if(NOT APPLE)
        list(APPEND projectSceneRequirements gpu window)
    endif()
    pangu_register_test(
        NAME SceneGraph.ProjectScene
        COMMAND
            "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.ProjectScene"
            "-DprojectCompare=$<TARGET_FILE:PanguProjectSceneTest>"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/ProjectScene.cmake"
        AREA ecs
        BOUNDARY system
        TIER full
        BUILD_TARGETS PanguProjectSceneTest
        REQUIRES ${projectSceneRequirements}
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 1800
    )
    set_property(TEST SceneGraph.ProjectScene PROPERTY RUN_SERIAL TRUE)
endif()

if(TARGET PanguSceneEditorFrontend)
    add_executable(PanguSceneEditorFrontendTests EditorHostTests.cpp PlayInputTests.cpp EditorRoutingTests.cpp EditorTextTests.cpp)
    target_include_directories(
        PanguSceneEditorFrontendTests
        PRIVATE
            "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private"
            "${PROJECT_SOURCE_DIR}/Tests/Renderer"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/Desktop"
            "${PROJECT_SOURCE_DIR}/Source/Runtime/Window/Private/Win32"
    )
    target_link_libraries(
        PanguSceneEditorFrontendTests
        PRIVATE PanguBuildOptions PanguSceneEditorFrontend Pangu::Application Pangu::Window ThirdParty::ImGui ThirdParty::GoogleTestMain
    )
    set_target_properties(PanguSceneEditorFrontendTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    _pangu_set_platform_graphics_runtime_files(PanguSceneEditorFrontendTests)
    pangu_stage_host_runtime(TARGET PanguSceneEditorFrontendTests)
    pangu_register_gtest(TARGET PanguSceneEditorFrontendTests AREA ecs BOUNDARY integration TIER precommit)

    pangu_register_test(
        NAME SceneGraph.InteractiveEditor
        COMMAND
            "${CMAKE_COMMAND}"
            "-DengineSource=${PROJECT_SOURCE_DIR}"
            "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/IE"
            "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
            "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/InteractiveEditor.cmake"
        AREA ecs
        BOUNDARY system
        TIER full
        REQUIRES gpu window subprocess nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 2400
    )
    set_property(TEST SceneGraph.InteractiveEditor PROPERTY RUN_SERIAL TRUE)
    pangu_register_test(
        NAME SceneGraph.InteractiveEditorProcessOwnership
        COMMAND
            powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/ObserveProcessOwnership.ps1"
            -Evidence "${PANGU_TEST_ARTIFACT_ROOT}/SceneGraph.InteractiveEditorProcessOwnership"
        AREA ecs
        BOUNDARY integration
        TIER full
        REQUIRES subprocess
        TIMEOUT 60
    )
endif()
