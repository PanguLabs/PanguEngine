cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "WaylandWindow requires the Linux Clang preset.")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Platform/Linux/WaylandDependencies.cmake")

add_library(PanguWaylandWindow INTERFACE)
add_library(ThirdParty::WaylandWindow ALIAS PanguWaylandWindow)
target_link_libraries(
    PanguWaylandWindow
    INTERFACE
        PkgConfig::PanguWayland
        PkgConfig::PanguLibdecor
)
