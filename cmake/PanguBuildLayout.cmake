include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildTool.cmake")

function(_pangu_reject_config_root_migration root)
    message(
        FATAL_ERROR
        "Pangu configuration root migration for '${root}'. "
        "Back up the old directory before any direct CMake reconfigure, then configure into an empty directory."
    )
endfunction()

function(_pangu_config_path_disk_case path output)
    cmake_path(GET path FILENAME name)
    if(name STREQUAL "")
        if(path MATCHES "^[a-z]:/$")
            string(TOUPPER "${path}" path)
        endif()
        set("${output}" "${path}" PARENT_SCOPE)
        return()
    endif()
    cmake_path(GET path PARENT_PATH parent)
    _pangu_config_path_disk_case("${parent}" parent)
    # Windows GLOB 返回磁盘拼写。优先精确命中，兼容可区分大小写的目录。
    string(
        REGEX REPLACE "(\\[|\\])"
        "[\\1]"
        pattern
        "${parent}/${name}"
    )
    file(GLOB matches LIST_DIRECTORIES TRUE RELATIVE "${parent}" "${pattern}")
    list(LENGTH matches count)
    if(count EQUAL 1 AND NOT name IN_LIST matches)
        list(GET matches 0 name)
    endif()
    cmake_path(APPEND parent "${name}")
    set("${output}" "${parent}" PARENT_SCOPE)
endfunction()

function(_pangu_config_real_path path output)
    file(REAL_PATH "${path}" resolved)
    if(CMAKE_HOST_WIN32)
        _pangu_config_path_disk_case("${resolved}" resolved)
    endif()
    set("${output}" "${resolved}" PARENT_SCOPE)
endfunction()

function(_pangu_claim_config_root root role source)
    if(NOT IS_ABSOLUTE "${root}" OR NOT IS_ABSOLUTE "${source}" OR NOT IS_DIRECTORY "${source}")
        message(FATAL_ERROR "Configuration root and existing source directory must be absolute: '${root}', '${source}'")
    endif()
    file(MAKE_DIRECTORY "${root}")
    _pangu_config_real_path("${root}" root)
    _pangu_config_real_path("${source}" source)
    cmake_path(
        IS_PREFIX
        root
        "${source}"
        NORMALIZE
        overlapsSource
    )
    if(overlapsSource)
        message(FATAL_ERROR "Configuration root '${root}' overlaps its source '${source}'")
    endif()
    file(LOCK "${root}/.pangu-config-root.lock" GUARD FUNCTION TIMEOUT 30)
    if(NOT role STREQUAL "LegacyProject" AND EXISTS "${root}/.pangu-embedded-owner")
        _pangu_reject_config_root_migration("${root}")
    endif()
    set(marker "${root}/.pangu-config-root")
    set(identity "PanguConfigRoot 1\n${role}\n${source}\n")
    if(EXISTS "${marker}")
        file(READ "${marker}" existing)
        if(existing STREQUAL identity)
            return()
        endif()
        if(NOT existing MATCHES "^PanguConfigRoot 1\n(Engine|Project|EmbeddedProject|LegacyProject)\n(.+)\n$")
            _pangu_reject_config_root_migration("${root}")
        endif()
        set(existingRole "${CMAKE_MATCH_1}")
        set(existingSource "${CMAKE_MATCH_2}")
        if(existingRole STREQUAL "LegacyProject" AND NOT role STREQUAL "LegacyProject")
            _pangu_reject_config_root_migration("${root}")
        endif()
        # 只有原拼写仍指向目录时，才允许匹配不同的 Windows 拼写。
        if(
            CMAKE_HOST_WIN32 AND existingRole STREQUAL role AND IS_ABSOLUTE "${existingSource}"
            AND IS_DIRECTORY "${existingSource}"
        )
            _pangu_config_path_disk_case("${existingSource}" existingSource)
            if(existingSource STREQUAL source)
                return()
            endif()
        endif()
        message(
            FATAL_ERROR
            "Configuration root owner conflict at '${root}': ${existingRole} '${existingSource}' and ${role} '${source}'"
        )
    endif()

    # --fresh 已删除旧 cache 和 CMakeFiles，独立目录中的产品对象仍可识别。
    foreach(
        entry
        IN
        ITEMS
            CMakeCache.txt
            build.ninja
            Bin
            Lib
            Generated
            Targets
            Deploy
    )
        if(EXISTS "${root}/${entry}")
            _pangu_reject_config_root_migration("${root}")
        endif()
    endforeach()
    file(GLOB legacyContexts LIST_DIRECTORIES TRUE "${root}/External-*")
    foreach(context IN LISTS legacyContexts)
        cmake_path(GET context FILENAME contextName)
        string(LENGTH "${contextName}" contextLength)
        if(IS_DIRECTORY "${context}" AND contextLength EQUAL 25 AND contextName MATCHES "^External-[0-9a-f]+$")
            _pangu_reject_config_root_migration("${root}")
        endif()
    endforeach()
    file(WRITE "${marker}.tmp" "${identity}")
    file(RENAME "${marker}.tmp" "${marker}")
endfunction()

function(pangu_claim_config_root)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "ROOT;ROLE;SOURCE" "")
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES OR NOT arg_ROLE MATCHES "^(Engine|Project)$")
        message(FATAL_ERROR "pangu_claim_config_root requires ROOT, ROLE Engine|Project and SOURCE")
    endif()
    _pangu_claim_config_root("${arg_ROOT}" "${arg_ROLE}" "${arg_SOURCE}")
endfunction()

function(pangu_engine_platform_build_root engineRoot output)
    set(platform "${CMAKE_SYSTEM_NAME}")
    if(NOT platform AND CMAKE_TOOLCHAIN_FILE MATCHES "android[.]toolchain[.]cmake$")
        set(platform Android)
    elseif(NOT platform AND CMAKE_TOOLCHAIN_FILE MATCHES "/iOS/Toolchain[.]cmake$")
        set(platform iOS)
    endif()
    if(NOT platform)
        set(platform "${CMAKE_HOST_SYSTEM_NAME}")
    endif()
    if(platform STREQUAL "Darwin")
        set(platform macOS)
    endif()
    if(platform MATCHES "^(Windows|Android)$")
        set(platformRoot "${engineRoot}/Build/${platform}")
    elseif(platform MATCHES "^(Linux|macOS|iOS)$")
        set(platformRoot "$ENV{HOME}/PanguEngineBuild/${platform}")
    else()
        return()
    endif()
    set("${output}" "${platformRoot}" PARENT_SCOPE)
endfunction()

function(pangu_claim_standalone_engine_config_root)
    pangu_engine_platform_build_root("${CMAKE_CURRENT_SOURCE_DIR}" platformRoot)
    if(NOT IS_DIRECTORY "${platformRoot}")
        return()
    endif()
    _pangu_config_real_path("${platformRoot}" platformRoot)
    _pangu_config_real_path("${CMAKE_BINARY_DIR}" root)
    cmake_path(RELATIVE_PATH root BASE_DIRECTORY "${platformRoot}" OUTPUT_VARIABLE relativeRoot)
    if(relativeRoot MATCHES "^(Game|Editor)/(Modular|Monolithic)/[a-zA-Z0-9_]+$")
        pangu_claim_config_root(ROOT "${root}" ROLE Engine SOURCE "${CMAKE_CURRENT_SOURCE_DIR}")
    elseif(CMAKE_HOST_WIN32 AND relativeRoot MATCHES "^([^/]+/[^/]+)/([a-zA-Z0-9_]+)$")
        string(TOLOWER "${CMAKE_MATCH_1}" actualTarget)
        set(config "${CMAKE_MATCH_2}")
        foreach(target IN ITEMS Game/Modular Game/Monolithic Editor/Modular Editor/Monolithic)
            string(TOLOWER "${target}" targetKey)
            if(actualTarget STREQUAL targetKey AND IS_DIRECTORY "${platformRoot}/${target}/${config}")
                _pangu_config_real_path("${platformRoot}/${target}/${config}" expected)
                if(expected STREQUAL root)
                    pangu_claim_config_root(ROOT "${root}" ROLE Engine SOURCE "${CMAKE_CURRENT_SOURCE_DIR}")
                endif()
                return()
            endif()
        endforeach()
    endif()
endfunction()

function(pangu_check_engine_graph)
    set(graph "${PANGU_CONFIGURED_ENGINE_GRAPH}")
    if(PANGU_EXTERNAL_PROJECT)
        unset(PANGU_EXTERNAL_PROJECT CACHE)
        message(FATAL_ERROR "PANGU_EXTERNAL_PROJECT is retired. Use cmake/ProjectConsumer with PANGU_PROJECT_MANIFEST, or -PpanguProject in Templates/Android.")
    endif()
    if(PANGU_LEGACY_NATIVE_PROJECTS OR PANGU_EXPORT_SHARED_EDITOR OR PANGU_EXPORT_SHARED_GAME)
        message(FATAL_ERROR "The legacy project graph is retired. Use cmake/ProjectConsumer with PANGU_PROJECT_MANIFEST and a separate build directory.")
    endif()
    if(NOT ANDROID AND NOT IOS)
        if(graph STREQUAL "Foreign" OR CMAKE_BINARY_DIR MATCHES "/Foreign/(Game|Editor)/Modular/[^/]+$")
            message(FATAL_ERROR "Desktop Foreign build trees are retired. Use Scripts/build.ps1 build -Project or Scripts/build.sh build --project.")
        endif()
        set(PANGU_CONFIGURED_ENGINE_GRAPH Native CACHE INTERNAL "Engine graph owner")
        return()
    endif()
    if(graph STREQUAL "Foreign" OR PANGU_ANDROID_PROJECT)
        unset(PANGU_ANDROID_PROJECT CACHE)
        message(FATAL_ERROR "Use the project consumer for mobile games, or select -PpanguProject in Templates/Android.")
    endif()
    set(PANGU_CONFIGURED_ENGINE_GRAPH Native CACHE INTERNAL "Engine graph owner")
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
    file(REAL_PATH "${normalizedRoot}" buildRoot)
    cmake_path(
        IS_PREFIX
        buildRoot
        "${source}"
        NORMALIZE
        overlapsSource
    )
    if(NOT arg_ENTRY_DIR)
        set(arg_ENTRY_DIR "${source}")
    endif()
    if(overlapsSource OR NOT EXISTS "${arg_ENTRY_DIR}/CMakeLists.txt")
        message(FATAL_ERROR "Invalid project owner source or build root: ${source}, ${buildRoot}")
    endif()
    set_property(
        GLOBAL
        PROPERTY
            PANGU_LAYOUT_PER_TARGET
                ON
    )
    set(PANGU_PROJECT_OWNER_SOURCE "${source}")
    file(REAL_PATH "${CMAKE_BINARY_DIR}" graphRoot)
    if(PANGU_PROJECT_CONSUMER)
        set(PANGU_PROJECT_OWNER_BUILD "${graphRoot}")
    else()
        _pangu_claim_project_root("${buildRoot}" "${source}")
        get_property(kind GLOBAL PROPERTY PANGU_LAYOUT_KIND)
        set(PANGU_PROJECT_OWNER_BUILD "${buildRoot}/${kind}/${PANGU_LINK_MODE}/${CMAKE_BUILD_TYPE}")
        _pangu_claim_config_root("${PANGU_PROJECT_OWNER_BUILD}" EmbeddedProject "${source}")
        _pangu_claim_project_root("${PANGU_PROJECT_OWNER_BUILD}" "${graphRoot}")
    endif()
    set(PANGU_PROJECT_NAME "${arg_NAME}")
    set(PANGU_SOURCE_OWNER project)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}/Bin")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}/Lib")
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${PANGU_PROJECT_OWNER_BUILD}/Lib")
    add_subdirectory("${arg_ENTRY_DIR}" "${PANGU_PROJECT_OWNER_BUILD}/Targets")
    _pangu_configure_owned_targets("${PANGU_PROJECT_OWNER_BUILD}/Targets" project)
endfunction()

function(_pangu_claim_project_root root source)
    file(MAKE_DIRECTORY "${root}")
    file(LOCK "${root}/.pangu-owner.lock" GUARD FUNCTION TIMEOUT 30)
    set(marker "${root}/.pangu-owner")
    if(EXISTS "${marker}")
        file(READ "${marker}" existing)
        if(existing STREQUAL source)
            return()
        endif()
        message(FATAL_ERROR "Project output owner conflict: '${existing}' and '${source}' at '${root}'")
    endif()
    file(WRITE "${marker}.tmp" "${source}")
    file(RENAME "${marker}.tmp" "${marker}")
endfunction()
