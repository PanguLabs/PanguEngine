cmake_minimum_required(VERSION 4.0)

if(NOT (WIN32 OR LINUX) OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguSceneEditorFrontend requires a Windows or Linux Clang toolchain.")
endif()

add_library(
    PanguSceneEditorFrontend STATIC
    EditorRuntime.cpp SceneEditorModule.cpp EditorPanels.cpp EditorInput.cpp EditorOverlay.cpp EditorPlay.cpp
    EditorScenePreview.cpp PlayInput.cpp EditorRouter.cpp EditorPlatform.cpp
)
if(WIN32)
    target_sources(PanguSceneEditorFrontend PRIVATE EditorPlatformWin32.cpp)
elseif(LINUX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PanguFontconfig REQUIRED IMPORTED_TARGET fontconfig)
    target_sources(PanguSceneEditorFrontend PRIVATE EditorPlatformLinux.cpp)
    target_link_libraries(PanguSceneEditorFrontend PRIVATE PkgConfig::PanguFontconfig)
endif()
pangu_attach_desktop_adapter(PanguSceneEditorFrontend)
target_include_directories(
    PanguSceneEditorFrontend
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    PRIVATE "../../../Runtime/Renderer/Private"
            "../../../Runtime/Input/Private/Content"
)
target_link_libraries(
    PanguSceneEditorFrontend
    PUBLIC PanguSceneEditorCore Pangu::Renderer
    PRIVATE PanguBuildOptions Pangu::Application Pangu::EngineHost ThirdParty::ImGui
)
