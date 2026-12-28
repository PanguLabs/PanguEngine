cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/../PanguPlatform.cmake")

if(ANDROID AND PANGU_ANDROID_GRADLE_LAUNCHER AND PANGU_LINK_MODE STREQUAL Modular)
    include("${CMAKE_CURRENT_LIST_DIR}/../PanguAndroidSwappy.cmake")
    _pangu_stage_android_renderer()
endif()
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Pangu project targets require Clang.")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../PanguProjectRun.cmake")
if(projectAssetStage)
    include("${CMAKE_CURRENT_LIST_DIR}/../PanguAssetStage.cmake")
    _pangu_asset_stage_identity()
else()
    pangu_project_desktop_settings(desktopSettingsJson "${projectDescription}")
endif()
set(projectTarget "${PANGU_PROJECT_NAME}For${PANGU_TARGET_KIND}")
add_custom_target("${projectTarget}")
if(TARGET PanguProjectHost)
    add_dependencies("${projectTarget}" PanguProjectHost)
endif()
if(PANGU_PROJECT_CONSUMER AND TARGET PanguProjectHost AND PANGU_LINK_MODE STREQUAL "Modular")
    add_custom_target("${projectTarget}_Host" DEPENDS "$<TARGET_FILE:PanguProjectHost>")
    add_dependencies("${projectTarget}" "${projectTarget}_Host")
endif()
add_dependencies("Pangu${PANGU_TARGET_KIND}" "${projectTarget}")
set(modules "${game}")
if(PANGU_TARGET_KIND STREQUAL Editor AND NOT editor STREQUAL "")
    list(APPEND modules "${editor}")
endif()
pangu_module_library_type(moduleType)
foreach(module IN LISTS modules)
    set(target "${PANGU_PROJECT_NAME}_${module}")
    if(NOT PANGU_PROJECT_NAME MATCHES "^[A-Za-z][A-Za-z0-9]*$" OR module MATCHES "_")
        # 编码分支含至少两个分隔符，与常用项目的单分隔符目标互斥。
        string(HEX "${PANGU_PROJECT_NAME}" projectHex)
        set(target "PanguProject_${projectHex}_${module}")
    endif()
    set(source "${PANGU_PROJECT_OWNER_SOURCE}/Source/${module}")
    file(GLOB_RECURSE sources CONFIGURE_DEPENDS "${source}/*.cpp")
    add_library(
        "${target}"
        ${moduleType}
        ${sources}
    )
    pangu_configure_module("${target}")
    target_include_directories("${target}" PUBLIC "${source}")
    target_link_libraries("${target}" PUBLIC Pangu::Foundation)
    if(module STREQUAL game)
        set(gameTarget "${target}")
        if(TARGET Pangu::Application)
            target_link_libraries("${target}" PUBLIC Pangu::Application)
        endif()
    endif()
    set(output "${module}")
    if(moduleType STREQUAL SHARED)
        set(output "Pangu${PANGU_TARGET_KIND}-${module}")
    endif()
    set_target_properties(
        "${target}"
        PROPERTIES
            OUTPUT_NAME
                "${output}"
    )
    if(APPLE AND NOT IOS AND PANGU_TARGET_KIND STREQUAL Editor AND moduleType STREQUAL SHARED)
        # Editor 的项目模块经 dlopen 加载，随宿主移动时可从相邻目录解析引擎库。
        _pangu_set_local_runtime_path("${target}")
    endif()
    pangu_export_module_query(
        TARGET "${target}"
        ID "pg::project::${module}::kModuleId"
        ID_HEADER "${module}Module.h"
        QUERY "pg::project::${module}::QueryModule"
        HEADER "${module}Module.h"
    )
    add_dependencies("${projectTarget}" "${target}")
    list(APPEND projectModules "${target}")
endforeach()
_pangu_select_project_plugins(
    "${arg_ENGINE_ROOT}"
    "${PANGU_PROJECT_OWNER_SOURCE}"
    "${PANGU_PROJECT_NAME}"
    "${PANGU_TARGET_KIND}"
    "${requests}"
)
pangu_resolve_project_plugins(OUT selected PROJECT "${PANGU_PROJECT_NAME}" KIND "${PANGU_TARGET_KIND}")
foreach(target IN LISTS selected)
    add_dependencies("${projectTarget}" "${target}")
endforeach()
set(projectShaderRoot "${PANGU_PROJECT_OWNER_BUILD}/CompiledShaders")
file(GLOB projectShaderInputs CONFIGURE_DEPENDS "${PANGU_PROJECT_OWNER_SOURCE}/Shaders/FSL/*")
set(projectDesktopEditor OFF)
if((WIN32 OR LINUX OR (APPLE AND NOT IOS)) AND PANGU_TARGET_KIND STREQUAL Editor AND PANGU_LINK_MODE STREQUAL Modular)
    set(projectDesktopEditor ON)
endif()
if(PANGU_TARGET_KIND STREQUAL Game OR projectDesktopEditor)
    if(NOT projectAssetStage)
        include("${CMAKE_CURRENT_LIST_DIR}/../PanguRenderAssets.cmake")
        string(JSON manifestFile GET "${projectDescription}" manifest)
        pangu_add_render_assets("${projectTarget}" "${PANGU_PROJECT_OWNER_SOURCE}" "${projectDescription}" "${manifestFile}")
    endif()
    include("${CMAKE_CURRENT_LIST_DIR}/../PanguTriangleShaders.cmake")
    if(IOS)
        if(NOT projectAssetStage)
            set(projectShaderRoot "${PANGU_PROJECT_OWNER_BUILD}/Bin/${PANGU_PROJECT_NAME}.app/CompiledShaders")
        endif()
    elseif(PANGU_LINK_MODE STREQUAL Monolithic)
        set(projectShaderRoot "${PANGU_PROJECT_OWNER_BUILD}/Bin/CompiledShaders")
    endif()
    if(projectShaderInputs)
        set(projectShaderOptions)
        if(EXISTS "${PANGU_PROJECT_OWNER_SOURCE}/Shaders/FSL/retained-scene.list")
            list(APPEND projectShaderOptions RETAINED_SCENE_SHADERS)
        endif()
        if(EXISTS "${PANGU_PROJECT_OWNER_SOURCE}/Shaders/FSL/mesh-transform.list")
            list(APPEND projectShaderOptions MESH_TRANSFORM_SHADERS)
        endif()
        pangu_add_triangle_shaders(
            TARGET "${projectTarget}_Shaders"
            BUILD_ROOT "${PANGU_PROJECT_OWNER_BUILD}"
            PROJECT_SOURCE "${PANGU_PROJECT_OWNER_SOURCE}/Shaders/FSL"
            ${projectShaderOptions}
        )
    endif()
    if(projectDesktopEditor)
        pangu_add_triangle_shaders(
            TARGET "${projectTarget}_OverlayShaders"
            BUILD_ROOT "${PANGU_PROJECT_OWNER_BUILD}"
            OVERLAY_SHADERS
        )
    endif()
    pangu_stage_project_shaders("${projectTarget}" "${projectShaderRoot}")
    cmake_path(GET projectShaderRoot PARENT_PATH resourceDirectory)
    set(projectAssetRoot "${resourceDirectory}/CompiledAssets")
    if(NOT projectAssetStage)
        pangu_render_asset_stage_script("${projectTarget}" "${projectAssetRoot}" Development stageAssets)
        get_property(assetInitializers TARGET "${projectTarget}" PROPERTY PANGU_ASSET_INITIALIZERS)
    endif()
endif()
if(ANDROID OR IOS)
    set(mobileIncludes "")
    set(mobileCandidates "")
    foreach(module IN LISTS projectModules selected)
        get_target_property(binding "${module}" PANGU_META_MODULE_BINDING)
        string(JSON symbol GET "${binding}" id_symbol)
        string(JSON header GET "${binding}" identity_header)
        string(APPEND mobileIncludes "#include <${header}>\n")
        if(PANGU_LINK_MODE STREQUAL Modular)
            set(pathArgument "\"$<TARGET_FILE_NAME:${module}>\"")
            if(IOS)
                string(JSON pathArgument GET "${binding}" query_symbol)
                string(JSON queryHeader GET "${binding}" query_header)
                if(NOT queryHeader STREQUAL header)
                    string(APPEND mobileIncludes "#include <${queryHeader}>\n")
                endif()
            endif()
            string(
                APPEND mobileCandidates
                "modules.emplace_back(module::SharedModuleCandidate{.ExpectedId = ${symbol}, .Path = modulePath(${pathArgument})});\n"
            )
        endif()
    endforeach()
    set(mobileShaderFiles)
    if(TARGET "${projectTarget}_Shaders")
        get_property(mobileShaderFiles TARGET "${projectTarget}_Shaders" PROPERTY PANGU_SHADER_FILES)
    endif()
    list(TRANSFORM mobileShaderFiles PREPEND "\"")
    list(TRANSFORM mobileShaderFiles APPEND "\"")
    list(JOIN mobileShaderFiles "," mobileShaders)
    if(NOT projectAssetStage)
        string(HEX "${desktopSettingsJson}" mobileSettingsHex)
        string(REGEX REPLACE "(..)" "0x\\1," mobileSettingsBytes "${mobileSettingsHex}")
    endif()
    configure_file("${CMAKE_CURRENT_LIST_DIR}/MobileGameConfig.h.in" MobileGameConfig.in.h @ONLY)
    file(
        GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/MobileGameConfig.h"
        INPUT "${CMAKE_CURRENT_BINARY_DIR}/MobileGameConfig.in.h"
    )
    set(mobileConfigDir "${CMAKE_CURRENT_BINARY_DIR}")
endif()
if(ANDROID)
    set(hostTarget "${PANGU_PROJECT_NAME}GameHost")
    if(PANGU_ANDROID_PROJECT)
        file(REAL_PATH "${PANGU_ANDROID_PROJECT}" packageProject)
        file(REAL_PATH "${PANGU_PROJECT_OWNER_SOURCE}" projectDirectory)
        if(packageProject STREQUAL projectDirectory)
            set(hostTarget PanguPackagedGame)
        endif()
    endif()
    add_library("${hostTarget}" SHARED "${CMAKE_CURRENT_LIST_DIR}/../../Source/Runtime/ProjectHost/AndroidGame.cpp")
    if(projectAssetStage)
        _pangu_attach_stage_startup("${hostTarget}")
        target_sources("${hostTarget}" PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../Source/Runtime/ProjectHost/GameInputAssets.cpp")
    else()
        _pangu_attach_desktop_settings("${hostTarget}")
    endif()
    target_include_directories("${hostTarget}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(
        "${hostTarget}"
        PRIVATE
            PanguBuildOptions
            Pangu::EngineHost
            ThirdParty::NlohmannJson
            ${projectModules}
            ${selected}
    )
    _pangu_attach_graphics_platform("${hostTarget}" ON OFF)
    if(PANGU_ANDROID_PRESENTATION_PROBE AND hostTarget STREQUAL PanguPackagedGame)
        set(engineRoot "${CMAKE_CURRENT_LIST_DIR}/../..")
        file(REAL_PATH "${engineRoot}/Projects/OriginGame" originGameSource)
    endif()
    if(PANGU_ANDROID_PRESENTATION_PROBE AND hostTarget STREQUAL PanguPackagedGame AND
       projectDirectory STREQUAL originGameSource)
        if(NOT EXISTS "${engineRoot}/Tests/Window/Android/DoorObserver.cpp")
            message(FATAL_ERROR "The OriginGame door observer requires the Engine tests source tree.")
        endif()
        target_sources("${hostTarget}EngineEntry" PRIVATE "${engineRoot}/Tests/Window/Android/DoorObserver.cpp")
        target_compile_definitions("${hostTarget}EngineEntry" PRIVATE PG_ANDROID_DOOR_OBSERVER)
        target_include_directories(
            "${hostTarget}EngineEntry"
            PRIVATE
                "${engineRoot}/Source/Runtime/Application/Private"
                "${PANGU_PROJECT_OWNER_SOURCE}/Source/OriginGame"
        )
    endif()
    if(PANGU_LINK_MODE STREQUAL Monolithic)
        pangu_meta_host_catalog(
            TARGET "${hostTarget}"
            MODULES
                ${projectModules}
                ${selected}
        )
        target_compile_definitions("${hostTarget}" PRIVATE PG_PROJECT_STATIC_CATALOG)
    endif()
    add_dependencies("${hostTarget}" "${projectTarget}_StageShaders")
    if(NOT projectAssetStage)
        add_dependencies("${hostTarget}" "${projectTarget}_StageAssets")
    endif()
    add_dependencies("${projectTarget}" "${hostTarget}")
    if(projectAssetStage)
        if(NOT hostTarget STREQUAL PanguPackagedGame)
            message(FATAL_ERROR "Android asset Stage requires the packaged Game target")
        endif()
        pangu_configure_android_asset_stage("${projectTarget}" "${projectShaderRoot}")
    elseif(hostTarget STREQUAL PanguPackagedGame)
        file(GENERATE OUTPUT "${PANGU_ANDROID_ASSET_ROOT}/ShaderRoot.txt" CONTENT "${projectShaderRoot}")
        file(GENERATE OUTPUT "${PANGU_ANDROID_ASSET_ROOT}/AssetRoot.txt" CONTENT "${projectAssetRoot}")
        configure_file("${PANGU_PROJECT_OWNER_BUILD}/Generated/AssetDeployment/Development/Outputs.txt"
            "${PANGU_ANDROID_ASSET_ROOT}/AssetFiles.txt" COPYONLY)
        get_property(mappingSources TARGET "${projectTarget}" PROPERTY PANGU_INPUT_MAPPING_SOURCES)
        list(JOIN mappingSources "\n" mappingLines)
        file(CONFIGURE OUTPUT "${PANGU_ANDROID_ASSET_ROOT}/InputSources.txt" CONTENT "@mappingLines@" @ONLY NEWLINE_STYLE LF)
    endif()
endif()
if(PANGU_LINK_MODE STREQUAL Modular)
    pangu_project_run_manifest(
        "${projectTarget}"
        ${projectModules}
        ${selected}
    )
endif()
if(IOS OR (projectGraphicsHost AND PANGU_LINK_MODE STREQUAL Monolithic))
    set(hostTarget "${PANGU_PROJECT_NAME}GameHost")
    pangu_add_linked_project_host("${hostTarget}" "${gameTarget}" "${game}" ${selected})
    add_dependencies("${projectTarget}" "${hostTarget}")
    if(IOS AND projectAssetStage)
        pangu_add_ios_asset_stage("${projectTarget}" "${hostTarget}" "${projectShaderRoot}")
    endif()
endif()
if(projectGraphicsHost AND PANGU_TARGET_KIND STREQUAL Game)
    if(PANGU_LINK_MODE STREQUAL Modular)
        set(hostTarget PanguProjectHost)
    else()
        pangu_project_run_manifest(
            "${projectTarget}"
            ${projectModules}
            ${selected}
        )
    endif()
    pangu_deploy_project_game(
        "${projectTarget}"
        "${hostTarget}"
        ${projectModules}
        ${selected}
    )
endif()
include("${PANGU_PROJECT_OWNER_SOURCE}/cmake/PanguProject/Project.cmake" OPTIONAL)
