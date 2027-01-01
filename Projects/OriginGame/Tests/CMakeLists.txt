cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "OriginGame tests require Clang")
endif()
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_executable(PanguDoorTests DoorTests.cpp ../Source/OriginGame/Door.cpp)
target_include_directories(PanguDoorTests PRIVATE
    ../Source/OriginGame
    "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Application/Private"
    "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Renderer/Private"
)
target_link_libraries(PanguDoorTests PRIVATE PanguBuildOptions Pangu::Application Pangu::EngineHost ThirdParty::GoogleTestMain)
set_target_properties(PanguDoorTests PROPERTIES
    CXX_EXTENSIONS OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin"
)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguApplication.cmake")
_pangu_set_platform_graphics_runtime_files(PanguDoorTests)
pangu_stage_host_runtime(TARGET PanguDoorTests APPLICATION)
pangu_register_gtest(TARGET PanguDoorTests AREA ecs BOUNDARY integration TIER fast)

target_link_libraries(PanguDoorTests PRIVATE Pangu::Input OriginGame_OriginGame ThirdParty::NlohmannJson)
target_compile_definitions(PanguDoorTests PRIVATE
    "PANGU_DOOR_TEST_ASSET_ROOT=\"${PROJECT_SOURCE_DIR}/Assets\""
    "PANGU_DOOR_COMPILED_ROOT=\"\"")

if(TARGET OriginGameDeployGame)
    # 从本轮独立 Game 回执核验并提取 Stage 块，测试进程只读这一组固定输入。
    set(assetRoot "${CMAKE_CURRENT_BINARY_DIR}/DoorRecipes")
    set(sceneTests "${PANGU_ENGINE_SOURCE_DIR}/Tests/SceneGraph")
    add_custom_target(OriginDoorRecipes
        COMMAND "${CMAKE_COMMAND}" "-Dproject=${PROJECT_SOURCE_DIR}" "-Doutput=${assetRoot}"
            "-Dreceipt=${PROJECT_BINARY_DIR}/Generated/AssetStage/Deploy/LatestReceipt.json"
            -P "${sceneTests}/OriginDoorStage.cmake"
        DEPENDS OriginGameDeployGame
        VERBATIM)
    add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}/Source/Editor/SceneEditor/Core"
        "${CMAKE_CURRENT_BINARY_DIR}/SceneEditor/Core")
    set_target_properties(PanguSceneEditorCore PROPERTIES CXX_EXTENSIONS OFF)
    add_executable(PanguDoorTrajectoryTests DoorTrajectoryTests.cpp)
    set_target_properties(PanguDoorTrajectoryTests PROPERTIES
        CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    target_include_directories(PanguDoorTrajectoryTests PRIVATE ../Source/OriginGame "${sceneTests}")
    target_compile_definitions(PanguDoorTrajectoryTests PRIVATE
        "PANGU_DOOR_TEST_ASSET_ROOT=\"${PROJECT_SOURCE_DIR}/Assets\""
        "PANGU_DOOR_COMPILED_ROOT=\"${assetRoot}\""
        "PANGU_DOOR_TEST_RECIPE=\"${assetRoot}/Scenes/00000000000000000000000000001000.scene.recipe\"")
    target_link_libraries(PanguDoorTrajectoryTests PRIVATE
        PanguBuildOptions Pangu::Application Pangu::EngineHost Pangu::Input PanguSceneEditorCore
        OriginGame_OriginGame ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
    add_dependencies(PanguDoorTrajectoryTests OriginDoorRecipes)
    _pangu_set_platform_graphics_runtime_files(PanguDoorTrajectoryTests)
    pangu_stage_host_runtime(TARGET PanguDoorTrajectoryTests APPLICATION)
    pangu_register_gtest(TARGET PanguDoorTrajectoryTests AREA ecs BOUNDARY integration TIER fast)
endif()
