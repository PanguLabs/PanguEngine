cmake_minimum_required(VERSION 4.0)

add_library(PanguSceneEditing STATIC ScenePlaySession.cpp SceneWorkspace.cpp)
target_include_directories(PanguSceneEditing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(PanguSceneEditing PUBLIC Pangu::ECS PRIVATE PanguBuildOptions)
