cmake_minimum_required(VERSION 4.0)

if(ANDROID OR IOS OR NOT (WIN32 OR LINUX OR APPLE) OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguSceneEditorCore requires a desktop Clang toolchain.")
endif()

# 编辑器及嵌入 Core 的项目测试沿用父构建图的所有权与上下文。
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../Developer/AssetTools"
    "${CMAKE_CURRENT_BINARY_DIR}/AssetTools"
)
add_library(
    PanguSceneEditorCore STATIC
    AssetDrop.cpp
    AssetEdits.cpp
    AssetFileTransaction.cpp
    EditorAssetIndex.cpp
    AssetRegistryView.cpp
    AuthorReferences.cpp
    AuthorScene.cpp
    PreviewBuildQueue.cpp
    SceneDocumentSession.cpp
    ScenePlaySession.cpp
    SceneSourceFile.cpp
    SceneWorkspace.cpp
)
target_include_directories(PanguSceneEditorCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}"
    "$<TARGET_PROPERTY:PanguAssetTools,INTERFACE_INCLUDE_DIRECTORIES>"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../../Developer/AssetTools/Private")
target_link_libraries(PanguSceneEditorCore
    PUBLIC Pangu::ECS Pangu::Task
    PRIVATE PanguAssetTools PanguBuildOptions ThirdParty::NlohmannJson)
