include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/PanguTriangleShaders.cmake")

macro(_pangu_enable_apple_graphics_languages)
    if(NOT CMAKE_OBJC_COMPILER_ID OR NOT CMAKE_OBJCXX_COMPILER_ID)
        set(CMAKE_OBJC_COMPILER "${CMAKE_C_COMPILER}")
        set(CMAKE_OBJCXX_COMPILER "${CMAKE_CXX_COMPILER}")
        enable_language(
            OBJC
            OBJCXX
        )
    endif()
endmacro()

function(pangu_require_graphics_renderer)
    if(TARGET Pangu::Renderer)
        return()
    endif()
    if(NOT WIN32 AND NOT APPLE AND NOT ANDROID AND NOT LINUX)
        message(FATAL_ERROR "Pangu Renderer currently requires Win32, Linux, Apple or Android")
    endif()
    set(engineSource "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/..")
    if(NOT TARGET ThirdParty::TheForge)
        pangu_add_owned_subdirectory(
            SOURCE_DIR "${engineSource}/Source/ThirdParty/TheForge"
            OWNER engine
            RELATIVE_BINARY_DIR Source/ThirdParty/TheForge
            EXCLUDE_FROM_ALL
        )
    endif()
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${engineSource}/Source/Runtime/Renderer"
        OWNER engine
        RELATIVE_BINARY_DIR Source/Runtime/Renderer
        EXCLUDE_FROM_ALL
    )
endfunction()

function(pangu_require_game_application)
    if(TARGET Pangu::Application)
        return()
    endif()
    pangu_require_graphics_renderer()
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Application"
        OWNER engine
        RELATIVE_BINARY_DIR Source/Runtime/Application
        EXCLUDE_FROM_ALL
    )
endfunction()

function(_pangu_stage_win32_graphics_runtime targetName)
    get_property(sdkVersion TARGET TheForge PROPERTY PANGU_D3D12_AGILITY_SDK_VERSION)
    set(agilityEntry
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Application/Private/Platform/Win32Agility.cpp"
    )
    set_property(
        SOURCE
            "${agilityEntry}"
            TARGET_DIRECTORY
            "${targetName}"
        PROPERTY
            COMPILE_DEFINITIONS
                D3D12_AGILITY_SDK_VERSION=${sdkVersion}
    )
    target_sources("${targetName}" PRIVATE "${agilityEntry}")

    _pangu_set_platform_graphics_runtime_files("${targetName}")
    get_property(agilityFiles TARGET TheForge PROPERTY PANGU_D3D12_AGILITY_FILES)
    set_property(
        TARGET
            "${targetName}"
        PROPERTY
            PANGU_AGILITY_RUNTIME_FILES
                "${agilityFiles}"
    )
endfunction()

function(_pangu_require_wayland)
    if(NOT TARGET ThirdParty::WaylandWindow)
        pangu_add_owned_subdirectory(
            SOURCE_DIR "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/ThirdParty/WaylandWindow"
            OWNER engine
            RELATIVE_BINARY_DIR Source/ThirdParty/WaylandWindow
            EXCLUDE_FROM_ALL
        )
    endif()
endfunction()

function(_pangu_set_graphics_runtime_files targetName fileProperty)
    get_property(runtimeFiles TARGET TheForge PROPERTY "${fileProperty}")
    set_property(
        TARGET
            "${targetName}"
        PROPERTY
            PANGU_GRAPHICS_RUNTIME_FILES
                "${runtimeFiles}"
    )
endfunction()

function(_pangu_set_platform_graphics_runtime_files targetName)
    if(WIN32)
        _pangu_set_graphics_runtime_files("${targetName}" PANGU_D3D12_RUNTIME_FILES)
    elseif(APPLE AND NOT IOS)
        _pangu_set_graphics_runtime_files("${targetName}" PANGU_METAL_RUNTIME_FILES)
    elseif(LINUX)
        _pangu_set_graphics_runtime_files("${targetName}" PANGU_VULKAN_RUNTIME_FILES)
    endif()
endfunction()

# Apple 语言须在应用入口和 Forge 的共同目录作用域启用。
if(APPLE AND NOT IOS)
    macro(pangu_add_application)
        cmake_parse_arguments(
            panguApplication
            "TRIANGLE_SHADERS;INDEXED_MESH;MESH_TRANSFORM_SHADERS"
            "KIND;TARGET"
            "SOURCES"
            ${ARGN}
        )
        if(panguApplication_KIND STREQUAL "GRAPHICS")
            _pangu_enable_apple_graphics_languages()
        endif()
        _pangu_parse_application(${ARGN})
    endmacro()
else()
    function(pangu_add_application)
        cmake_parse_arguments(
            PARSE_ARGV 0
            arg
            "TRIANGLE_SHADERS;INDEXED_MESH;MESH_TRANSFORM_SHADERS"
            "TARGET;KIND"
            "SOURCES"
        )
        _pangu_add_application()
    endfunction()
endif()

function(_pangu_parse_application)
    cmake_parse_arguments(
        PARSE_ARGV 0
        arg
        "TRIANGLE_SHADERS;INDEXED_MESH;MESH_TRANSFORM_SHADERS"
        "TARGET;KIND"
        "SOURCES"
    )
    _pangu_add_application()
endfunction()

function(_pangu_add_application)
    if(
        DEFINED
            arg_UNPARSED_ARGUMENTS
        OR DEFINED
            arg_KEYWORDS_MISSING_VALUES
        OR "${arg_TARGET}"
            STREQUAL
            ""
        OR "${arg_SOURCES}"
            STREQUAL
            ""
    )
        message(FATAL_ERROR "pangu_add_application requires TARGET <name> KIND <HEADLESS|GRAPHICS> SOURCES <files...>")
    endif()
    if(NOT arg_KIND MATCHES "^(HEADLESS|GRAPHICS)$")
        message(FATAL_ERROR "Unsupported Pangu Application KIND '${arg_KIND}'; expected HEADLESS or GRAPHICS")
    endif()
    if(arg_TRIANGLE_SHADERS AND NOT arg_KIND STREQUAL "GRAPHICS")
        message(FATAL_ERROR "pangu_add_application TRIANGLE_SHADERS requires KIND GRAPHICS")
    endif()
    if(arg_MESH_TRANSFORM_SHADERS AND NOT arg_KIND STREQUAL "GRAPHICS")
        message(FATAL_ERROR "MESH_TRANSFORM_SHADERS requires KIND GRAPHICS")
    endif()
    if(arg_INDEXED_MESH AND NOT arg_KIND STREQUAL "GRAPHICS")
        message(FATAL_ERROR "pangu_add_application INDEXED_MESH requires KIND GRAPHICS")
    endif()
    if(NOT TARGET Pangu::EngineHost)
        message(FATAL_ERROR "A Pangu Application requires the EngineHost target from the Engine or Project consumer")
    endif()

    set(applicationSource "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Application")
    set(rendererSource "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Renderer")
    if(ANDROID AND arg_KIND STREQUAL "GRAPHICS")
        add_library("${arg_TARGET}" SHARED ${arg_SOURCES})
        set(applicationOutputProperty LIBRARY_OUTPUT_DIRECTORY)
    else()
        add_executable("${arg_TARGET}" ${arg_SOURCES})
        set(applicationOutputProperty RUNTIME_OUTPUT_DIRECTORY)
    endif()
    target_link_libraries(
        "${arg_TARGET}"
        PRIVATE
            PanguBuildOptions
            Pangu::EngineHost
    )

    pangu_owned_build_root(projectBuildRoot project)
    set(applicationOutputDirectory "${projectBuildRoot}/Bin/${arg_TARGET}")
    # 运行库按目录部署，应用使用独立目录以避免将同一 Project 的其他应用依赖合入。
    set_target_properties(
        "${arg_TARGET}"
        PROPERTIES
            "${applicationOutputProperty}"
                "${applicationOutputDirectory}"
    )
    if(arg_KIND STREQUAL "GRAPHICS")
        _pangu_attach_graphics_platform("${arg_TARGET}" OFF "${arg_INDEXED_MESH}")
        if(arg_TRIANGLE_SHADERS OR arg_MESH_TRANSFORM_SHADERS)
            set(shaderOptions)
            if(arg_MESH_TRANSFORM_SHADERS)
                set(shaderOptions MESH_TRANSFORM_SHADERS)
            endif()
            set(shaderTarget "${arg_TARGET}TriangleShaders")
            if(ANDROID)
                pangu_add_triangle_shaders(TARGET "${shaderTarget}" BUILD_ROOT "${projectBuildRoot}" ${shaderOptions})
            else()
                _pangu_runtime_output_directory(runtimeDirectory "${arg_TARGET}")
                pangu_add_triangle_shaders(
                    TARGET "${shaderTarget}"
                    BUILD_ROOT "${projectBuildRoot}"
                    DEPLOY_DIRECTORY "${runtimeDirectory}/CompiledShaders"
                    ${shaderOptions}
                )
            endif()
            add_dependencies("${arg_TARGET}" "${shaderTarget}")
        endif()
    else()
        target_sources("${arg_TARGET}" PRIVATE "${applicationSource}/Private/HeadlessMain.cpp")
        target_include_directories(
            "${arg_TARGET}"
            PRIVATE
                "${applicationSource}/Public"
                "${rendererSource}/Public"
        )
    endif()
    pangu_stage_host_runtime(TARGET "${arg_TARGET}" APPLICATION)
endfunction()

function(_pangu_attach_graphics_platform targetName projectHost indexedMesh)
    set(applicationSource "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Application")
    set(rendererSource "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Renderer")
    set(entryTarget "${targetName}EngineEntry")
    if(APPLE AND NOT IOS AND projectHost)
        # ProjectHost 提供 main，Game 直接使用桌面窗口与事件队列。
        pangu_require_game_application()
        set_source_files_properties(
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost/ProjectLaunch.cpp"
            PROPERTIES LANGUAGE OBJCXX
        )
        pangu_attach_desktop_adapter("${targetName}" GAME)
        _pangu_set_platform_graphics_runtime_files("${targetName}")
        return()
    endif()
    if(WIN32)
        set(platformEntry Win32.cpp)
        set(platformLink user32 Pangu::Window)
    elseif(ANDROID)
        set(platformEntry Android.cpp)
        set(platformLink
            Pangu::Window
            android
            log
        )
    elseif(APPLE AND NOT IOS)
        set(platformEntry MacApplication.mm)
        find_library(platformLink AppKit REQUIRED NO_CACHE)
        list(APPEND platformLink Pangu::Window)
    elseif(LINUX)
        set(platformEntry Wayland.cpp)
        set(platformLink Pangu::Window)
    else()
        message(FATAL_ERROR "Pangu graphical Application has no entry point for ${CMAKE_SYSTEM_NAME}")
    endif()
    pangu_require_game_application()
    add_library("${entryTarget}" OBJECT "${applicationSource}/Private/Platform/${platformEntry}")
    if(projectHost AND NOT ANDROID)
        target_compile_definitions("${entryTarget}" PRIVATE PG_PROJECT_GRAPHICS_HOST)
    endif()
    if(indexedMesh)
        target_compile_definitions("${entryTarget}" PRIVATE PG_APPLICATION_INDEXED_MESH)
    endif()
    target_link_libraries(
        "${entryTarget}"
        PRIVATE
            PanguBuildOptions
            Pangu::EngineHost
            Pangu::Application
            ${platformLink}
    )
    target_include_directories(
        "${entryTarget}"
        PRIVATE
            "${applicationSource}/Public"
            "${rendererSource}/Private"
    )
    if(WIN32)
        target_compile_definitions(
            "${entryTarget}"
            PRIVATE
                NOMINMAX
                WIN32_LEAN_AND_MEAN
                UNICODE
                _UNICODE
        )
        _pangu_stage_win32_graphics_runtime("${targetName}")
    endif()
    if(WIN32 OR LINUX)
        if(projectHost)
            pangu_attach_desktop_adapter("${targetName}" GAME)
        else()
            pangu_attach_desktop_adapter("${entryTarget}" FIXTURE)
            if(WIN32)
                target_link_libraries("${targetName}" PRIVATE imm32 xinput)
            endif()
        endif()
    elseif(ANDROID)
        set(nativeAppGlue "${CMAKE_ANDROID_NDK}/sources/android/native_app_glue")
        if(projectHost)
            target_include_directories("${targetName}" PRIVATE "${applicationSource}/Private" "${rendererSource}/Private")
            target_include_directories("${targetName}" SYSTEM PRIVATE "${nativeAppGlue}")
        else()
            target_sources("${entryTarget}" PRIVATE "${applicationSource}/Private/Platform/Android/FixtureMain.cpp")
        endif()
        target_sources("${entryTarget}" PRIVATE "${nativeAppGlue}/android_native_app_glue.c")
        target_include_directories("${entryTarget}" SYSTEM PRIVATE "${nativeAppGlue}")
        set_property(
            TARGET
                "${entryTarget}"
            PROPERTY
                POSITION_INDEPENDENT_CODE
                    ON
        )
    elseif(APPLE AND NOT IOS)
        pangu_attach_desktop_adapter("${entryTarget}" FIXTURE)
    endif()
    if(NOT WIN32)
        _pangu_set_platform_graphics_runtime_files("${targetName}")
    endif()
    target_link_libraries(
        "${targetName}"
        PRIVATE
            "$<BUILD_LOCAL_INTERFACE:${entryTarget}>"
            Pangu::Application
            ${platformLink}
    )
endfunction()

function(pangu_attach_linux_gamepad target)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Platform/Linux/WaylandDependencies.cmake")
    _pangu_require_linux_gamepad()
    set(desktop "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/Application/Private/Desktop")
    target_sources("${target}" PRIVATE "${desktop}/LinuxGamepad.cpp")
    target_include_directories("${target}" PRIVATE "${desktop}")
    target_link_libraries("${target}" PRIVATE PkgConfig::PanguLinuxGamepad)
endfunction()

function(pangu_attach_macos_input target)
    set(runtime "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime")
    set(desktop "${runtime}/Application/Private/Desktop")
    find_library(foundation Foundation REQUIRED NO_CACHE)
    find_library(gameController GameController REQUIRED NO_CACHE)
    target_sources("${target}" PRIVATE "${desktop}/DesktopEvents.cpp" "${desktop}/GamepadPump.cpp"
        "${desktop}/MacGamepad.mm" "${desktop}/MacKeyboard.cpp" "${desktop}/MacPointer.cpp" "${desktop}/MacText.cpp")
    target_include_directories("${target}" PRIVATE "${desktop}" "${desktop}/Mac" "${runtime}/Window/Private/Mac")
    target_link_libraries("${target}" PRIVATE Pangu::Window Pangu::Input "${foundation}" "${gameController}")
    target_compile_options("${target}" PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    set_target_properties("${target}" PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
endfunction()

function(pangu_attach_desktop_adapter target)
    if(NOT (WIN32 OR LINUX OR (APPLE AND NOT IOS)))
        return()
    endif()
    set(runtime "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime")
    set(desktop "${runtime}/Application/Private/Desktop")
    if(ARGV1 STREQUAL "GAME" OR ARGV1 STREQUAL "FIXTURE")
        if(APPLE AND NOT IOS)
            set_source_files_properties("${desktop}/DesktopGame.cpp" PROPERTIES LANGUAGE OBJCXX)
        endif()
        target_sources("${target}" PRIVATE "${desktop}/DesktopGame.cpp")
    endif()
    if(ARGV1 STREQUAL "GAME")
        target_sources("${target}" PRIVATE "${runtime}/ProjectHost/GameInputAssets.cpp")
    endif()
    target_sources("${target}" PRIVATE "${desktop}/WindowController.cpp" "${desktop}/DesktopInput.cpp")
    target_include_directories("${target}" PRIVATE "${desktop}" "${runtime}/Renderer/Private")
    target_link_libraries("${target}" PRIVATE Pangu::Application)
    if(APPLE AND NOT IOS)
        pangu_attach_macos_input("${target}")
        target_sources("${target}" PRIVATE "${desktop}/MacDrawable.cpp")
        return()
    endif()
    target_link_libraries("${target}" PRIVATE Pangu::Window Pangu::Input)
    target_sources("${target}" PRIVATE "${desktop}/DesktopEvents.cpp" "${desktop}/GamepadPump.cpp")
    if(WIN32)
        target_sources("${target}" PRIVATE "${desktop}/Win32Keyboard.cpp" "${desktop}/Win32Pointer.cpp"
            "${desktop}/Win32Text.cpp" "${desktop}/Win32Gamepad.cpp" "${desktop}/Win32Drawable.cpp")
        target_include_directories("${target}" PRIVATE "${desktop}/Win32" "${runtime}/Window/Private/Win32")
        target_compile_definitions("${target}" PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries("${target}" PRIVATE user32 imm32 xinput)
    elseif(LINUX)
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Platform/Linux/WaylandDependencies.cmake")
        _pangu_require_linux_desktop_keyboard()
        pangu_attach_linux_gamepad("${target}")
        target_sources("${target}" PRIVATE "${desktop}/WaylandKeyboard.cpp" "${desktop}/WaylandPointer.cpp"
            "${desktop}/WaylandText.cpp" "${desktop}/WaylandDrawable.cpp")
        target_include_directories("${target}" PRIVATE "${runtime}/Window/Private/Wayland")
        target_link_libraries("${target}" PRIVATE PkgConfig::PanguXkbCommon)
    endif()
endfunction()

function(_pangu_attach_deployment target)
    set(host "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost")
    target_sources("${target}" PRIVATE
        "${host}/Deployment/Catalog.cpp"
        "${host}/Deployment/CatalogSet.cpp"
        "${host}/Deployment/Entry.cpp"
        "${host}/Deployment/FileSource.cpp"
        "${host}/Deployment/MemberPath.cpp"
    )
    target_include_directories("${target}" PRIVATE "${host}" "${host}/../Input/Public"
        "${host}/../Input/Private/Content" "${host}/../Window/Public")
    target_link_libraries("${target}" PRIVATE ThirdParty::NlohmannJson)
endfunction()

function(_pangu_attach_stage_startup target)
    _pangu_attach_deployment("${target}")
    set(host "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost")
    target_sources("${target}" PRIVATE "${host}/StageStartup.cpp" "${host}/Deployment/AssetSourceAdapter.cpp")
    target_compile_definitions("${target}" PRIVATE PG_PROJECT_STAGE_STARTUP)
    target_link_libraries("${target}" PRIVATE Pangu::ECS Pangu::Input Pangu::Application Pangu::Asset Pangu::Task)
endfunction()

function(_pangu_attach_desktop_settings target)
    set(host "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost")
    target_sources("${target}" PRIVATE "${host}/DesktopLaunch.cpp")
    target_compile_definitions("${target}" PRIVATE PG_PROJECT_DESKTOP_SETTINGS)
    target_include_directories("${target}" PRIVATE "${host}/../Window/Public" "${host}/../Input/Private/Content" "${host}/../Input/Public")
endfunction()

# 最终项目仅提供 Catalog 和项目身份。入口对象及平台装载要求由 Game 生产图编译一次。
function(pangu_add_monolithic_game_support)
    set(host "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/Runtime/ProjectHost")
    add_library(PanguGameHostSupport STATIC "${host}/Main.cpp" "${host}/ProjectLaunch.cpp")
    if(WIN32 OR LINUX OR (APPLE AND NOT IOS))
        _pangu_attach_desktop_settings(PanguGameHostSupport)
        _pangu_attach_stage_startup(PanguGameHostSupport)
    endif()
    _pangu_attach_graphics_platform(PanguGameHostSupport ON OFF)
    target_link_libraries(PanguGameHostSupport PRIVATE PanguBuildOptions Pangu::EngineHost ThirdParty::NlohmannJson)
    target_include_directories(PanguGameHostSupport PRIVATE "${host}/../Application/Private")
    target_compile_definitions(PanguGameHostSupport PRIVATE PG_PROJECT_HOST_KIND="Game" PG_PROJECT_GRAPHICS_HOST
        PG_PROJECT_HAS_APPLICATION PG_PROJECT_STATIC_CATALOG PG_PROJECT_LINKED_GAME)
endfunction()
