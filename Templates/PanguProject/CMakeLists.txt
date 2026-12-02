cmake_minimum_required(VERSION 4.0)
set(PANGU_ENGINE_SOURCE_DIR "" CACHE PATH "PanguEngine source checkout")
if(NOT EXISTS "${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguEngineRevision.cmake")
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/Engine.commit" expected LIMIT_COUNT 1)
    message(
        FATAL_ERROR
        "PANGU_ENGINE_SOURCE_DIR must reference the PanguEngine source checkout: '${PANGU_ENGINE_SOURCE_DIR}', expected ${expected}"
    )
endif()
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/ValidateBuildEnvironment.cmake")
project(
    PanguProject
    LANGUAGES
        C
        CXX
)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(PANGU_TARGET_KIND Game CACHE STRING "Project host kind")
set(PANGU_LINK_MODE Monolithic CACHE STRING "Project module linkage")
if(NOT PANGU_TARGET_KIND STREQUAL "Game" OR NOT PANGU_LINK_MODE STREQUAL "Monolithic")
    message(FATAL_ERROR "External project root requires Game + Monolithic")
endif()
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguEngineRevision.cmake")
pangu_validate_project_lock("${PANGU_ENGINE_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
list(PREPEND CMAKE_MODULE_PATH "${PANGU_ENGINE_SOURCE_DIR}/cmake")
find_package(PanguEngine REQUIRED MODULE)
if(NOT PANGU_ENGINE_BUILD_ROOT)
    pangu_project_engine_build_root(PANGU_ENGINE_BUILD_ROOT)
endif()
pangu_initialize()
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake")
pangu_add_projects(
    ENGINE_ROOT
    "${PANGU_ENGINE_SOURCE_DIR}"
    PROJECT
    "${CMAKE_CURRENT_SOURCE_DIR}"
)
