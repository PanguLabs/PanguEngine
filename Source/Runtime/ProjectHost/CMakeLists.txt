cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/PanguPlatform.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/PanguRuntimeDeployment.cmake")
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Pangu Project hosts require Clang; found '${CMAKE_CXX_COMPILER_ID}'.")
endif()
if(NOT projectHostTarget)
    set(projectHostTarget PanguProjectHost)
endif()
if(IOS AND projectGameTarget)
    add_executable("${projectHostTarget}" MACOSX_BUNDLE IOSApplication.mm)
    target_include_directories(
        "${projectHostTarget}"
        PRIVATE
            "${mobileConfigDir}"
            "../Application/Private"
            "../Renderer/Private"
    )
    target_link_libraries(
        "${projectHostTarget}"
        PRIVATE
            objc
            "-framework UIKit"
            "-framework Foundation"
            "-framework CoreGraphics"
            "-framework QuartzCore"
            "-framework Metal"
    )
    target_compile_options("${projectHostTarget}" PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    set_target_properties(
        "${projectHostTarget}"
        PROPERTIES
            OBJCXX_STANDARD
                23
            OBJCXX_STANDARD_REQUIRED
                ON
            OBJCXX_EXTENSIONS
                OFF
    )
else()
    add_executable(
        "${projectHostTarget}"
        Main.cpp
        ProjectLaunch.cpp
    )
endif()
set(hostOutputName "Pangu${PANGU_TARGET_KIND}")
if(projectGameTarget)
    set(hostOutputName "${PANGU_PROJECT_NAME}")
    if(WIN32)
        # Windows 宿主导出 Agility SDK 标识，链接器生成与程序同名的导入库。
        set_target_properties(
            "${projectHostTarget}"
            PROPERTIES
                ARCHIVE_OUTPUT_DIRECTORY
                    "${hostRoot}/Lib/Host"
        )
    endif()
endif()
set_target_properties(
    "${projectHostTarget}"
    PROPERTIES
        OUTPUT_NAME
            "${hostOutputName}"
        RUNTIME_OUTPUT_DIRECTORY
            "${hostRoot}/Bin"
)
target_link_libraries(
    "${projectHostTarget}"
    PRIVATE
        PanguBuildOptions
        Pangu::EngineHost
)
set(platform "${CMAKE_SYSTEM_NAME}")
if(platform STREQUAL "Darwin")
    set(platform macOS)
endif()
target_compile_definitions(
    "${projectHostTarget}"
    PRIVATE
        PG_PROJECT_HOST_KIND="${PANGU_TARGET_KIND}"
        PG_PROJECT_LAYOUT="${PANGU_TARGET_KIND}/${PANGU_LINK_MODE}/${CMAKE_BUILD_TYPE}/${hostContext}"
        PG_PROJECT_PLATFORM="${platform}"
)
if(projectGraphicsHost)
    _pangu_attach_graphics_platform("${projectHostTarget}" ON OFF)
    target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_GRAPHICS_HOST)
    target_include_directories("${projectHostTarget}" PRIVATE "../Application/Private")
endif()
if(TARGET Pangu::Application)
    target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_HAS_APPLICATION)
    if(NOT projectGraphicsHost)
        target_link_libraries("${projectHostTarget}" PRIVATE Pangu::Application)
        _pangu_set_platform_graphics_runtime_files("${projectHostTarget}")
    endif()
endif()
if(PANGU_LINK_MODE STREQUAL "Monolithic")
    if(projectHostModules)
        pangu_meta_host_catalog(TARGET "${projectHostTarget}" MODULES ${projectHostModules})
    else()
        pangu_meta_host_catalog(TARGET "${projectHostTarget}")
    endif()
    if(projectGameTarget)
        target_link_libraries("${projectHostTarget}" PRIVATE ${projectHostModules})
        set(linkedShaderFiles)
        if(TARGET "${projectTarget}_Shaders")
            get_property(linkedShaderFiles TARGET "${projectTarget}_Shaders" PROPERTY PANGU_SHADER_FILES)
        endif()
        list(TRANSFORM linkedShaderFiles PREPEND "\"")
        list(TRANSFORM linkedShaderFiles APPEND "\"")
        list(JOIN linkedShaderFiles "," shaderInitializers)
        target_compile_definitions(
            "${projectHostTarget}"
            PRIVATE
                PG_PROJECT_LINKED_NAME="${PANGU_PROJECT_NAME}"
                PG_PROJECT_LINKED_GAME_NAME="${projectGameModule}"
                PG_PROJECT_LINKED_GAME_HEADER="${projectGameModule}Module.h"
                "PG_PROJECT_LINKED_SHADER_FILES=${shaderInitializers}"
                PG_PROJECT_LINKED_GAME_ID=pg::project::${projectGameModule}::kModuleId
        )
    endif()
    target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_STATIC_CATALOG)
endif()
if(projectGraphicsHost OR PANGU_LINK_MODE STREQUAL Modular)
    target_link_libraries("${projectHostTarget}" PRIVATE ThirdParty::NlohmannJson)
endif()
if(PANGU_LINK_MODE STREQUAL Modular)
    target_link_libraries("${projectHostTarget}" PRIVATE ThirdParty::TomlPlusPlus)
    if(IOS AND projectGameTarget)
        target_link_libraries("${projectHostTarget}" PRIVATE ${projectHostModules})
    endif()
endif()
pangu_stage_host_runtime(TARGET "${projectHostTarget}" APPLICATION)
