include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildTool.cmake")

function(pangu_resolve_engine_modules output)
    set(targets)
    foreach(request IN LISTS ARGN)
        if(NOT request MATCHES "^([^/]+)/([^/]+)$")
            message(FATAL_ERROR "Unknown requested Engine plugin module: ${request}")
        endif()
        get_property(target GLOBAL PROPERTY "PANGU_PLUGIN_MODULE:${CMAKE_MATCH_1}:${CMAKE_MATCH_2}")
        if(NOT target OR NOT CMAKE_MATCH_1 IN_LIST enginePlugins)
            message(FATAL_ERROR "Unknown requested Engine plugin module: ${request}")
        endif()
        list(APPEND targets "${target}")
    endforeach()
    set("${output}" "${targets}" PARENT_SCOPE)
endfunction()

function(pangu_import_engine_plugins)
    foreach(id IN LISTS ARGN)
        if(NOT id IN_LIST engineRequestedPlugins)
            message(FATAL_ERROR "Engine plugin '${id}' is outside the current producer request")
        endif()
        get_property(imported GLOBAL PROPERTY "PANGU_PLUGIN_ADDED_${id}")
        if(imported)
            continue()
        endif()
        if(id IN_LIST importingPlugins)
            message(FATAL_ERROR "Cyclic Engine plugin export dependency: ${importingPlugins};${id}")
        endif()
        set(directory "${engineExportDirectory}/Plugins/${id}")
        include("${directory}/Plugin.cmake")
        list(REMOVE_ITEM dependencies "" "${id}")
        list(REMOVE_DUPLICATES dependencies)
        list(APPEND importingPlugins "${id}")
        pangu_import_engine_plugins(${dependencies})
        list(POP_BACK importingPlugins)
        if(sdkNames)
            # SDK 在插件目录内保持原生可见性，消费项目只导入插件自身的目标。
            add_subdirectory("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PanguEnginePluginImport"
                "${CMAKE_CURRENT_BINARY_DIR}/EnginePluginImports/${id}" EXCLUDE_FROM_ALL)
        else()
            include("${directory}/Targets.cmake")
        endif()
        if(NOT WIN32 AND PANGU_TARGET_KIND STREQUAL "Game")
            include("${directory}/RuntimeFiles.cmake")
        endif()
        set_property(GLOBAL PROPERTY "PANGU_PLUGIN_ADDED_${id}" "${source}")
        set_property(GLOBAL APPEND PROPERTY PANGU_IMPORTED_ENGINE_TARGETS ${pluginLibraries})
        foreach(target IN LISTS modules)
            get_property(name TARGET "${target}" PROPERTY PANGU_MODULE_NAME)
            if(NOT name)
                set(name "${target}")
            endif()
            set_property(GLOBAL PROPERTY "PANGU_PLUGIN_MODULE:${id}:${name}" "${target}")
        endforeach()
    endforeach()
endfunction()

function(pangu_discover_plugins)
    cmake_parse_arguments(PDP "" "ENGINE_ROOT;PROJECT_ROOT;OUTPUT_JSON" "" ${ARGN})
    if(PDP_UNPARSED_ARGUMENTS OR PDP_KEYWORDS_MISSING_VALUES OR NOT PDP_ENGINE_ROOT OR NOT PDP_OUTPUT_JSON)
        message(
            FATAL_ERROR
            "pangu_discover_plugins requires ENGINE_ROOT <dir> [PROJECT_ROOT <dir>] OUTPUT_JSON <variable>"
        )
    endif()

    string(SHA256 cacheKey "${PDP_ENGINE_ROOT}|${PDP_PROJECT_ROOT}")
    get_property(cached GLOBAL PROPERTY "PANGU_DISCOVERED_${cacheKey}")
    if(cached)
        set("${PDP_OUTPUT_JSON}" "${cached}" PARENT_SCOPE)
        return()
    endif()
    # 只追踪当前工具的固定源码输入；不遍历插件的源码文件。
    _pangu_build_tool_source_dir(toolRoot)
    file(REAL_PATH "${toolRoot}/../../Source/Runtime/Foundation/Public/PanguPlatform.h" platformHeader)
    file(REAL_PATH "${toolRoot}/../../Source/Runtime/Foundation/Public/PortableAssetPath.h" assetPathHeader)
    get_filename_component(foundationPublic "${assetPathHeader}" DIRECTORY)
    get_filename_component(deploymentSource "${toolRoot}/../../Source/Runtime/ProjectHost/Deployment" ABSOLUTE)
    get_filename_component(sceneSource "${toolRoot}/../../Source/Runtime/ECS" ABSOLUTE)
    get_filename_component(inputSource "${toolRoot}/../../Source/Runtime/Input" ABSOLUTE)
    get_filename_component(assetSource "${toolRoot}/../../Source/Developer/AssetTools" ABSOLUTE)
    set(thirdParty "${toolRoot}/../../Source/ThirdParty/TomlPlusPlus")
    file(REAL_PATH "${thirdParty}" thirdParty)
    file(REAL_PATH "${toolRoot}/../../Source/ThirdParty/NlohmannJson" jsonSource)
    set(toolInputs
        "${toolRoot}/CMakeLists.txt"
        "${toolRoot}/Private/Main.cpp"
        "${toolRoot}/Private/AssetInspection.cpp"
        "${toolRoot}/Private/AssetInspection.h"
        "${toolRoot}/Private/BuildLayout.h"
        "${platformHeader}"
        "${assetPathHeader}"
        "${foundationPublic}/AssetNameFolding.h"
        "${foundationPublic}/Detail/AssetCaseFolding.h"
        "${foundationPublic}/Detail/AssetUnicodeNormalization.h"
        "${assetSource}/CMakeLists.txt"
        "${assetSource}/Private/AssetFileSystem.cpp"
        "${assetSource}/Private/AssetFileSystem.h"
        "${assetSource}/Private/AssetIdentity.cpp"
        "${assetSource}/Private/AssetPath.cpp"
        "${assetSource}/Private/AssetRegistry.cpp"
        "${assetSource}/Private/AssetDomains.cpp"
        "${assetSource}/Private/AssetDomains.h"
        "${assetSource}/Private/AssetGraphs.cpp"
        "${assetSource}/Private/AssetGraphs.h"
        "${assetSource}/Private/AssetDatabase.cpp"
        "${assetSource}/Private/AssetDatabase.h"
        "${assetSource}/Private/AssetScan.cpp"
        "${assetSource}/Private/AssetAnalysis.h"
        "${assetSource}/Private/AssetAnalysisJson.h"
        "${assetSource}/Private/NativeAssets.cpp"
        "${assetSource}/Private/ExternalAssets.cpp"
        "${deploymentSource}/Catalog.cpp"
        "${deploymentSource}/Catalog.h"
        "${deploymentSource}/MemberPath.cpp"
        "${deploymentSource}/MemberPath.h"
        "${toolRoot}/Private/CatalogWriter.cpp"
        "${toolRoot}/Private/CatalogWriter.h"
        "${assetSource}/Public/AssetAnalysisTypes.h"
        "${assetSource}/Public/AssetIdentity.h"
        "${assetSource}/Public/AssetPath.h"
        "${assetSource}/Public/AssetRegistry.h"
        "${assetSource}/Public/AssetScan.h"
        "${toolRoot}/Private/BuildLayout.cpp"
        "${toolRoot}/Private/PathEncoding.h"
        "${toolRoot}/Private/PluginDiscovery.cpp"
        "${toolRoot}/Private/PluginDiscovery.h"
        "${toolRoot}/Private/PluginJson.cpp"
        "${toolRoot}/Private/PluginJson.h"
        "${toolRoot}/Private/PluginPathInputs.cpp"
        "${toolRoot}/Private/PluginPathInputs.h"
        "${toolRoot}/Private/PluginManifest.cpp"
        "${toolRoot}/Private/PluginManifest.h"
        "${toolRoot}/Private/ProjectManifest.cpp"
        "${toolRoot}/Private/ProjectManifest.h"
        "${toolRoot}/Private/WindowSettings.h"
        "${toolRoot}/Private/WindowSettings.cpp"
        "${inputSource}/../Window/Public/WindowTypes.h"
        "${toolRoot}/Private/RenderAssetDeployment.cpp"
        "${toolRoot}/Private/RenderAssetDeployment.h"
        "${toolRoot}/Private/RenderAssetPayload.cpp"
        "${toolRoot}/Private/RenderAssetPayload.h"
        "${toolRoot}/Private/SceneCook.cpp"
        "${toolRoot}/Private/SceneCook.h"
        "${toolRoot}/Private/CookFiles.cpp"
        "${toolRoot}/Private/CookFiles.h"
        "${toolRoot}/Private/InputCook.cpp"
        "${toolRoot}/Private/InputCook.h"
        "${inputSource}/Public/InputAction.h"
        "${inputSource}/Public/InputEvent.h"
        "${inputSource}/Public/InputMapping.h"
        "${inputSource}/Public/InputManifest.h"
        "${inputSource}/Private/Content/BindingSchema.h"
        "${inputSource}/Private/Content/BindingValidation.cpp"
        "${inputSource}/Private/Content/InputRecipe.cpp"
        "${inputSource}/Private/Content/InputIndex.cpp"
        "${inputSource}/Private/Content/InputIndex.h"
        "${inputSource}/Private/Content/InputRecipe.h"
        "${inputSource}/Private/Content/MappingCodec.cpp"
        "${inputSource}/Private/Content/MappingCodec.h"
        "${inputSource}/Private/Content/MappingIdentity.h"
        "${inputSource}/Private/Content/MappingJson.h"
        "${sceneSource}/Public/SceneBuiltinSchema.h"
        "${sceneSource}/Public/SceneContentTypes.h"
        "${sceneSource}/Public/SceneTransform.h"
        "${sceneSource}/Private/Content/PrefabComposition.cpp"
        "${sceneSource}/Private/Content/PrefabComposition.h"
        "${sceneSource}/Private/Content/SceneBuiltinValues.h"
        "${sceneSource}/Private/Content/SceneContentIdentity.h"
        "${sceneSource}/Private/Content/SceneContentUtf8.h"
        "${sceneSource}/Private/Content/SceneDocumentCodec.cpp"
        "${sceneSource}/Private/Content/SceneDocumentCodec.h"
        "${sceneSource}/Private/Content/SceneIssueFormat.h"
        "${sceneSource}/Private/Content/SceneJson.h"
        "${sceneSource}/Private/Content/SceneRecipeCodec.cpp"
        "${sceneSource}/Private/Content/SceneRecipeCodec.h"
        "${thirdParty}/CMakeLists.txt"
        "${thirdParty}/Repo/include/toml++/toml.h"
        "${jsonSource}/CMakeLists.txt"
        "${jsonSource}/Repo/single_include/nlohmann/json.hpp"
    )
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        list(APPEND toolInputs "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Platform/Linux/Toolchain.cmake")
    endif()
    # toml++ v3.4.0 的 header-only 实现文件为配置依赖；不建立自制时间戳索引。
    file(
        GLOB tomlHeaders
        LIST_DIRECTORIES false
        "${thirdParty}/Repo/include/toml++/*.hpp"
        "${thirdParty}/Repo/include/toml++/impl/*.hpp"
        "${thirdParty}/Repo/include/toml++/impl/*.inl"
    )
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                ${toolInputs}
                ${tomlHeaders}
    )

    pangu_prepare_build_tool(tool)
    set(command
        "${tool}"
        discover
        --engine-root
        "${PDP_ENGINE_ROOT}"
    )
    if(PDP_PROJECT_ROOT)
        list(
            APPEND command
            --project-root
            "${PDP_PROJECT_ROOT}"
        )
    endif()
    execute_process(
        COMMAND
            ${command}
        RESULT_VARIABLE status
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "PanguBuildTool plugin discovery failed (${status}):\n${error}")
    endif()
    if(NOT error STREQUAL "")
        message(FATAL_ERROR "PanguBuildTool wrote unexpected diagnostics on successful discovery:\n${error}")
    endif()

    string(JSON rootType ERROR_VARIABLE jsonError TYPE "${output}")
    if(jsonError OR NOT rootType STREQUAL "OBJECT")
        message(FATAL_ERROR "PanguBuildTool returned invalid JSON object: ${jsonError}")
    endif()
    string(JSON entriesType ERROR_VARIABLE jsonError TYPE "${output}" plugins)
    if(jsonError OR NOT entriesType STREQUAL "ARRAY")
        message(FATAL_ERROR "PanguBuildTool JSON is missing the plugins array: ${jsonError}")
    endif()
    string(JSON count LENGTH "${output}" plugins)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE 0 ${last})
            foreach(
                field
                IN
                ITEMS
                    id
                    origin
                    name
                    version
                    source_dir
                    manifest_path
            )
                string(
                    JSON fieldType
                    ERROR_VARIABLE jsonError
                    TYPE "${output}"
                    plugins
                    ${index}
                    ${field}
                )
                if(jsonError OR NOT fieldType STREQUAL "STRING")
                    message(FATAL_ERROR "PanguBuildTool JSON plugins[${index}].${field} is not a string")
                endif()
            endforeach()
            string(
                JSON origin
                GET "${output}"
                plugins
                ${index}
                origin
            )
            string(
                JSON id
                GET "${output}"
                plugins
                ${index}
                id
            )
            if(NOT origin MATCHES "^(engine|project)$")
                message(FATAL_ERROR "PanguBuildTool JSON plugins[${index}].origin must be engine|project")
            endif()
            if(NOT id MATCHES "^[a-z0-9][a-z0-9_.-]*$")
                message(FATAL_ERROR "PanguBuildTool JSON plugins[${index}].id is invalid")
            endif()
            string(
                JSON manifest
                GET "${output}"
                plugins
                ${index}
                manifest_path
            )
            string(
                JSON source
                GET "${output}"
                plugins
                ${index}
                source_dir
            )
            if(NOT IS_DIRECTORY "${source}" OR NOT EXISTS "${manifest}")
                message(FATAL_ERROR "PanguBuildTool JSON has an invalid source/manifest path: ${manifest}")
            endif()
            string(
                JSON inputsType
                ERROR_VARIABLE jsonError
                TYPE "${output}"
                plugins
                ${index}
                configure_inputs
            )
            if(jsonError OR NOT inputsType STREQUAL "ARRAY")
                message(FATAL_ERROR "PanguBuildTool JSON plugins[${index}].configure_inputs is not an array")
            endif()
            string(
                JSON inputCount
                LENGTH "${output}"
                plugins
                ${index}
                configure_inputs
            )
            if(inputCount LESS 2)
                message(FATAL_ERROR "PanguBuildTool JSON plugins[${index}] is missing required Configure inputs")
            endif()
            math(EXPR lastInput "${inputCount} - 1")
            foreach(inputIndex RANGE 0 ${lastInput})
                string(
                    JSON inputType
                    ERROR_VARIABLE jsonError
                    TYPE "${output}"
                    plugins
                    ${index}
                    configure_inputs
                    ${inputIndex}
                )
                if(jsonError OR NOT inputType STREQUAL "STRING")
                    message(FATAL_ERROR "PanguBuildTool Configure input is not a string")
                endif()
                string(
                    JSON input
                    GET "${output}"
                    plugins
                    ${index}
                    configure_inputs
                    ${inputIndex}
                )
                if(NOT IS_ABSOLUTE "${input}" OR NOT EXISTS "${input}")
                    message(FATAL_ERROR "PanguBuildTool Configure input is invalid: ${input}")
                endif()
                set_property(
                    DIRECTORY
                    APPEND
                    PROPERTY
                        CMAKE_CONFIGURE_DEPENDS
                            "${input}"
                )
            endforeach()
        endforeach()
    endif()
    set("${PDP_OUTPUT_JSON}" "${output}" PARENT_SCOPE)
    set_property(
        GLOBAL
        PROPERTY
            "PANGU_DISCOVERED_${cacheKey}"
                "${output}"
    )
    message(STATUS "PanguBuildTool discovered ${count} source plugins")
endfunction()

function(pangu_add_enabled_plugins)
    cmake_parse_arguments(PAEP "" "ENGINE_ROOT;PROJECT_ROOT" "ENABLED" ${ARGN})
    if(PAEP_UNPARSED_ARGUMENTS OR NOT PAEP_ENGINE_ROOT)
        message(
            FATAL_ERROR
            "pangu_add_enabled_plugins requires ENGINE_ROOT <dir> [PROJECT_ROOT <dir>] [ENABLED <id>...]"
        )
    endif()
    set(roots
        ENGINE_ROOT
        "${PAEP_ENGINE_ROOT}"
    )
    if(PAEP_PROJECT_ROOT)
        list(
            APPEND roots
            PROJECT_ROOT
            "${PAEP_PROJECT_ROOT}"
        )
    endif()
    pangu_discover_plugins(${roots} OUTPUT_JSON plugins)
    # 保存调用方的 Project 策略；逐个 Plugin 的上下文只在本函数作用域变化。
    set(projectTests OFF)
    if(PANGU_TEST_OWNER STREQUAL "project")
        set(projectTests "${PANGU_TEST_ENABLED}")
    endif()
    string(JSON count LENGTH "${plugins}" plugins)
    set(knownIds)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE 0 ${last})
            string(
                JSON id
                GET "${plugins}"
                plugins
                ${index}
                id
            )
            list(APPEND knownIds "${id}")
            string(
                JSON source
                GET "${plugins}"
                plugins
                ${index}
                source_dir
            )
            set("pluginSource_${id}" "${source}")
            string(
                JSON origin
                GET "${plugins}"
                plugins
                ${index}
                origin
            )
            set("pluginOrigin_${id}" "${origin}")
        endforeach()
    endif()
    set(enabled)
    foreach(id IN LISTS PAEP_ENABLED)
        if(id IN_LIST enabled)
            message(FATAL_ERROR "Duplicate enabled Plugin ID: ${id}")
        endif()
        if(NOT id IN_LIST knownIds)
            message(FATAL_ERROR "Unknown enabled Plugin ID: ${id}")
        endif()
        list(APPEND enabled "${id}")
    endforeach()
    list(SORT enabled)
    if(enabled AND NOT COMMAND pangu_test_context)
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PanguTesting.cmake")
    endif()
    foreach(id IN LISTS enabled)
        set(owner "${pluginOrigin_${id}}")
        set(sourceRoot "${PAEP_ENGINE_ROOT}")
        if(owner STREQUAL project)
            set(sourceRoot "${PAEP_PROJECT_ROOT}")
        endif()
        _pangu_add_plugin("${id}" "${pluginSource_${id}}" "${owner}" "${sourceRoot}" "${projectTests}")
    endforeach()
endfunction()

function(
    _pangu_add_plugin
    id
    source
    owner
    sourceRoot
    projectTests
)
    get_property(added GLOBAL PROPERTY "PANGU_PLUGIN_ADDED_${id}")
    if(added STREQUAL source)
        return()
    elseif(added)
        message(FATAL_ERROR "Duplicate Plugin ID ${id}: ${added} and ${source}")
    endif()
    if(PANGU_SHARED_HOST_CONSUMER AND owner STREQUAL "engine")
        message(FATAL_ERROR "Engine plugin ${id} must be built by the shared ${PANGU_TARGET_KIND} producer")
    endif()
    set_property(
        GLOBAL
        PROPERTY
            "PANGU_PLUGIN_ADDED_${id}"
                "${source}"
    )
    set(PANGU_PLUGIN_ID "${id}")
    set(PANGU_PLUGIN_SOURCE "${source}")
    set(testsEnabled OFF)
    if(owner STREQUAL "engine")
        if(PANGU_PROJECT_OWNER_BUILD)
            pangu_owned_build_root(engineBuild engine)
            set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${engineBuild}/Bin")
            set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${engineBuild}/Lib")
            set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${engineBuild}/Lib")
        endif()
        if(PANGU_BUILD_ENGINE_TESTS)
            set(testsEnabled ON)
        endif()
    else()
        set(testsEnabled "${projectTests}")
    endif()
    pangu_test_context(OWNER "${owner}" ENABLED "${testsEnabled}" PLUGIN_ID "${id}")
    file(
        RELATIVE_PATH
        relative
        "${sourceRoot}"
        "${source}"
    )
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${source}"
        OWNER "${owner}"
        RELATIVE_BINARY_DIR "${relative}"
        EXCLUDE_FROM_ALL
    )
endfunction()

function(
    _pangu_select_project_plugins
    engineRoot
    projectRoot
    name
    kind
    requests
)
    file(REAL_PATH "${engineRoot}" engineReal)
    file(REAL_PATH "${projectRoot}" projectReal)
    if(engineReal STREQUAL projectReal)
        message(FATAL_ERROR "Engine and project roots point to the same real directory: ${engineRoot}, ${projectRoot}")
    endif()
    set(visibleIds)
    set(projectTests OFF)
    if(PANGU_TEST_OWNER STREQUAL "project")
        set(projectTests "${PANGU_TEST_ENABLED}")
    endif()
    foreach(owner IN ITEMS engine project)
        set(root "${${owner}Root}")
        pangu_discover_plugins(ENGINE_ROOT "${root}" OUTPUT_JSON plugins)
        string(JSON count LENGTH "${plugins}" plugins)
        math(EXPR last "${count} - 1")
        if(count GREATER 0)
            foreach(index RANGE ${last})
                string(
                    JSON id
                    GET "${plugins}"
                    plugins
                    ${index}
                    id
                )
                string(
                    JSON source
                    GET "${plugins}"
                    plugins
                    ${index}
                    source_dir
                )
                get_property(previous GLOBAL PROPERTY "PANGU_VISIBLE_PLUGIN_${id}")
                get_property(previousRoot GLOBAL PROPERTY "PANGU_PLUGIN_ROOT_${id}")
                if(previous AND (NOT previous STREQUAL source OR NOT previousRoot STREQUAL root))
                    message(
                        FATAL_ERROR
                        "Duplicate Plugin ID ${id}: ${previous} (${previousRoot}) and ${source} (${root})"
                    )
                endif()
                set_property(
                    GLOBAL
                    PROPERTY
                        "PANGU_PLUGIN_ROOT_${id}"
                            "${root}"
                )
                set_property(
                    GLOBAL
                    PROPERTY
                        "PANGU_VISIBLE_PLUGIN_${id}"
                            "${source}"
                )
                set("source_${id}" "${source}")
                list(APPEND visibleIds "${id}")
                set("root_${id}" "${root}")
                set("owner_${id}" "${owner}")
            endforeach()
        endif()
    endforeach()
    string(TOLOWER "${kind}" key)
    string(JSON count LENGTH "${requests}" "${key}")
    set(selected)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE ${last})
            string(
                JSON id
                GET "${requests}"
                "${key}"
                ${index}
                id
            )
            string(
                JSON modules
                GET "${requests}"
                "${key}"
                ${index}
                modules
            )
            if(NOT id IN_LIST visibleIds)
                message(FATAL_ERROR "${name} ${kind}: invisible plugin ${id}, modules ${modules}")
            endif()
            _pangu_add_plugin("${id}" "${source_${id}}" "${owner_${id}}" "${root_${id}}" "${projectTests}")
            string(JSON length LENGTH "${modules}")
            if(length GREATER 0)
                math(EXPR end "${length} - 1")
                foreach(i RANGE ${end})
                    string(JSON module GET "${modules}" ${i})
                    get_property(target GLOBAL PROPERTY "PANGU_PLUGIN_MODULE:${id}:${module}")
                    if(NOT DEFINED target)
                        message(
                            FATAL_ERROR
                            "${name} ${kind}: plugin ${id} does not provide module ${module} (${source_${id}})"
                        )
                    endif()
                    list(APPEND selected "${target}")
                endforeach()
            endif()
        endforeach()
    endif()
    list(REMOVE_DUPLICATES selected)
    set_property(
        GLOBAL
        PROPERTY
            "PANGU_PROJECT_PLUGINS_${name}_${kind}"
                "${selected}"
    )
endfunction()

function(pangu_resolve_project_plugins)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "OUT;PROJECT;KIND" "")
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT DEFINED
            arg_OUT
        OR NOT DEFINED
            arg_PROJECT
        OR NOT arg_KIND
            MATCHES
            "^(Game|Editor)$"
    )
        message(FATAL_ERROR "pangu_resolve_project_plugins requires OUT <var> PROJECT <name> KIND <Game|Editor>")
    endif()
    get_property(selected GLOBAL PROPERTY "PANGU_PROJECT_PLUGINS_${arg_PROJECT}_${arg_KIND}")
    set("${arg_OUT}" "${selected}" PARENT_SCOPE)
endfunction()
