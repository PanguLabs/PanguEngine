cmake_minimum_required(VERSION 4.0)

if(NOT (WIN32 OR LINUX OR (APPLE AND NOT IOS)) OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguSceneEditorFrontend requires a Windows, Linux, or macOS Clang toolchain.")
endif()

add_library(
    PanguSceneEditorFrontend STATIC
    EditorRuntime.cpp SceneEditorModule.cpp EditorPanels.cpp EditorInput.cpp EditorOverlay.cpp EditorPlay.cpp
    AssetBrowser.cpp AssetInspector.cpp EditorScenePreview.cpp PlayInput.cpp PlaySnapshot.cpp
    EditorRouter.cpp EditorPlatform.cpp PreviewWorker.cpp
)
if(WIN32)
    target_sources(PanguSceneEditorFrontend PRIVATE EditorPlatformWin32.cpp)
elseif(LINUX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PanguFontconfig REQUIRED IMPORTED_TARGET fontconfig)
    target_sources(PanguSceneEditorFrontend PRIVATE EditorPlatformLinux.cpp)
    target_link_libraries(PanguSceneEditorFrontend PRIVATE PkgConfig::PanguFontconfig)
elseif(APPLE AND NOT IOS)
    if(NOT CMAKE_OBJCXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "PanguSceneEditorFrontend requires Clang Objective-C++ on macOS.")
    endif()
    find_library(coreText CoreText REQUIRED NO_CACHE)
    set_source_files_properties(EditorRuntime.cpp PROPERTIES LANGUAGE OBJCXX)
    target_sources(PanguSceneEditorFrontend PRIVATE EditorPlatformMac.mm)
    target_link_libraries(PanguSceneEditorFrontend PRIVATE "${coreText}")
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
    PRIVATE PanguBuildOptions Pangu::Application Pangu::EngineHost ThirdParty::ImGui ThirdParty::NlohmannJson
)
