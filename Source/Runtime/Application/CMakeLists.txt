cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguApplication requires Clang; found '${CMAKE_CXX_COMPILER_ID}'.")
endif()

pangu_module_library_type(moduleType)
add_library(
    PanguApplication
    ${moduleType}
    Private/ApplicationModule.cpp
    Public/HostAssets.h
    Private/HostAssets.cpp
    Private/HostAssetAccess.h
    Private/RenderDefaults.h
    Private/RenderDefaults.cpp
    Private/RenderAssetBinding.h
    Private/RenderAssetBinding.cpp
    Private/RenderAssetUpdates.h
    Private/RenderAssetUpdates.cpp
    Public/RenderAssets.h
    Private/RenderAssetLoaders.cpp
    Private/AssetLoaderBridge.h
    Private/AssetLoaderBridge.cpp
    Private/Desktop/DesktopSurface.cpp
    Private/Desktop/GameInput.cpp
    Private/Desktop/RequestQueue.cpp
    Private/DocumentSceneFrame.cpp
    Private/GameEntry.cpp
    Private/GraphicsApplication.cpp
    Private/MobileInputSession.cpp
    Private/SceneResourceBinding.cpp
    Private/WorldInput.cpp
    Private/WorldRenderScene.cpp
)
add_library(Pangu::Application ALIAS PanguApplication)
pangu_configure_module(PanguApplication EXPORT_MACRO PG_APPLICATION_API)
target_include_directories(PanguApplication PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
target_include_directories(PanguApplication PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../Renderer/Private")
target_include_directories(PanguApplication PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../Asset/Private")
target_link_libraries(PanguApplication PUBLIC Pangu::Asset)
target_link_libraries(PanguApplication PUBLIC Pangu::Renderer Pangu::ECS Pangu::Input PRIVATE Pangu::EngineHost)

pangu_export_module_query(
    TARGET PanguApplication
    ID pg::app::kApplicationModuleId
    ID_HEADER ApplicationModule.h
    QUERY pg::app::QueryApplicationModule
    HEADER ApplicationModule.h
)
