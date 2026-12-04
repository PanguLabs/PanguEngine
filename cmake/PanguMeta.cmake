include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguMetaTool.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildLayout.cmake")

# JSON SET 的值必须是 JSON 原语；路径中的引号、反斜线和控制字符均不直接拼接。
function(_pangu_meta_quote output value)
    string(
        REPLACE "\\"
        "\\\\"
        value
        "${value}"
    )
    string(
        REPLACE "\""
        "\\\""
        value
        "${value}"
    )
    set(hex 0123456789abcdef)
    foreach(code RANGE 1 31)
        string(ASCII ${code} character)
        math(EXPR hi "${code}/16")
        math(EXPR lo "${code}%16")
        string(SUBSTRING "${hex}" ${hi} 1 hi)
        string(SUBSTRING "${hex}" ${lo} 1 lo)
        string(
            REPLACE "${character}"
            "\\u00${hi}${lo}"
            value
            "${value}"
        )
    endforeach()
    set(${output} "\"${value}\"" PARENT_SCOPE)
endfunction()

function(_pangu_meta_target target)
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "invalid_request: unknown Meta target '${target}'")
    endif()
    get_target_property(alias "${target}" ALIASED_TARGET)
    get_target_property(imported "${target}" IMPORTED)
    if(alias OR imported)
        message(FATAL_ERROR "invalid_request: Meta requires an actual local target '${target}'")
    endif()
    get_target_property(owner "${target}" PANGU_SOURCE_OWNER)
    if(NOT owner)
        if(PANGU_SOURCE_OWNER)
            set(owner "${PANGU_SOURCE_OWNER}")
        else()
            set(owner project)
        endif()
        set_property(
            TARGET
                "${target}"
            PROPERTY
                PANGU_SOURCE_OWNER
                    "${owner}"
        )
    endif()
    pangu_owned_build_root(root "${owner}")
    get_property(targets GLOBAL PROPERTY PANGU_META_TARGETS)
    if(NOT target IN_LIST targets)
        set_property(
            GLOBAL
            APPEND
            PROPERTY
                PANGU_META_TARGETS
                    "${target}"
        )
    endif()
endfunction()

function(_pangu_meta_emit mode)
    if(NOT mode MATCHES "^(typed_access|description|both|check)$")
        message(FATAL_ERROR "invalid_request: unknown Meta EMIT '${mode}'")
    endif()
    set(typed false)
    set(description false)
    if(mode MATCHES "^(typed_access|both)$")
        set(typed true)
    endif()
    if(mode MATCHES "^(description|both)$")
        set(description true)
    endif()
    set(typed "${typed}" PARENT_SCOPE)
    set(description "${description}" PARENT_SCOPE)
endfunction()

function(pangu_meta_headers)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TARGET;ROOT;PREFIX;VISIBILITY;EMIT" "HEADERS")
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT arg_ROOT
        OR NOT arg_HEADERS
        OR NOT arg_VISIBILITY
            MATCHES
            "^(public|private)$"
    )
        message(FATAL_ERROR "invalid_request: pangu_meta_headers requires TARGET ROOT VISIBILITY EMIT HEADERS")
    endif()
    _pangu_meta_target("${arg_TARGET}")
    _pangu_meta_emit("${arg_EMIT}")
    file(REAL_PATH "${arg_ROOT}" root BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    if(IS_ABSOLUTE "${arg_PREFIX}" OR arg_PREFIX MATCHES "(^|[/\\\\])\\.\\.([/\\\\]|$)")
        message(FATAL_ERROR "invalid_request: Meta PREFIX must remain relative")
    endif()
    get_target_property(inputs "${arg_TARGET}" PANGU_META_INPUTS)
    if(NOT inputs)
        set(inputs "[]")
    endif()
    foreach(header IN LISTS arg_HEADERS)
        file(REAL_PATH "${header}" path BASE_DIRECTORY "${root}")
        cmake_path(
            IS_PREFIX
            root
            "${path}"
            NORMALIZE
            within
        )
        if(NOT within OR NOT EXISTS "${path}" OR IS_DIRECTORY "${path}")
            message(FATAL_ERROR "invalid_request: Meta header must exist beneath ROOT: ${header}")
        endif()
        set(entry "{}")
        foreach(key IN ITEMS path root prefix visibility)
            if(key STREQUAL "prefix")
                set(value "${arg_PREFIX}")
            elseif(key STREQUAL "visibility")
                set(value "${arg_VISIBILITY}")
            else()
                set(value "${${key}}")
            endif()
            _pangu_meta_quote(value "${value}")
            string(
                JSON entry
                SET "${entry}"
                "${key}"
                "${value}"
            )
        endforeach()
        string(
            JSON entry
            SET "${entry}"
            typed_access
            "${typed}"
        )
        string(
            JSON entry
            SET "${entry}"
            description
            "${description}"
        )
        string(JSON count LENGTH "${inputs}")
        string(
            JSON inputs
            SET "${inputs}"
            ${count}
            "${entry}"
        )
        target_sources("${arg_TARGET}" PRIVATE "${path}")
    endforeach()
    set_property(
        TARGET
            "${arg_TARGET}"
        PROPERTY
            PANGU_META_INPUTS
                "${inputs}"
    )
endfunction()

function(pangu_meta_consume)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TARGET;MODULE;EMIT;SCOPE" "HEADERS")
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT arg_MODULE
        OR NOT arg_HEADERS
        OR arg_EMIT
            STREQUAL
            "check"
    )
        message(FATAL_ERROR "invalid_request: pangu_meta_consume requires TARGET MODULE EMIT HEADERS")
    endif()
    _pangu_meta_target("${arg_TARGET}")
    _pangu_meta_emit("${arg_EMIT}")
    if(NOT arg_SCOPE)
        set(arg_SCOPE PRIVATE)
    endif()
    if(NOT arg_SCOPE MATCHES "^(PRIVATE|PUBLIC|INTERFACE)$")
        message(FATAL_ERROR "invalid_request: Meta consume SCOPE must be PRIVATE, PUBLIC or INTERFACE")
    endif()
    get_target_property(type "${arg_TARGET}" TYPE)
    if(type STREQUAL "INTERFACE_LIBRARY" AND NOT arg_SCOPE STREQUAL "INTERFACE")
        message(FATAL_ERROR "invalid_request: INTERFACE library ${arg_TARGET} requires SCOPE INTERFACE")
    endif()
    get_property(count GLOBAL PROPERTY PANGU_META_CONSUMPTION_COUNT)
    if(NOT count)
        set(count 0)
    endif()
    foreach(
        key
        IN
        ITEMS
            TARGET
            MODULE
            HEADERS
            EMIT
            SCOPE
    )
        set_property(
            GLOBAL
            PROPERTY
                "PANGU_META_CONSUMPTION_${count}_${key}"
                    "${arg_${key}}"
        )
    endforeach()
    math(EXPR count "${count}+1")
    set_property(
        GLOBAL
        PROPERTY
            PANGU_META_CONSUMPTION_COUNT
                "${count}"
    )
endfunction()

function(pangu_meta_module)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TARGET;ID;ID_HEADER;QUERY;HEADER" "")
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT arg_ID
        OR NOT arg_ID_HEADER
        OR NOT arg_QUERY
        OR NOT arg_HEADER
    )
        message(FATAL_ERROR "invalid_request: pangu_meta_module requires TARGET ID ID_HEADER QUERY HEADER")
    endif()
    _pangu_meta_target("${arg_TARGET}")
    get_target_property(kind "${arg_TARGET}" TYPE)
    if(NOT kind MATCHES "^(STATIC_LIBRARY|SHARED_LIBRARY)$")
        message(FATAL_ERROR "invalid_request: Meta module must be an actual STATIC or SHARED library")
    endif()
    if(DEFINED PANGU_PLUGIN_ID)
        get_target_property(moduleSource "${arg_TARGET}" SOURCE_DIR)
        file(REAL_PATH "${PANGU_PLUGIN_SOURCE}" pluginReal)
        file(REAL_PATH "${moduleSource}" moduleReal)
        cmake_path(
            IS_PREFIX
            pluginReal
            "${moduleReal}"
            owned
        )
        if(NOT owned)
            message(
                FATAL_ERROR
                "Plugin ${PANGU_PLUGIN_ID} at ${PANGU_PLUGIN_SOURCE} cannot register ${arg_TARGET} from ${moduleSource}"
            )
        endif()
        get_target_property(logicalName "${arg_TARGET}" PANGU_MODULE_NAME)
        if(logicalName STREQUAL "logicalName-NOTFOUND")
            set(logicalName "${arg_TARGET}")
        endif()
        get_property(previous GLOBAL PROPERTY "PANGU_PLUGIN_MODULE:${PANGU_PLUGIN_ID}:${logicalName}")
        if(DEFINED previous)
            message(FATAL_ERROR "Duplicate module ${logicalName} in ${PANGU_PLUGIN_ID}: ${previous} and ${arg_TARGET}")
        endif()
        set_property(
            GLOBAL
            PROPERTY
                "PANGU_PLUGIN_MODULE:${PANGU_PLUGIN_ID}:${logicalName}"
                    "${arg_TARGET}"
        )
        set_property(
            TARGET
                "${arg_TARGET}"
            PROPERTY
                PANGU_PLUGIN_ID
                    "${PANGU_PLUGIN_ID}"
        )
    endif()
    get_target_property(existing "${arg_TARGET}" PANGU_META_MODULE_BINDING)
    if(existing)
        message(FATAL_ERROR "duplicate_owner: Meta module already registered: ${arg_TARGET}")
    endif()
    get_target_property(export "${arg_TARGET}" PANGU_EXPORT_MACRO)
    if(NOT export)
        set(export "")
    endif()
    set(binding "{}")
    foreach(pair IN ITEMS "id_symbol;ID" "identity_header;ID_HEADER" "query_symbol;QUERY" "query_header;HEADER")
        list(GET pair 0 key)
        list(GET pair 1 argument)
        _pangu_meta_quote(value "${arg_${argument}}")
        string(
            JSON binding
            SET "${binding}"
            "${key}"
            "${value}"
        )
    endforeach()
    _pangu_meta_quote(value "${export}")
    string(
        JSON binding
        SET "${binding}"
        export_macro
        "${value}"
    )
    set_property(
        TARGET
            "${arg_TARGET}"
        PROPERTY
            PANGU_META_MODULE_BINDING
                "${binding}"
    )
endfunction()

function(pangu_meta_host_catalog)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TARGET" "MODULES")
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "invalid_request: pangu_meta_host_catalog requires TARGET MODULES")
    endif()
    _pangu_meta_target("${arg_TARGET}")
    get_target_property(kind "${arg_TARGET}" TYPE)
    get_target_property(existing "${arg_TARGET}" PANGU_META_HAS_CATALOG)
    if(existing OR NOT kind MATCHES "^(EXECUTABLE|SHARED_LIBRARY)$")
        message(FATAL_ERROR "invalid_request: Catalog requires one actual Host and one registration")
    endif()
    set_property(
        TARGET
            "${arg_TARGET}"
        PROPERTY
            PANGU_META_CATALOG
                "${arg_MODULES}"
    )
    set_property(
        TARGET
            "${arg_TARGET}"
        PROPERTY
            PANGU_META_HAS_CATALOG
                ON
    )
endfunction()

# 能力按真实 Module 和登记头持久化。只遍历当前图中的所有者，未启用插件的状态保留在原处。
function(_pangu_meta_apply_engine_requests)
    set(requests "${PANGU_ENGINE_META_REQUESTS}")
    if(NOT DEFINED PANGU_ENGINE_META_REQUESTS)
        set(requests "[]")
    endif()
    string(JSON type TYPE "${requests}")
    if(NOT type STREQUAL "ARRAY")
        message(FATAL_ERROR "invalid_request: Engine metaRequests must be an array")
    endif()
    set(targets)
    get_property(metaTargets GLOBAL PROPERTY PANGU_META_TARGETS)
    foreach(target IN LISTS metaTargets)
        get_property(binding TARGET "${target}" PROPERTY PANGU_META_MODULE_BINDING)
        get_property(id TARGET "${target}" PROPERTY PANGU_PLUGIN_ID)
        if(binding AND (target IN_LIST engineModuleTargets OR id IN_LIST enginePlugins))
            list(APPEND targets "${target}")
        endif()
    endforeach()
    string(JSON count LENGTH "${requests}")
    set(index 0)
    while(index LESS count)
        foreach(key IN ITEMS owner header emit)
            string(JSON ${key} GET "${requests}" ${index} ${key})
        endforeach()
        if(NOT owner IN_LIST targets OR NOT emit MATCHES "^(typed_access|description|both)$")
            message(FATAL_ERROR "invalid_request: invalid Engine Meta owner '${owner}' or EMIT '${emit}'")
        endif()
        set("matched_${index}" OFF)
        list(APPEND "requests_${owner}" "${index}")
        math(EXPR index "${index}+1")
    endwhile()
    foreach(target IN LISTS targets)
        set(root "${CMAKE_BINARY_DIR}/Generated/Engine")
        set(relative "Meta/${target}.json")
        set(stateFile "${root}/Published/${relative}")
        set(previous "{}")
        if(EXISTS "${stateFile}")
            file(READ "${stateFile}" previous)
        endif()
        set(current "{}")
        set(publicHeaders)
        get_property(inputs TARGET "${target}" PROPERTY PANGU_META_INPUTS)
        get_target_property(source "${target}" SOURCE_DIR)
        file(REAL_PATH "${source}" source)
        string(JSON length LENGTH "${inputs}")
        set(i 0)
        while(i LESS length)
            string(JSON visibility GET "${inputs}" ${i} visibility)
            if(visibility STREQUAL "public")
                string(JSON path GET "${inputs}" ${i} path)
                file(RELATIVE_PATH header "${source}" "${path}")
                list(APPEND publicHeaders "${header}")
                string(JSON capabilities ERROR_VARIABLE missing GET "${previous}" "${header}")
                if(missing)
                    set(capabilities "{}")
                endif()
                foreach(index IN LISTS requests_${target})
                    string(JSON requested GET "${requests}" ${index} header)
                    if(requested STREQUAL header)
                        set("matched_${index}" ON)
                        string(JSON emit GET "${requests}" ${index} emit)
                        foreach(mode IN ITEMS typed_access description)
                            if(emit STREQUAL mode OR emit STREQUAL "both")
                                string(JSON capabilities SET "${capabilities}" "${mode}" true)
                            endif()
                        endforeach()
                    endif()
                endforeach()
                string(JSON size LENGTH "${capabilities}")
                if(size GREATER 0)
                    string(JSON current SET "${current}" "${header}" "${capabilities}")
                    foreach(mode IN ITEMS typed_access description)
                        string(JSON enabled ERROR_VARIABLE missing GET "${capabilities}" "${mode}")
                        if(NOT missing AND enabled)
                            string(JSON inputs SET "${inputs}" ${i} "${mode}" true)
                        endif()
                    endforeach()
                endif()
            endif()
            math(EXPR i "${i}+1")
        endwhile()
        foreach(index IN LISTS requests_${target})
            if(NOT matched_${index})
                string(JSON header GET "${requests}" ${index} header)
                message(FATAL_ERROR "unregistered_input: '${header}' is not a registered public header of ${target}")
            endif()
        endforeach()
        set_property(TARGET "${target}" PROPERTY PANGU_META_PUBLIC_HEADERS "${publicHeaders}")
        set_property(TARGET "${target}" PROPERTY PANGU_META_INPUTS "${inputs}")
        set_property(GLOBAL APPEND PROPERTY PANGU_ENGINE_META_EXPORT_FILES "${relative}")
        file(GENERATE OUTPUT "${root}/Candidate/${relative}" CONTENT "${current}\n")
    endforeach()
endfunction()

function(_pangu_meta_finalize)
    get_property(targets GLOBAL PROPERTY PANGU_META_TARGETS)
    if(NOT targets)
        return()
    endif()
    if(NOT CMAKE_GENERATOR STREQUAL "Ninja" OR CMAKE_CONFIGURATION_TYPES OR NOT CMAKE_BUILD_TYPE)
        message(FATAL_ERROR "invalid_context: Meta requires Ninja single-config with CMAKE_BUILD_TYPE")
    endif()
    set(ownership "[]")
    set(engineOwnership "[]")
    get_property(perTarget GLOBAL PROPERTY PANGU_LAYOUT_PER_TARGET)
    set(ownedPaths)
    # 先按真实路径合并重复登记；跨目标永远不能取得同一头所有权。
    foreach(target IN LISTS targets)
        get_target_property(inputs "${target}" PANGU_META_INPUTS)
        set(merged "[]")
        set(paths)
        if(inputs)
            string(JSON count LENGTH "${inputs}")
            math(EXPR last "${count}-1")
            foreach(i RANGE 0 ${last})
                string(JSON entry GET "${inputs}" ${i})
                string(JSON path GET "${entry}" path)
                set(identity "${path}")
                if(CMAKE_HOST_WIN32)
                    string(TOLOWER "${identity}" identity)
                endif()
                list(FIND paths "${identity}" previous)
                if(previous GREATER_EQUAL 0)
                    string(JSON old GET "${merged}" ${previous})
                    foreach(key IN ITEMS root prefix visibility)
                        string(JSON a GET "${old}" ${key})
                        string(JSON b GET "${entry}" ${key})
                        if(NOT a STREQUAL b)
                            message(FATAL_ERROR "output_collision: conflicting registration for ${path}")
                        endif()
                    endforeach()
                    foreach(key IN ITEMS typed_access description)
                        string(JSON enabled GET "${old}" ${key})
                        if(enabled)
                            string(
                                JSON entry
                                SET "${entry}"
                                ${key}
                                true
                            )
                        endif()
                    endforeach()
                    string(
                        JSON merged
                        SET "${merged}"
                        ${previous}
                        "${entry}"
                    )
                else()
                    if(identity IN_LIST ownedPaths)
                        message(FATAL_ERROR "duplicate_owner: ${path}")
                    endif()
                    list(APPEND paths "${identity}")
                    list(APPEND ownedPaths "${identity}")
                    string(JSON count LENGTH "${merged}")
                    string(
                        JSON merged
                        SET "${merged}"
                        ${count}
                        "${entry}"
                    )
                    _pangu_meta_quote(pathValue "${path}")
                    _pangu_meta_quote(targetValue "${target}")
                    string(JSON count LENGTH "${ownership}")
                    if(perTarget)
                        get_target_property(owner "${target}" PANGU_SOURCE_OWNER)
                        if(owner STREQUAL "engine")
                            string(JSON index LENGTH "${engineOwnership}")
                            string(
                                JSON engineOwnership
                                SET "${engineOwnership}"
                                ${index}
                                "{\"path\":${pathValue},\"target\":${targetValue}}"
                            )
                        endif()
                    endif()
                    string(
                        JSON ownership
                        SET "${ownership}"
                        ${count}
                        "{\"path\":${pathValue},\"target\":${targetValue}}"
                    )
                endif()
            endforeach()
        endif()
        set_property(
            TARGET
                "${target}"
            PROPERTY
                PANGU_META_INPUTS
                    "${merged}"
        )
    endforeach()
    if(engineExport)
        _pangu_meta_apply_engine_requests()
    endif()
    get_property(projectConsumer GLOBAL PROPERTY PANGU_PROJECT_CONSUMER)
    set(pendingRequests)
    set(importedOwners)
    get_property(count GLOBAL PROPERTY PANGU_META_CONSUMPTION_COUNT)
    if(count)
        math(EXPR last "${count}-1")
        foreach(i RANGE 0 ${last})
            get_property(consumerTarget GLOBAL PROPERTY "PANGU_META_CONSUMPTION_${i}_TARGET")
            get_property(ownerModule GLOBAL PROPERTY "PANGU_META_CONSUMPTION_${i}_MODULE")
            get_property(consumerHeaders GLOBAL PROPERTY "PANGU_META_CONSUMPTION_${i}_HEADERS")
            get_property(consumerEmit GLOBAL PROPERTY "PANGU_META_CONSUMPTION_${i}_EMIT")
            get_property(consumerScope GLOBAL PROPERTY "PANGU_META_CONSUMPTION_${i}_SCOPE")
            if(NOT TARGET "${ownerModule}")
                message(FATAL_ERROR "unregistered_input: unknown owner '${ownerModule}'")
            endif()
            get_target_property(actualOwner "${ownerModule}" ALIASED_TARGET)
            if(actualOwner)
                set(ownerModule "${actualOwner}")
            endif()
            get_target_property(inputs "${ownerModule}" PANGU_META_INPUTS)
            get_target_property(source "${ownerModule}" SOURCE_DIR)
            get_target_property(imported "${ownerModule}" IMPORTED)
            if(imported)
                list(APPEND importedOwners "${ownerModule}")
                get_target_property(source "${ownerModule}" PANGU_SHARED_SOURCE_DIR)
            endif()
            if(NOT inputs)
                message(FATAL_ERROR "unregistered_input: owner has no registered headers '${ownerModule}'")
            endif()
            _pangu_meta_emit("${consumerEmit}")
            foreach(header IN LISTS consumerHeaders)
                file(REAL_PATH "${header}" path BASE_DIRECTORY "${source}")
                string(JSON length LENGTH "${inputs}")
                set(found OFF)
                if(length GREATER 0)
                    math(EXPR end "${length}-1")
                    foreach(j RANGE 0 ${end})
                        string(
                            JSON registered
                            GET "${inputs}"
                            ${j}
                            path
                        )
                        if(registered STREQUAL path)
                            string(
                                JSON visibility
                                GET "${inputs}"
                                ${j}
                                visibility
                            )
                            if(NOT visibility STREQUAL "public")
                                message(FATAL_ERROR "unregistered_input: cannot consume private header '${path}'")
                            endif()
                            if(imported)
                                string(
                                    JSON hasTyped
                                    GET "${inputs}"
                                    ${j}
                                    typed_access
                                )
                                string(
                                    JSON hasDescription
                                    GET "${inputs}"
                                    ${j}
                                    description
                                )
                                if(projectConsumer)
                                    file(RELATIVE_PATH relative "${source}" "${path}")
                                    _pangu_meta_quote(quotedHeader "${relative}")
                                    _pangu_meta_quote(quotedOwner "${ownerModule}")
                                    set_property(GLOBAL APPEND PROPERTY PANGU_PROJECT_META_REQUESTS
                                        "{\"owner\":${quotedOwner},\"header\":${quotedHeader},\"emit\":\"${consumerEmit}\"}")
                                endif()
                                if((typed AND NOT hasTyped) OR (description AND NOT hasDescription))
                                    if(NOT projectConsumer)
                                        message(FATAL_ERROR "Shared Editor producer must generate requested Meta data for '${path}'")
                                    endif()
                                    file(RELATIVE_PATH relative "${source}" "${path}")
                                    _pangu_meta_quote(quotedHeader "${relative}")
                                    _pangu_meta_quote(quotedOwner "${ownerModule}")
                                    list(APPEND pendingRequests "{\"owner\":${quotedOwner},\"header\":${quotedHeader},\"emit\":\"${consumerEmit}\"}")
                                endif()
                            endif()
                            if(typed)
                                string(
                                    JSON inputs
                                    SET "${inputs}"
                                    ${j}
                                    typed_access
                                    true
                                )
                            endif()
                            if(description)
                                string(
                                    JSON inputs
                                    SET "${inputs}"
                                    ${j}
                                    description
                                    true
                                )
                            endif()
                            set(found ON)
                        endif()
                    endforeach()
                endif()
                if(NOT found)
                    message(FATAL_ERROR "unregistered_input: header not registered by ${ownerModule}: ${path}")
                endif()
            endforeach()
            set_property(
                TARGET
                    "${ownerModule}"
                PROPERTY
                    PANGU_META_INPUTS
                        "${inputs}"
            )
            if(NOT TARGET "PanguMetaUsage_${ownerModule}")
                add_library("PanguMetaUsage_${ownerModule}" INTERFACE)
            endif()
            target_link_libraries(
                "${consumerTarget}"
                ${consumerScope}
                "PanguMetaUsage_${ownerModule}"
            )
        endforeach()
    endif()
    if(projectConsumer AND importedOwners)
        _pangu_refresh_imported_meta("${importedOwners}" "${pendingRequests}")
    endif()
    foreach(target IN LISTS targets)
        get_target_property(catalog "${target}" PANGU_META_CATALOG)
        if(NOT catalog)
            set(catalog)
        endif()
        foreach(module IN LISTS catalog)
            if(NOT TARGET "${module}")
                message(FATAL_ERROR "unregistered_input: unknown catalog module '${module}'")
            endif()
            get_target_property(binding "${module}" PANGU_META_MODULE_BINDING)
            if(NOT binding)
                message(FATAL_ERROR "unregistered_input: catalog module lacks binding '${module}'")
            endif()
        endforeach()
        get_target_property(hasCatalog "${target}" PANGU_META_HAS_CATALOG)
        get_target_property(binding "${target}" PANGU_META_MODULE_BINDING)
        if(hasCatalog AND binding)
            message(FATAL_ERROR "invalid_request: Catalog Host cannot also be a registered Module")
        endif()
        get_target_property(owner "${target}" PANGU_SOURCE_OWNER)
        if(perTarget AND owner STREQUAL "engine")
            _pangu_meta_generate_target("${target}" "${engineOwnership}")
        else()
            _pangu_meta_generate_target("${target}" "${ownership}")
        endif()
    endforeach()
endfunction()

function(_pangu_meta_generate_target target ownership)
    get_target_property(owner "${target}" PANGU_SOURCE_OWNER)
    get_target_property(build "${target}" PANGU_LAYOUT_PROJECT_BUILD)
    if(NOT build)
        pangu_owned_build_root(build "${owner}")
    endif()
    set(root "${build}/Generated/PanguMeta/${CMAKE_BUILD_TYPE}/${target}")
    get_target_property(inputs "${target}" PANGU_META_INPUTS)
    string(JSON count LENGTH "${inputs}")
    set(hasDescription 0)
    set(outputs "[]")
    set(files)
    set(headers)
    set(publicRoots)
    set(publicHeaders)
    set(publicGeneratedDir)
    set(inputRoots)
    if(count GREATER 0)
        math(EXPR last "${count}-1")
        foreach(i RANGE 0 ${last})
            string(
                JSON inputPath
                GET "${inputs}"
                ${i}
                path
            )
            string(
                JSON inputRoot
                GET "${inputs}"
                ${i}
                root
            )
            string(
                JSON inputPrefix
                GET "${inputs}"
                ${i}
                prefix
            )
            string(
                JSON inputVisibility
                GET "${inputs}"
                ${i}
                visibility
            )
            string(
                JSON inputTypedAccess
                GET "${inputs}"
                ${i}
                typed_access
            )
            string(
                JSON inputDescription
                GET "${inputs}"
                ${i}
                description
            )
            list(APPEND headers "${inputPath}")
            list(APPEND inputRoots "${inputRoot}")
            if(inputVisibility STREQUAL "public")
                list(APPEND publicRoots "${inputRoot}")
                list(APPEND publicHeaders "${inputPath}")
            endif()
            if(NOT inputTypedAccess AND NOT inputDescription)
                continue()
            endif()
            file(
                RELATIVE_PATH
                relative
                "${inputRoot}"
                "${inputPath}"
            )
            string(
                REGEX REPLACE "\\.[^. /]+$"
                ""
                relative
                "${relative}"
            )
            if(inputPrefix)
                set(relative "${inputPrefix}/${relative}")
            endif()
            if(relative MATCHES "^(ModuleMeta|ModuleQuery|StaticModuleCatalog|MetaContext)$")
                message(FATAL_ERROR "output_collision: header occupies reserved Meta slot: ${relative}")
            endif()
            set(visibility Private)
            if(inputVisibility STREQUAL "public")
                set(visibility Public)
                set(publicGeneratedDir "${root}/Public")
                # 冷构建的 imported target 在首次编译前就会校验公开头目录。
                file(MAKE_DIRECTORY "${publicGeneratedDir}")
            endif()
            list(APPEND files "${visibility}/${relative}.gen.h")
            if(inputDescription)
                list(APPEND files "Private/${relative}.gen.cpp")
                set(hasDescription 1)
            endif()
        endforeach()
    endif()
    get_target_property(kind "${target}" TYPE)
    if(NOT kind STREQUAL "INTERFACE_LIBRARY")
        target_compile_definitions("${target}" PRIVATE "PG_META_HAS_DESCRIPTION=${hasDescription}")
    endif()
    if(hasDescription)
        list(
            APPEND files
            Private/ModuleMeta.gen.h
            Private/ModuleMeta.gen.cpp
        )
    endif()
    get_target_property(binding "${target}" PANGU_META_MODULE_BINDING)
    get_target_property(hasCatalog "${target}" PANGU_META_HAS_CATALOG)
    if(hasCatalog AND count GREATER 0)
        message(FATAL_ERROR "invalid_request: Catalog Host cannot also own Meta headers")
    endif()
    if(hasCatalog AND NOT PANGU_LINK_MODE STREQUAL "Monolithic")
        return()
    endif()
    set(taskKind scan)
    set(catalog "[]")
    if(binding AND kind STREQUAL "SHARED_LIBRARY")
        list(APPEND files Private/ModuleQuery.gen.cpp)
        if(count EQUAL 0)
            set(taskKind query)
        endif()
    elseif(hasCatalog AND PANGU_LINK_MODE STREQUAL "Monolithic")
        if(count GREATER 0 OR binding)
            message(FATAL_ERROR "invalid_request: catalog host cannot also own a Module scan/query batch")
        endif()
        set(taskKind catalog)
        list(APPEND files Private/StaticModuleCatalog.gen.cpp)
        get_target_property(modules "${target}" PANGU_META_CATALOG)
        foreach(module IN LISTS modules)
            get_target_property(moduleBinding "${module}" PANGU_META_MODULE_BINDING)
            set(entry "{}")
            _pangu_meta_quote(value "${module}")
            string(
                JSON entry
                SET "${entry}"
                target
                "${value}"
            )
            foreach(key IN ITEMS query_symbol query_header)
                string(JSON value GET "${moduleBinding}" "${key}")
                _pangu_meta_quote(value "${value}")
                string(
                    JSON entry
                    SET "${entry}"
                    "${key}"
                    "${value}"
                )
            endforeach()
            string(JSON length LENGTH "${catalog}")
            string(
                JSON catalog
                SET "${catalog}"
                ${length}
                "${entry}"
            )
            target_link_libraries("${target}" PRIVATE "${module}")
            if(TARGET "PanguMetaUsage_${module}")
                # Query 头可包含 Module 的公开生成头；Catalog 编译共享同一组使用要求。
                target_link_libraries("${target}" PRIVATE "PanguMetaUsage_${module}")
            endif()
        endforeach()
    endif()
    if(count EQUAL 0 AND NOT files AND NOT EXISTS "${root}/Meta.outputs.json")
        return()
    endif()
    if(NOT binding AND NOT taskKind STREQUAL "catalog")
        message(FATAL_ERROR "unregistered_input: Meta input owner lacks module binding '${target}'")
    endif()
    if(NOT binding)
        set(binding "{}")
    endif()
    if(NOT taskKind STREQUAL "scan")
        set(ownership "[]")
    endif()
    pangu_prepare_meta_tool(tool)
    set(absoluteFiles)
    set(seen)
    foreach(relative IN LISTS files)
        set(identity "${relative}")
        if(CMAKE_HOST_WIN32)
            string(TOLOWER "${identity}" identity)
        endif()
        if(identity IN_LIST seen)
            message(FATAL_ERROR "output_collision: ${target}/${relative}")
        endif()
        list(APPEND seen "${identity}")
        _pangu_meta_quote(value "${relative}")
        string(JSON length LENGTH "${outputs}")
        string(
            JSON outputs
            SET "${outputs}"
            ${length}
            "${value}"
        )
        list(APPEND absoluteFiles "${root}/${relative}")
    endforeach()
    set(contextSource "${root}/Private/MetaContext.cpp")
    if(taskKind STREQUAL "scan")
        file(CONFIGURE OUTPUT "${contextSource}" CONTENT "// 独立编译上下文；不包含生成头。\n" @ONLY)
        set_source_files_properties(
            "${contextSource}"
            TARGET_DIRECTORY
                "${target}"
            PROPERTIES
                CXX_SCAN_FOR_MODULES
                    OFF
                SKIP_PRECOMPILE_HEADERS
                    ON
        )
        set_property(
            TARGET
                "${target}"
            PROPERTY
                EXPORT_COMPILE_COMMANDS
                    ON
        )
        target_sources("${target}" PRIVATE "${contextSource}")
    endif()
    target_sources("${target}" PRIVATE ${absoluteFiles})
    list(REMOVE_DUPLICATES inputRoots)
    target_include_directories(
        "${target}"
        PRIVATE
            ${inputRoots}
            "${root}/Public"
            "${root}/Private"
    )
    if(taskKind STREQUAL "scan")
        target_compile_options("${target}" PRIVATE -Wno-unknown-attributes)
    endif()
    if(NOT TARGET "PanguMetaUsage_${target}")
        add_library("PanguMetaUsage_${target}" INTERFACE)
    endif()
    list(REMOVE_DUPLICATES publicRoots)
    target_sources("PanguMetaUsage_${target}" INTERFACE ${publicHeaders})
    target_include_directories(
        "PanguMetaUsage_${target}"
        INTERFACE
            ${publicRoots}
            ${publicGeneratedDir}
            "${build}/Generated/Export"
    )
    target_compile_options("PanguMetaUsage_${target}" INTERFACE -Wno-unknown-attributes)
    set(request "{\"version\":1,\"kind\":\"${taskKind}\",\"catalog\":${catalog}}")
    get_filename_component(engineSource "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." ABSOLUTE)
    foreach(key IN ITEMS engine_source engine_build project_source project_build)
        string(TOUPPER "${key}" propertyKey)
        get_target_property(value "${target}" "PANGU_LAYOUT_${propertyKey}")
        if(NOT value)
            if(perTarget AND owner STREQUAL "engine")
                string(
                    REPLACE "PROJECT_"
                    "ENGINE_"
                    propertyKey
                    "${propertyKey}"
                )
            endif()
            get_property(value GLOBAL PROPERTY "PANGU_LAYOUT_${propertyKey}")
        endif()
        if(NOT value)
            if(key STREQUAL "engine_source")
                set(value "${engineSource}")
            elseif(key STREQUAL "project_source")
                set(value "${CMAKE_SOURCE_DIR}")
            else()
                set(value "${CMAKE_BINARY_DIR}")
            endif()
        endif()
        _pangu_meta_quote(value "${value}")
        string(
            JSON request
            SET "${request}"
            "${key}"
            "${value}"
        )
    endforeach()
    foreach(pair IN ITEMS "target;${target}" "owner;${owner}" "config;${CMAKE_BUILD_TYPE}" "output_root;${root}")
        list(GET pair 0 key)
        list(GET pair 1 value)
        _pangu_meta_quote(value "${value}")
        string(
            JSON request
            SET "${request}"
            "${key}"
            "${value}"
        )
    endforeach()
    get_property(resource GLOBAL PROPERTY PANGU_META_RESOURCE_DIR)
    set(context "{}")
    set(contextDependency)
    if(taskKind STREQUAL "scan")
        set(contextDependency "${CMAKE_BINARY_DIR}/compile_commands.json")
        foreach(
            pair
            IN
            ITEMS
                "database;${CMAKE_BINARY_DIR}/compile_commands.json"
                "source;${contextSource}"
                "resource_dir;${resource}"
        )
            list(GET pair 0 key)
            list(GET pair 1 value)
            _pangu_meta_quote(value "${value}")
            string(
                JSON context
                SET "${context}"
                "${key}"
                "${value}"
            )
        endforeach()
        string(
            JSON context
            SET "${context}"
            object
            "\"\""
        )
    endif()
    foreach(
        pair
        IN
        ITEMS
            "headers;inputs"
            "outputs;outputs"
            "ownership;ownership"
            "module;binding"
            "context;context"
    )
        list(GET pair 0 key)
        list(GET pair 1 variable)
        string(
            JSON request
            SET "${request}"
            "${key}"
            "${${variable}}"
        )
    endforeach()
    set(requestFile "${root}/Meta.request.json")
    file(CONFIGURE OUTPUT "${requestFile}" CONTENT "${request}\n" @ONLY)
    add_custom_command(
        OUTPUT
            "${root}/Meta.stamp"
        BYPRODUCTS
            ${absoluteFiles}
            "${root}/Meta.outputs.json"
        COMMAND
            "${tool}" generate --request "${requestFile}"
        DEPENDS
            "${tool}"
            "${requestFile}"
            ${headers}
            ${contextDependency}
        DEPFILE "${root}/Meta.d"
        COMMENT "PanguMetaTool generate ${target}"
        VERBATIM
    )
    add_custom_target("PanguMetaGenerate_${target}" DEPENDS "${root}/Meta.stamp")
    add_dependencies("PanguMetaGenerate_${target}" PanguMetaToolHost)
    add_dependencies("${target}" "PanguMetaGenerate_${target}")
    add_dependencies("PanguMetaUsage_${target}" "PanguMetaGenerate_${target}")
endfunction()

cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _pangu_meta_finalize)
