include_guard(GLOBAL)

function(_pangu_collect_plugin_libraries directory output)
    get_property(local DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    set(libraries)
    foreach(target IN LISTS local)
        get_target_property(type "${target}" TYPE)
        if(type MATCHES "^(INTERFACE|STATIC|SHARED|OBJECT)_LIBRARY$")
            list(APPEND libraries "${target}")
        endif()
    endforeach()
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        _pangu_collect_plugin_libraries("${child}" nested)
        list(APPEND libraries ${nested})
    endforeach()
    set(${output} "${libraries}" PARENT_SCOPE)
endfunction()

# 导出同一 checkout 的构建树目标，保留 CMake 自己计算的传递头目录、编译定义及导入库。
function(pangu_export_shared_host)
    string(TOUPPER "${PANGU_TARGET_KIND}" kindUpper)
    set(modules
        Foundation
        Log
        Module
        EngineHost
        ECS
        Renderer
        Application
    )
    set(targets
        PanguBuildOptions
        PanguProjectHost
        PanguThirdPartyFmt
        PanguThirdPartyFlecs
        PanguThirdPartySpdlog
        ThirdPartyNlohmannJson
        ThirdPartyTomlPlusPlus
        TheForge
    )
    set(artifacts PanguProjectHost)
    foreach(module IN LISTS modules)
        list(APPEND targets "Pangu${module}")
        list(APPEND artifacts "Pangu${module}")
    endforeach()
    get_property(metaTargets GLOBAL PROPERTY PANGU_META_TARGETS)
    set(pluginIds ${PANGU_SHARED_${kindUpper}_PLUGINS})
    set(requestedModules ${PANGU_SHARED_${kindUpper}_MODULES})
    list(REMOVE_DUPLICATES pluginIds)
    set(pluginRoots)
    set(pluginLibraries)
    foreach(id IN LISTS pluginIds)
        get_property(source GLOBAL PROPERTY "PANGU_PLUGIN_ADDED_${id}")
        _pangu_collect_plugin_libraries("${source}" libraries)
        list(APPEND targets ${libraries})
        list(APPEND pluginLibraries ${libraries})
        list(APPEND pluginRoots "${source}")
    endforeach()
    set(pluginTargets)
    foreach(target IN LISTS metaTargets)
        get_property(owner TARGET "${target}" PROPERTY PANGU_SOURCE_OWNER)
        get_property(id TARGET "${target}" PROPERTY PANGU_PLUGIN_ID)
        if(owner STREQUAL "engine" AND id IN_LIST pluginIds)
            set_property(
                TARGET
                    "${target}"
                APPEND
                PROPERTY
                    EXPORT_PROPERTIES
                        PANGU_PLUGIN_ID
                        PANGU_MODULE_NAME
                        PANGU_META_MODULE_BINDING
            )
            list(APPEND pluginTargets "${target}")
            get_property(name TARGET "${target}" PROPERTY PANGU_MODULE_NAME)
            if(NOT name)
                set(name "${target}")
            endif()
            if("${id}/${name}" IN_LIST requestedModules)
                list(APPEND artifacts "${target}")
            endif()
        endif()
    endforeach()
    foreach(target IN LISTS artifacts pluginTargets)
        if(TARGET "PanguMetaUsage_${target}")
            list(APPEND targets "PanguMetaUsage_${target}")
            get_target_property(source "${target}" SOURCE_DIR)
            set_property(
                TARGET
                    "${target}"
                PROPERTY
                    PANGU_SHARED_SOURCE_DIR
                        "${source}"
            )
            set_property(
                TARGET
                    "${target}"
                APPEND
                PROPERTY
                    EXPORT_PROPERTIES
                        PANGU_SHARED_SOURCE_DIR
                        PANGU_META_INPUTS
            )
        endif()
    endforeach()
    list(REMOVE_DUPLICATES targets)
    if(NOT WIN32 AND PANGU_TARGET_KIND STREQUAL "Game")
        foreach(target IN LISTS targets)
            get_target_property(type "${target}" TYPE)
            if(type STREQUAL "SHARED_LIBRARY")
                # 部署包把共享库放在同一目录，库自己的私有依赖也从该目录解析。
                _pangu_set_local_runtime_path("${target}")
            endif()
        endforeach()
    endif()
    set(directory "${CMAKE_BINARY_DIR}/Generated/Shared${PANGU_TARGET_KIND}")
    file(MAKE_DIRECTORY "${directory}")
    set(pluginInputs "")
    foreach(target IN LISTS pluginLibraries)
        get_target_property(type "${target}" TYPE)
        if(type MATCHES "^(STATIC|SHARED)_LIBRARY$")
            set(inputs "$<TARGET_LINKER_FILE:${target}>;$<TARGET_FILE:${target}>")
        elseif(type STREQUAL "OBJECT_LIBRARY")
            set(inputs "$<TARGET_OBJECTS:${target}>")
        else()
            continue()
        endif()
        string(APPEND pluginInputs "_pangu_check_plugin_inputs(${target} [==[${inputs}]==])\n")
    endforeach()
    file(GENERATE OUTPUT "${directory}/PluginInputs.cmake" CONTENT "${pluginInputs}")
    if(PANGU_TARGET_KIND STREQUAL "Game")
        set_property(
            TARGET
                PanguProjectHost
            APPEND
            PROPERTY
                EXPORT_PROPERTIES
                    PANGU_GRAPHICS_RUNTIME_FILES
                    PANGU_AGILITY_RUNTIME_FILES
        )
        # 私有链接边在导入图中不完整。由生产图求出每个二进制实际需要的 DLL，
        # 打包时只沿所选宿主和项目模块的链接依赖收集。
        set(runtimeProperties "")
        foreach(target IN LISTS targets)
            get_target_property(type "${target}" TYPE)
            if(WIN32 AND type MATCHES "^(EXECUTABLE|SHARED_LIBRARY|MODULE_LIBRARY)$")
                string(
                    APPEND runtimeProperties
                    "if([==[$<TARGET_FILE:${target}>]==] IN_LIST files)\n  list(APPEND files [==[$<TARGET_RUNTIME_DLLS:${target}>]==])\nendif()\n"
                )
            elseif(NOT WIN32 AND type MATCHES "^(EXECUTABLE|SHARED_LIBRARY)$")
                set(runtimeFiles "$<TARGET_PROPERTY:${target},PANGU_RUNTIME_FILES>")
                string(
                    APPEND runtimeProperties
                    "set_property(TARGET ${target} PROPERTY PANGU_RUNTIME_FILES [==[${runtimeFiles}]==])\n"
                )
                if(type STREQUAL "SHARED_LIBRARY")
                    string(
                        APPEND runtimeProperties
                        "set_property(TARGET ${target} PROPERTY INTERFACE_PANGU_RUNTIME_FILES [==[$<TARGET_FILE:${target}>;$<TARGET_SONAME_FILE:${target}>;${runtimeFiles}]==])\n"
                    )
                endif()
            endif()
        endforeach()
        file(GENERATE OUTPUT "${directory}/RuntimeFiles.cmake" CONTENT "${runtimeProperties}")
    endif()
    export(TARGETS ${targets} FILE "${directory}/Targets.cmake")
    get_property(buildTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
    get_property(buildToolSource GLOBAL PROPERTY PANGU_BUILD_TOOL_SOURCE)
    get_property(metaTool GLOBAL PROPERTY PANGU_META_TOOL_EXECUTABLE)
    get_property(resourceDir GLOBAL PROPERTY PANGU_META_RESOURCE_DIR)
    pangu_shared_host_environment(environment)
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/SharedHostConfig.cmake.in" "${directory}/Config.cmake" @ONLY)
    add_custom_target(
        "PanguShared${PANGU_TARGET_KIND}"
        DEPENDS
            ${artifacts}
            PanguMetaToolHost
    )
endfunction()

function(pangu_check_shared_host_environment)
    string(TOUPPER "${PANGU_TARGET_KIND}" kindUpper)
    pangu_shared_host_environment(environment)
    set(receipt "${CMAKE_BINARY_DIR}/Generated/Shared${PANGU_TARGET_KIND}/Environment.sha256")
    if(EXISTS "${receipt}")
        file(READ "${receipt}" previous)
        if(NOT previous STREQUAL environment)
            message(FATAL_ERROR "Incompatible shared ${PANGU_TARGET_KIND} producer environment at ${CMAKE_BINARY_DIR}")
        endif()
    endif()
    file(GENERATE OUTPUT "${receipt}" CONTENT "${environment}")
    # 首次接入时也让此前缺少环境收据的对象按已核验环境重新生成。
    add_compile_definitions("PG_SHARED_${kindUpper}_ENV_${environment}")
endfunction()

# 同一生成器和单配置 ABI 才能消费这些目标。目标自己的 PUBLIC 要求通过 Targets.cmake 传递。
function(pangu_shared_host_environment output)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
    set(signature "")
    foreach(
        key
        IN
        ITEMS
            CMAKE_GENERATOR
            CMAKE_SYSTEM_NAME
            CMAKE_SYSTEM_VERSION
            CMAKE_SYSTEM_PROCESSOR
            CMAKE_SIZEOF_VOID_P
            CMAKE_BUILD_TYPE
            CMAKE_C_COMPILER
            CMAKE_C_COMPILER_VERSION
            CMAKE_C_FLAGS
            CMAKE_C_FLAGS_${config}
            CMAKE_CXX_COMPILER
            CMAKE_CXX_COMPILER_ID
            CMAKE_CXX_COMPILER_VERSION
            CMAKE_CXX_COMPILER_TARGET
            CMAKE_CXX_FLAGS
            CMAKE_CXX_FLAGS_${config}
            CMAKE_MSVC_RUNTIME_LIBRARY
            CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES
            CMAKE_CXX_IMPLICIT_LINK_DIRECTORIES
            CMAKE_SYSROOT
            CMAKE_TOOLCHAIN_FILE
            PANGU_LINK_MODE
            PANGU_TARGET_KIND
            PANGU_ENABLE_ASSERTS
            PANGU_LOG_COMPILED_MIN_LEVEL
    )
        string(APPEND signature "${key}=${${key}}\n")
    endforeach()
    if(WIN32)
        string(
            APPEND signature
            "SDK=$ENV{WindowsSDKVersion}\nVC=$ENV{VCToolsVersion}\nINCLUDE=$ENV{INCLUDE}\nLIB=$ENV{LIB}"
        )
    else()
        foreach(key IN ITEMS CMAKE_OSX_SYSROOT CMAKE_OSX_ARCHITECTURES CMAKE_OSX_DEPLOYMENT_TARGET PANGU_LIBCXX_ROOT)
            string(APPEND signature "${key}=${${key}}\n")
        endforeach()
        string(
            APPEND signature
            "SDKROOT=$ENV{SDKROOT}\nCPATH=$ENV{CPATH}\nCPLUS_INCLUDE_PATH=$ENV{CPLUS_INCLUDE_PATH}\nLIBRARY_PATH=$ENV{LIBRARY_PATH}"
        )
    endif()
    string(SHA256 digest "${signature}")
    set(${output} "${digest}" PARENT_SCOPE)
endfunction()
