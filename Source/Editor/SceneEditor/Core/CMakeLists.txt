cmake_minimum_required(VERSION 4.0)

if(ANDROID OR IOS OR NOT (WIN32 OR LINUX OR APPLE) OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguSceneEditorCore requires a desktop Clang toolchain.")
endif()

add_library(
    PanguSceneEditorCore STATIC
    EditorAssetIndex.cpp
    SceneDocumentSession.cpp
    ScenePlaySession.cpp
    SceneSourceFile.cpp
    SceneWorkspace.cpp
)
target_include_directories(PanguSceneEditorCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(PanguSceneEditorCore PUBLIC Pangu::ECS PRIVATE PanguBuildOptions ThirdParty::NlohmannJson)
