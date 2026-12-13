cmake_minimum_required(VERSION 4.0)

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)

add_executable(PanguSceneGraphTests CompositionTests.cpp DocumentTests.cpp HierarchyTests.cpp LoadTests.cpp RequestTests.cpp)
target_link_libraries(PanguSceneGraphTests PRIVATE PanguBuildOptions Pangu::ECS ThirdParty::GoogleTestMain)
set_target_properties(PanguSceneGraphTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
pangu_stage_host_runtime(TARGET PanguSceneGraphTests)
pangu_register_gtest(TARGET PanguSceneGraphTests AREA ecs BOUNDARY unit TIER fast)

if(TARGET PanguSceneEditing)
    add_executable(PanguSceneEditingTests EditingTests.cpp PlayTests.cpp)
    target_link_libraries(PanguSceneEditingTests PRIVATE PanguBuildOptions PanguSceneEditing ThirdParty::GoogleTestMain)
    set_target_properties(PanguSceneEditingTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    pangu_stage_host_runtime(TARGET PanguSceneEditingTests)
    pangu_register_gtest(TARGET PanguSceneEditingTests AREA ecs BOUNDARY unit TIER fast)

    add_executable(PanguSceneCookWorkspaceTest CookWorkspaceComparison.cpp)
    target_link_libraries(PanguSceneCookWorkspaceTest PRIVATE PanguBuildOptions PanguSceneEditing ThirdParty::GoogleTestMain)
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
    target_link_libraries(PanguProjectSceneTest PRIVATE PanguBuildOptions PanguSceneEditing ThirdParty::GoogleTestMain)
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
