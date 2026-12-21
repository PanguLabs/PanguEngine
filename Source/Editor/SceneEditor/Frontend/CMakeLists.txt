cmake_minimum_required(VERSION 4.0)

if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguSceneEditorFrontend requires the Windows Clang toolchain.")
endif()

add_library(
    PanguSceneEditorFrontend STATIC
    SceneEditorWindow.cpp SceneEditorModule.cpp EditorPanels.cpp EditorInput.cpp EditorOverlay.cpp EditorPlay.cpp
    EditorScenePreview.cpp PlayInput.cpp EditorRouter.cpp EditorPlatform.cpp
)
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
