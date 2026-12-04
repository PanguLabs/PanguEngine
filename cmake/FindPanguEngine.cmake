# 源码包只负责发现；由 Project 在 project() 后显式初始化同一目标图。
include(FindPackageHandleStandardArgs)
cmake_path(GET CMAKE_CURRENT_LIST_DIR PARENT_PATH panguEngineSourceDir)
file(REAL_PATH "${panguEngineSourceDir}" panguEngineSourceDir)
set(panguEngineSourceValid TRUE)
if(PANGU_ENGINE_SOURCE_DIR)
    file(REAL_PATH "${PANGU_ENGINE_SOURCE_DIR}" panguEngineRequestedSourceDir)
    set(panguEngineSelectedSourceDir "${panguEngineSourceDir}")
    if(CMAKE_HOST_WIN32)
        string(TOLOWER "${panguEngineRequestedSourceDir}" panguEngineRequestedSourceDir)
        string(TOLOWER "${panguEngineSelectedSourceDir}" panguEngineSelectedSourceDir)
    endif()
    if(NOT panguEngineRequestedSourceDir STREQUAL panguEngineSelectedSourceDir)
        set(panguEngineSourceValid FALSE)
    endif()
else()
    set(PANGU_ENGINE_SOURCE_DIR "${panguEngineSourceDir}")
endif()
foreach(
    panguEngineRequiredFile
    IN
    ITEMS
        CMakeLists.txt
        cmake/PanguApplication.cmake
        cmake/PanguBuildLayout.cmake
        cmake/PanguRuntimeDeployment.cmake
        Source/Runtime/Foundation/CMakeLists.txt
        Source/Runtime/EngineHost/CMakeLists.txt
)
    if(NOT EXISTS "${panguEngineSourceDir}/${panguEngineRequiredFile}")
        set(panguEngineSourceValid FALSE)
    endif()
endforeach()
find_package_handle_standard_args(
    PanguEngine
    REQUIRED_VARS
        PANGU_ENGINE_SOURCE_DIR
        panguEngineSourceValid
    HANDLE_COMPONENTS
    REASON_FAILURE_MESSAGE
        "CMAKE_MODULE_PATH must select a complete Engine source tree matching PANGU_ENGINE_SOURCE_DIR."
)
if(NOT PanguEngine_FOUND)
    return()
endif()
set(PANGU_ENGINE_SOURCE_DIR "${panguEngineSourceDir}")

function(_pangu_claim_embedded_engine_root root engineSource)
    _pangu_config_real_path("${engineSource}" engineSource)
    _pangu_config_real_path("${CMAKE_SOURCE_DIR}" projectSource)
    _pangu_config_real_path("${CMAKE_BINARY_DIR}" projectBuild)
    foreach(source IN ITEMS "${engineSource}" "${projectSource}")
        cmake_path(IS_PREFIX root "${source}" NORMALIZE overlaps)
        if(overlaps)
            message(FATAL_ERROR "Embedded Engine build root '${root}' overlaps source '${source}'")
        endif()
    endforeach()
    file(LOCK "${root}/.pangu-config-root.lock" GUARD FUNCTION TIMEOUT 30)
    if(EXISTS "${root}/.pangu-config-root")
        file(READ "${root}/.pangu-config-root" formal)
        if(NOT formal MATCHES "^PanguConfigRoot 1\nLegacyProject\n([^\n]+)\n$")
            message(FATAL_ERROR "pangu_initialize requires an exclusive embedded Engine root: ${root}")
        endif()
        _pangu_config_real_path("${CMAKE_MATCH_1}" legacySource)
        if(NOT legacySource STREQUAL projectSource)
            message(FATAL_ERROR "embedded Engine root owner conflict at ${root}: '${legacySource}' and '${projectSource}'")
        endif()
    endif()
    if(EXISTS "${root}/Generated/Engine/Config.cmake")
        message(FATAL_ERROR "pangu_initialize requires an exclusive embedded Engine root: ${root}")
    endif()
    set(identity "PanguEmbedded 1\n${engineSource}\n${projectSource}\n${projectBuild}\n")
    set(marker "${root}/.pangu-embedded-owner")
    if(EXISTS "${marker}")
        file(READ "${marker}" previous)
        if(NOT previous STREQUAL identity)
            message(FATAL_ERROR "embedded Engine root owner conflict at ${root}: recorded '${previous}', requested '${identity}'")
        endif()
        return()
    endif()
    # 旧嵌入图已保存真实根。仅原调用者可在不更新旧 BuildContext 的情况下取得新记录。
    set(context "${root}/Generated/BuildContext/CurrentProject.json")
    if(EXISTS "${context}")
        file(READ "${context}" state)
        set(keys engine_source engine_build project_source project_build)
        set(paths "${engineSource}" "${root}" "${projectSource}" "${projectBuild}")
        foreach(key expected IN ZIP_LISTS keys paths)
            string(JSON value ERROR_VARIABLE error GET "${state}" "${key}")
            if(error OR NOT IS_ABSOLUTE "${value}" OR NOT IS_DIRECTORY "${value}")
                message(FATAL_ERROR "embedded Engine root owner conflict at ${root}: invalid recorded ${key} '${value}'")
            endif()
            _pangu_config_real_path("${value}" previous)
            if(NOT previous STREQUAL expected)
                message(FATAL_ERROR "embedded Engine root owner conflict at ${root}: ${key} '${previous}' and '${expected}'")
            endif()
        endforeach()
    elseif(EXISTS "${root}/Targets/Engine")
        _pangu_reject_config_root_migration("${root}")
    endif()
    file(WRITE "${marker}.tmp" "${identity}")
    file(RENAME "${marker}.tmp" "${marker}")
endfunction()

function(pangu_initialize)
    if(ARGC GREATER 0)
        message(FATAL_ERROR "pangu_initialize takes no arguments; set PANGU_ENGINE_BUILD_ROOT before calling it")
    endif()
    if(NOT PANGU_ENGINE_BUILD_ROOT)
        set(PANGU_ENGINE_BUILD_ROOT "${CMAKE_BINARY_DIR}" CACHE PATH "Shared Engine artifact root" FORCE)
    endif()
    if(NOT IS_ABSOLUTE "${PANGU_ENGINE_BUILD_ROOT}")
        message(FATAL_ERROR "Pangu Engine build root must be absolute")
    endif()

    # 全局语言列表也包含其他目录启用的语言，编译器信息须在调用方可见。
    get_property(enabledLanguages GLOBAL PROPERTY ENABLED_LANGUAGES)
    if(
        NOT "C"
            IN_LIST
            enabledLanguages
        OR NOT "CXX"
            IN_LIST
            enabledLanguages
        OR NOT CMAKE_C_COMPILER_ID
        OR NOT CMAKE_CXX_COMPILER_ID
    )
        message(
            FATAL_ERROR
            "pangu_initialize requires Project languages C and CXX. Use project(... LANGUAGES C CXX) in the top-level CMakeLists.txt."
        )
    endif()

    cmake_path(GET CMAKE_CURRENT_FUNCTION_LIST_DIR PARENT_PATH panguEngineSourceDir)
    file(REAL_PATH "${panguEngineSourceDir}" panguEngineSourceDir)
    include("${panguEngineSourceDir}/cmake/PanguBuildLayout.cmake")
    pangu_engine_platform_build_root("${panguEngineSourceDir}" platformRoot)
    file(MAKE_DIRECTORY "${PANGU_ENGINE_BUILD_ROOT}")
    _pangu_config_real_path("${PANGU_ENGINE_BUILD_ROOT}" engineBuild)
    _pangu_config_real_path("${platformRoot}" platformRoot)
    cmake_path(RELATIVE_PATH engineBuild BASE_DIRECTORY "${platformRoot}" OUTPUT_VARIABLE relative)
    string(TOLOWER "${relative}" relative)
    if(relative MATCHES "^(editor|game)/(modular|monolithic)/[^/]+$")
        message(FATAL_ERROR "pangu_initialize requires an exclusive embedded Engine root: ${engineBuild}")
    endif()
    _pangu_claim_embedded_engine_root("${engineBuild}" "${panguEngineSourceDir}")
    include("${panguEngineSourceDir}/cmake/PanguRuntimeDeployment.cmake")
    include("${panguEngineSourceDir}/cmake/PanguApplication.cmake")
    set(PANGU_ENGINE_SOURCE_DIR "${panguEngineSourceDir}" PARENT_SCOPE)
    set(PANGU_SOURCE_OWNER project PARENT_SCOPE)
    add_subdirectory("${panguEngineSourceDir}" "${PANGU_ENGINE_BUILD_ROOT}/Targets/Engine")
endfunction()
