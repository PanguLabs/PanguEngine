include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildTool.cmake")

function(pangu_check_engine_graph)
    set(graph "${PANGU_CONFIGURED_ENGINE_GRAPH}")
    if(NOT ANDROID AND NOT IOS)
        if(graph STREQUAL "Foreign" OR CMAKE_BINARY_DIR MATCHES "/Foreign/(Game|Editor)/Modular/[^/]+$")
            message(FATAL_ERROR "Desktop Foreign build trees are retired. Use Scripts/build.ps1 build -Project or Scripts/build.sh build --project.")
        endif()
        if(PANGU_EXTERNAL_PROJECT)
            unset(PANGU_EXTERNAL_PROJECT CACHE)
            message(FATAL_ERROR "PANGU_EXTERNAL_PROJECT is reserved for mobile builds. Use Scripts/build.ps1 build -Project or Scripts/build.sh build --project.")
        endif()
        set(PANGU_CONFIGURED_ENGINE_GRAPH Native CACHE INTERNAL "Engine graph owner")
        return()
    endif()
    # 移动端外部 Modular 项目仍配置单独的构建图，Android Gradle 依赖该入口。
    if(NOT graph)
        if(CMAKE_BINARY_DIR MATCHES "/(Game|Editor)/(Modular|Monolithic)/[^/]+/Native$")
            set(graph Native)
        elseif(PANGU_EXTERNAL_PROJECT)
            set(graph Foreign)
        else()
            set(graph Native)
        endif()
    endif()
    if(graph STREQUAL "Native" AND PANGU_EXTERNAL_PROJECT)
        # CMake 在配置失败时也会保存命令行缓存；恢复原图以支持直接构建。
        unset(PANGU_EXTERNAL_PROJECT CACHE)
        message(
            FATAL_ERROR
            "Native mobile Engine graph cannot select an external project. Configure a separate build directory."
        )
    endif()
    if(graph STREQUAL "Foreign" AND NOT PANGU_EXTERNAL_PROJECT)
        if(PANGU_LAST_EXTERNAL_PROJECT)
            set(PANGU_EXTERNAL_PROJECT "${PANGU_LAST_EXTERNAL_PROJECT}" CACHE STRING "Selected external project" FORCE)
        endif()
        message(
            FATAL_ERROR
            "External mobile Engine graph requires PANGU_EXTERNAL_PROJECT."
        )
    endif()
    set(PANGU_CONFIGURED_ENGINE_GRAPH "${graph}" CACHE INTERNAL "Engine graph owner")
    if(PANGU_EXTERNAL_PROJECT)
        set(PANGU_LAST_EXTERNAL_PROJECT
            "${PANGU_EXTERNAL_PROJECT}"
            CACHE INTERNAL
            "Last external project in this graph"
        )
    endif()
endfunction()

function(pangu_external_graph_context output)
    file(REAL_PATH "${CMAKE_SOURCE_DIR}" topSource)
    file(REAL_PATH "${CMAKE_BINARY_DIR}" graphRoot)
    string(SHA256 identity "${topSource}|${graphRoot}")
    string(SUBSTRING "${identity}" 0 16 identity)
    set("${output}" "External-${identity}" PARENT_SCOPE)
endfunction()

function(pangu_initialize_build_layout)
    if(NOT CMAKE_GENERATOR STREQUAL "Ninja" OR CMAKE_CONFIGURATION_TYPES OR NOT CMAKE_BUILD_TYPE)
        message(FATAL_ERROR "Pangu build layout requires Ninja single-config with CMAKE_BUILD_TYPE")
    endif()
    if(NOT DEFINED PANGU_ENGINE_BUILD_ROOT OR PANGU_ENGINE_BUILD_ROOT STREQUAL "")
        set(PANGU_ENGINE_BUILD_ROOT "${CMAKE_BINARY_DIR}" CACHE PATH "Shared Engine artifact root" FORCE)
    endif()
    set(kindArgs)
    if(DEFINED PANGU_TARGET_KIND)
        set_property(
            GLOBAL
            PROPERTY
                PANGU_LAYOUT_PER_TARGET
                    ON
        )
        if(PANGU_TARGET_KIND STREQUAL "")
            message(FATAL_ERROR "PANGU_TARGET_KIND must be Game or Editor")
        endif()
        set(kindArgs
            --kind
            "${PANGU_TARGET_KIND}"
        )
    endif()
    if(
        CMAKE_SOURCE_DIR
            STREQUAL
            CMAKE_CURRENT_SOURCE_DIR
        AND NOT PANGU_EXTERNAL_PROJECT
        AND NOT PANGU_ANDROID_ASSET_ROOT
        AND NOT PANGU_NATIVE_ACTIVITY_SHADER_OUTPUT_ROOT
    )
        set(context Native)
    else()
        pangu_external_graph_context(context)
    endif()
    set_property(
        GLOBAL
        PROPERTY
            PANGU_LAYOUT_GRAPH_CONTEXT
                "${context}"
    )
    pangu_prepare_build_tool(tool)
    get_property(toolRoot GLOBAL PROPERTY PANGU_BUILD_TOOL_SOURCE)
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                "${toolRoot}/Private/BuildLayout.h"
                "${toolRoot}/Private/BuildLayout.cpp"
                "${toolRoot}/Private/Main.cpp"
                "${toolRoot}/CMakeLists.txt"
    )
    execute_process(
        COMMAND
            "${tool}" layout --engine-source "${CMAKE_CURRENT_SOURCE_DIR}" --engine-build "${PANGU_ENGINE_BUILD_ROOT}"
            --project-source "${CMAKE_SOURCE_DIR}" --project-build "${CMAKE_BINARY_DIR}" --mode "${PANGU_LINK_MODE}"
            --config "${CMAKE_BUILD_TYPE}" --platform "${CMAKE_SYSTEM_NAME}" ${kindArgs}
        RESULT_VARIABLE status
        OUTPUT_VARIABLE layout
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Pangu build layout failed: ${error}")
    endif()
    foreach(
        field
        IN
        ITEMS
            kind
            engine_source
            engine_build
            project_source
            project_build
            current_project
            current_context
    )
        string(JSON value GET "${layout}" "${field}")
        string(TOUPPER "${field}" fieldKey)
        set_property(
            GLOBAL
            PROPERTY
                "PANGU_LAYOUT_${fieldKey}"
                    "${value}"
        )
    endforeach()
    string(JSON kind GET "${layout}" kind)
    set(PANGU_TARGET_KIND "${kind}" PARENT_SCOPE)
    string(JSON state GET "${layout}" current_project)
    string(JSON header GET "${layout}" current_context)
    set_property(
        DIRECTORY
            "${CMAKE_SOURCE_DIR}"
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                "${state}"
                "${header}"
    )
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                "${state}"
                "${header}"
    )
    set(PANGU_SOURCE_OWNER engine PARENT_SCOPE)
    # 接线定点迁移到新目录；保留旧产物，不清理其他任务或平台缓存。
    if(EXISTS "${CMAKE_CURRENT_BINARY_DIR}/Source/Runtime/Foundation/CMakeFiles")
        message(
            STATUS
            "Pangu build layout migration: legacy object directories are replaced by ${PANGU_ENGINE_BUILD_ROOT}/Targets; old artifacts retained"
        )
    endif()
endfunction()

function(pangu_owned_build_root output owner)
    if(NOT owner MATCHES "^(engine|project)$")
        message(FATAL_ERROR "Pangu source owner must be engine|project, got '${owner}'")
    endif()
    string(TOUPPER "${owner}" ownerKey)
    get_property(root GLOBAL PROPERTY "PANGU_LAYOUT_${ownerKey}_BUILD")
    if(owner STREQUAL "project" AND PANGU_PROJECT_OWNER_BUILD)
        set(root "${PANGU_PROJECT_OWNER_BUILD}")
    endif()
    if(NOT root)
        # 仅使用 Module 策略的独立契约夹具仍使用其原生顶层根。
        set(root "${CMAKE_BINARY_DIR}")
    endif()
    set("${output}" "${root}" PARENT_SCOPE)
endfunction()

function(pangu_add_owned_subdirectory)
    cmake_parse_arguments(PARSE_ARGV 0 arg "EXCLUDE_FROM_ALL" "SOURCE_DIR;OWNER;RELATIVE_BINARY_DIR" "")
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES OR NOT arg_SOURCE_DIR OR NOT arg_RELATIVE_BINARY_DIR)
        message(FATAL_ERROR "pangu_add_owned_subdirectory requires SOURCE_DIR OWNER RELATIVE_BINARY_DIR")
    endif()
    if(IS_ABSOLUTE "${arg_RELATIVE_BINARY_DIR}" OR arg_RELATIVE_BINARY_DIR MATCHES "(^|[/\\\\])\\.\\.([/\\\\]|$)")
        message(FATAL_ERROR "RELATIVE_BINARY_DIR must remain within its owned build root")
    endif()
    pangu_owned_build_root(root "${arg_OWNER}")
    set(PANGU_SOURCE_OWNER "${arg_OWNER}")
    set(exclude)
    if(arg_EXCLUDE_FROM_ALL)
        set(exclude EXCLUDE_FROM_ALL)
    endif()
    add_subdirectory("${arg_SOURCE_DIR}" "${root}/Targets/${arg_RELATIVE_BINARY_DIR}" ${exclude})
    _pangu_configure_owned_targets("${root}/Targets/${arg_RELATIVE_BINARY_DIR}" "${arg_OWNER}")
endfunction()

function(_pangu_configure_owned_targets directory owner)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(targetOwner "${target}" PANGU_SOURCE_OWNER)
        if(NOT targetOwner)
            set(targetOwner "${owner}")
            set_property(
                TARGET
                    "${target}"
                PROPERTY
                    PANGU_SOURCE_OWNER
                        "${owner}"
            )
        endif()
        if(targetOwner STREQUAL "project" AND PANGU_PROJECT_OWNER_BUILD)
            set_property(
                TARGET
                    "${target}"
                PROPERTY
                    PANGU_LAYOUT_PROJECT_BUILD
                        "${PANGU_PROJECT_OWNER_BUILD}"
            )
            set_property(
                TARGET
                    "${target}"
                PROPERTY
                    PANGU_LAYOUT_PROJECT_SOURCE
                        "${PANGU_PROJECT_OWNER_SOURCE}"
            )
        endif()
        get_target_property(kind "${target}" TYPE)
        get_target_property(imported "${target}" IMPORTED)
        if(imported OR NOT kind MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY|OBJECT_LIBRARY)$")
            continue()
        endif()
        if(targetOwner STREQUAL "engine")
            _pangu_relocate_engine_outputs("${target}")
        endif()
        get_target_property(source "${target}" SOURCE_DIR)
        get_target_property(included "${target}" PANGU_CONTEXT_INCLUDED)
        if(targetOwner STREQUAL "engine" AND NOT source MATCHES "/Source/ThirdParty/" AND NOT included)
            get_property(header GLOBAL PROPERTY PANGU_LAYOUT_CURRENT_CONTEXT)
            target_compile_options(
                "${target}"
                PRIVATE
                    -include
                    "${header}"
            )
            set_property(
                TARGET
                    "${target}"
                PROPERTY
                    PANGU_CONTEXT_INCLUDED
                        ON
            )
        endif()
    endforeach()
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        _pangu_configure_owned_targets("${child}" "${owner}")
    endforeach()
endfunction()

function(_pangu_relocate_engine_outputs target)
    get_property(projectBuild GLOBAL PROPERTY PANGU_LAYOUT_PROJECT_BUILD)
    get_property(engineBuild GLOBAL PROPERTY PANGU_LAYOUT_ENGINE_BUILD)
    if(NOT projectBuild OR NOT engineBuild)
        return()
    endif()
    get_target_property(binary "${target}" BINARY_DIR)
    set(configurations
        Debug
        Release
        RelWithDebInfo
        MinSizeRel
        "${CMAKE_BUILD_TYPE}"
    )
    list(REMOVE_DUPLICATES configurations)
    foreach(kind IN ITEMS ARCHIVE LIBRARY RUNTIME)
        set(properties "${kind}_OUTPUT_DIRECTORY")
        foreach(configuration IN LISTS configurations)
            string(TOUPPER "${configuration}" configuration)
            list(APPEND properties "${kind}_OUTPUT_DIRECTORY_${configuration}")
        endforeach()
        foreach(property IN LISTS properties)
            get_target_property(output "${target}" "${property}")
            if(NOT output)
                continue()
            endif()
            cmake_path(ABSOLUTE_PATH output BASE_DIRECTORY "${binary}" NORMALIZE)
            cmake_path(
                IS_PREFIX
                engineBuild
                "${output}"
                NORMALIZE
                withinEngine
            )
            if(withinEngine)
                continue()
            endif()
            cmake_path(
                IS_PREFIX
                projectBuild
                "${output}"
                NORMALIZE
                withinProject
            )
            if(withinProject)
                file(
                    RELATIVE_PATH
                    relative
                    "${projectBuild}"
                    "${output}"
                )
                set_property(
                    TARGET
                        "${target}"
                    PROPERTY
                        "${property}"
                            "${engineBuild}/${relative}"
                )
            endif()
        endforeach()
    endforeach()
endfunction()
function(pangu_add_project_directory)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "SOURCE_DIR;BUILD_ROOT;NAME;ENTRY_DIR" "")
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT arg_SOURCE_DIR
        OR "${arg_NAME}"
            STREQUAL
            ""
        OR NOT IS_ABSOLUTE
            "${arg_BUILD_ROOT}"
    )
        message(FATAL_ERROR "pangu_add_project_directory requires SOURCE_DIR, absolute BUILD_ROOT and NAME")
    endif()
    file(REAL_PATH "${arg_SOURCE_DIR}" source)
    cmake_path(NORMAL_PATH arg_BUILD_ROOT OUTPUT_VARIABLE normalizedRoot)
    file(MAKE_DIRECTORY "${normalizedRoot}")
    file(REAL_PATH "${normalizedRoot}" platformRoot)
    cmake_path(
        IS_PREFIX
        platformRoot
        "${source}"
        NORMALIZE
        overlapsSource
    )
    if(NOT arg_ENTRY_DIR)
        set(arg_ENTRY_DIR "${source}")
    endif()
    if(overlapsSource OR NOT EXISTS "${arg_ENTRY_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Invalid project owner source or build root: ${source}, ${platformRoot}")
    endif()
    _pangu_claim_project_root("${platformRoot}" "${source}" "")
    set_property(
        GLOBAL
        PROPERTY
            PANGU_LAYOUT_PER_TARGET
                ON
    )
    get_property(kind GLOBAL PROPERTY PANGU_LAYOUT_KIND)
    get_property(context GLOBAL PROPERTY PANGU_LAYOUT_GRAPH_CONTEXT)
    set(PANGU_PROJECT_OWNER_SOURCE "${source}")
    set(PANGU_PROJECT_OWNER_BUILD "${platformRoot}/${kind}/${PANGU_LINK_MODE}/${CMAKE_BUILD_TYPE}/${context}")
    file(REAL_PATH "${CMAKE_BINARY_DIR}" graphRoot)
    set(previousGraphRoot "")
    if(PANGU_SHARED_HOST_CONSUMER AND graphRoot STREQUAL PANGU_PROJECT_OWNER_BUILD)
        # 旧消费图使用同级 Intermediate，产物已经归当前项目的 Native 所有。
        cmake_path(GET graphRoot PARENT_PATH previousGraphRoot)
        cmake_path(APPEND previousGraphRoot Intermediate)
    endif()
    _pangu_claim_project_root("${PANGU_PROJECT_OWNER_BUILD}" "${graphRoot}" "${previousGraphRoot}")
    set(PANGU_PROJECT_NAME "${arg_NAME}")
    set(PANGU_SOURCE_OWNER project)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}/Bin")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}/Lib")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}/Lib")
    add_subdirectory("${arg_ENTRY_DIR}" "${PANGU_PROJECT_OWNER_BUILD}/Targets")
    _pangu_configure_owned_targets("${PANGU_PROJECT_OWNER_BUILD}/Targets" project)
endfunction()

function(_pangu_claim_project_root root source previousSource)
    file(MAKE_DIRECTORY "${root}")
    file(LOCK "${root}/.pangu-owner.lock" GUARD FUNCTION TIMEOUT 30)
    set(marker "${root}/.pangu-owner")
    if(EXISTS "${marker}")
        file(READ "${marker}" existing)
        if(existing STREQUAL source)
            return()
        endif()
        if(NOT previousSource OR NOT existing STREQUAL previousSource)
            message(FATAL_ERROR "Project output owner conflict: '${existing}' and '${source}' at '${root}'")
        endif()
    endif()
    file(WRITE "${marker}.tmp" "${source}")
    file(RENAME "${marker}.tmp" "${marker}")
endfunction()
