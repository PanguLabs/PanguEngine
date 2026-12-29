cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Pangu Taskflow requires Clang.")
endif()

set(taskflowSourceDir "${CMAKE_CURRENT_SOURCE_DIR}/Repo")
if(NOT EXISTS "${taskflowSourceDir}/taskflow/taskflow.hpp" OR NOT EXISTS "${taskflowSourceDir}/LICENSE")
    message(FATAL_ERROR "Pangu Taskflow submodule is missing or incomplete. Run: git submodule update --init --recursive")
endif()

add_library(ThirdPartyTaskflow INTERFACE)
add_library(ThirdParty::Taskflow ALIAS ThirdPartyTaskflow)
target_include_directories(ThirdPartyTaskflow SYSTEM INTERFACE "${taskflowSourceDir}")
