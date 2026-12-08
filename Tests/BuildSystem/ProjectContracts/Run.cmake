cmake_minimum_required(VERSION 4.0)

set(cases
    EngineEmbedding
    Manifest
    EngineRevision
    Layout
    ConsumerConfigure
    Plugins
    Incremental
    TestOwnership
    BuildOwnership
)
if(NOT case IN_LIST cases)
    message(FATAL_ERROR "Unknown ProjectContracts case '${case}'. Available cases: ${cases}")
endif()
if(NOT (CMAKE_HOST_WIN32 OR CMAKE_HOST_LINUX OR CMAKE_HOST_APPLE))
    message(FATAL_ERROR "ProjectContracts requires Windows, Linux or macOS")
endif()
if(case STREQUAL BuildOwnership AND NOT CMAKE_HOST_WIN32)
    message(FATAL_ERROR "BuildOwnership requires a Windows host")
endif()

file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../../.." PANGU_ENGINE_SOURCE_DIR)
set(PANGU_SOURCE_ROOT "${PANGU_ENGINE_SOURCE_DIR}")
set(projectFixtures "${CMAKE_CURRENT_LIST_DIR}/../Fixtures")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguBuildLayout.cmake")
pangu_engine_platform_build_root("${PANGU_ENGINE_SOURCE_DIR}" enginePlatformRoot)
set(PANGU_META_HOST_BUILD_ROOT "${enginePlatformRoot}/Tests")
set(unit "BuildSystem.${case}")
if(case STREQUAL TestOwnership)
    if(CMAKE_HOST_APPLE)
        set(ownershipDefault Base)
        set(ownershipStages Base Project Engine Provider)
    else()
        set(ownershipDefault All)
        set(ownershipStages All)
    endif()
    if(NOT DEFINED PANGU_OWNERSHIP_STAGE)
        set(PANGU_OWNERSHIP_STAGE "${ownershipDefault}")
    endif()
    if(NOT PANGU_OWNERSHIP_STAGE IN_LIST ownershipStages)
        message(FATAL_ERROR "Unsupported TestOwnership stage '${PANGU_OWNERSHIP_STAGE}'. Available stages: ${ownershipStages}")
    endif()
    string(APPEND unit ".${PANGU_OWNERSHIP_STAGE}")
endif()
set(PANGU_TEST_ROOT "${PANGU_META_HOST_BUILD_ROOT}/${unit}")
if(CMAKE_HOST_WIN32 AND NOT DEFINED PANGU_TEST_BUILD_JOBS AND "$ENV{PANGU_TEST_BUILD_JOBS}" STREQUAL "")
    set(PANGU_TEST_BUILD_JOBS 4)
endif()
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestBuildJobs.cmake")
if(case STREQUAL TestOwnership)
    # 保留原有的阶段监督预算，避免影响夹具中的测试发现和业务超时。
    set(ownershipTimeout 900)
    if(CMAKE_HOST_APPLE AND PANGU_OWNERSHIP_STAGE STREQUAL Engine)
        set(ownershipTimeout 1500)
    endif()
    execute_process(
        COMMAND "${CMAKE_COMMAND}"
            "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
            "-DPANGU_SOURCE_ROOT=${PANGU_SOURCE_ROOT}"
            "-DPANGU_TEST_ROOT=${PANGU_TEST_ROOT}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_OWNERSHIP_STAGE=${PANGU_OWNERSHIP_STAGE}"
            "-DprojectFixtures=${projectFixtures}"
            -P "${CMAKE_CURRENT_LIST_DIR}/TestOwnership.cmake"
        TIMEOUT "${ownershipTimeout}"
        COMMAND_ERROR_IS_FATAL ANY
    )
else()
    include("${CMAKE_CURRENT_LIST_DIR}/${case}.cmake")
endif()
