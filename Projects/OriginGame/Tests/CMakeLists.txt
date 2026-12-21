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

target_include_directories(PanguDoorTests PRIVATE "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/ProjectHost")
target_link_libraries(PanguDoorTests PRIVATE Pangu::Input OriginGame_OriginGame ThirdParty::NlohmannJson)
_pangu_attach_desktop_settings(PanguDoorTests)
get_target_property(projectTargetBuildDir "OriginGameFor${PANGU_TARGET_KIND}" BINARY_DIR)
target_compile_definitions(PanguDoorTests PRIVATE
    "PANGU_DOOR_TEST_ASSET_ROOT=\"${PROJECT_SOURCE_DIR}/Assets\""
    "PANGU_DOOR_COMPILED_ROOT=\"\""
    "PANGU_DOOR_PROJECT_SETTINGS=\"${projectTargetBuildDir}/Project.desktop.inputs.json\"")

if(TARGET OriginGameForGame_RenderAssets)
    add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}/Source/Editor/SceneEditor/Core"
        "${CMAKE_CURRENT_BINARY_DIR}/SceneEditor/Core")
    set_target_properties(PanguSceneEditorCore PROPERTIES CXX_EXTENSIONS OFF)
    add_executable(PanguDoorTrajectoryTests DoorTrajectoryTests.cpp)
    set_target_properties(PanguDoorTrajectoryTests PROPERTIES
        CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
    target_include_directories(PanguDoorTrajectoryTests PRIVATE ../Source/OriginGame
        "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/ProjectHost")
    get_target_property(assetRoot OriginGameForGame PANGU_COMPILED_ASSET_ROOT)
    # 复用 pangu_project_run_manifest 从项目清单生成的设置。
    target_compile_definitions(PanguDoorTrajectoryTests PRIVATE
        "PANGU_DOOR_TEST_ASSET_ROOT=\"${PROJECT_SOURCE_DIR}/Assets\""
        "PANGU_DOOR_COMPILED_ROOT=\"${assetRoot}\""
        "PANGU_DOOR_PROJECT_SETTINGS=\"${projectTargetBuildDir}/Project.desktop.inputs.json\""
        "PANGU_DOOR_TEST_RECIPE=\"${assetRoot}/Scenes/origin.scene.recipe\"")
    target_link_libraries(PanguDoorTrajectoryTests PRIVATE
        PanguBuildOptions Pangu::Application Pangu::EngineHost Pangu::Input PanguSceneEditorCore
        OriginGame_OriginGame ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
    _pangu_attach_desktop_settings(PanguDoorTrajectoryTests)
    add_dependencies(PanguDoorTrajectoryTests OriginGameForGame_RenderAssets)
    _pangu_set_platform_graphics_runtime_files(PanguDoorTrajectoryTests)
    pangu_stage_host_runtime(TARGET PanguDoorTrajectoryTests APPLICATION)
    pangu_register_gtest(TARGET PanguDoorTrajectoryTests AREA ecs BOUNDARY integration TIER fast)
endif()
