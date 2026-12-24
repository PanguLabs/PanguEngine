cmake_minimum_required(VERSION 4.0)

if(NOT (WIN32 OR LINUX OR (APPLE AND NOT IOS)) OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguEditor Dear ImGui requires a Windows, Linux, or macOS Clang toolchain.")
endif()
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Repo/imgui.h")
    message(FATAL_ERROR "Dear ImGui is missing. Initialize the pinned ImGui submodule.")
endif()

add_library(
    PanguThirdPartyImGui STATIC
    Repo/imgui.cpp
    Repo/imgui_draw.cpp
    Repo/imgui_tables.cpp
    Repo/imgui_widgets.cpp
)
add_library(ThirdParty::ImGui ALIAS PanguThirdPartyImGui)
target_include_directories(PanguThirdPartyImGui SYSTEM PUBLIC Repo)
