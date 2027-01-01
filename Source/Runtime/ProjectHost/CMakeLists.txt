cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/PanguPlatform.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/PanguRuntimeDeployment.cmake")
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Pangu Project hosts require Clang; found '${CMAKE_CXX_COMPILER_ID}'.")
endif()
if(NOT projectHostTarget)
    set(projectHostTarget PanguProjectHost)
endif()
if(PANGU_PROJECT_CONSUMER AND projectGraphicsHost AND PANGU_LINK_MODE STREQUAL Monolithic AND projectGameTarget)
    add_executable("${projectHostTarget}")
    # Agility 的 EXE 导出与 CRT 启动入口都须保留，包括没有普通 C++ 调用边的对象。
    target_link_libraries("${projectHostTarget}" PRIVATE "$<LINK_LIBRARY:WHOLE_ARCHIVE,PanguGameHostSupport>")
    foreach(property IN ITEMS PANGU_GRAPHICS_RUNTIME_FILES PANGU_AGILITY_RUNTIME_FILES)
        get_property(files TARGET PanguGameHostSupport PROPERTY "${property}")
        set_property(TARGET "${projectHostTarget}" PROPERTY "${property}" "${files}")
    endforeach()
    set(importedGameHost ON)
elseif(IOS AND projectGameTarget)
    add_executable("${projectHostTarget}" MACOSX_BUNDLE IOSApplication.mm)
    if(projectAssetStage)
        target_sources("${projectHostTarget}" PRIVATE GameInputAssets.cpp)
        _pangu_attach_stage_startup("${projectHostTarget}")
        set(hostRoot "${hostRoot}/Generated/AssetStage/Native")
    endif()
    add_dependencies("${projectHostTarget}" "${projectTarget}_StageShaders")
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
            Pangu::Window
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
    if(WIN32 AND PANGU_LINK_MODE STREQUAL "Monolithic")
        # 保留 Agility SDK 的 EXE 导出，避免同名导入库覆盖业务静态库。
        target_link_options("${projectHostTarget}" PRIVATE "LINKER:/NOIMPLIB")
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
        PG_PROJECT_LAYOUT="${PANGU_TARGET_KIND}/${PANGU_LINK_MODE}/${CMAKE_BUILD_TYPE}"
        PG_PROJECT_PLATFORM="${platform}"
)
if(((WIN32 OR LINUX OR (APPLE AND NOT IOS)) AND projectGraphicsHost)
    OR (PANGU_TARGET_KIND STREQUAL Editor AND TARGET PanguSceneEditorFrontend))
    target_link_libraries("${projectHostTarget}" PRIVATE Pangu::Window)
    if(importedGameHost)
        # 此目标只编译 LinkedGame.cpp，入口和 Stage 宿主装配已经在 GameHostSupport 中。
        target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_DESKTOP_SETTINGS)
        target_include_directories("${projectHostTarget}" PRIVATE "../Window/Public" "../Input/Public")
    else()
        _pangu_attach_desktop_settings("${projectHostTarget}")
    endif()
endif()
if(projectGraphicsHost AND NOT importedGameHost)
    _pangu_attach_stage_startup("${projectHostTarget}")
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
        if(NOT IOS)
            set(shaderInitializers " {}")
            if(linkedShaderFiles)
                list(TRANSFORM linkedShaderFiles PREPEND "                \"")
                list(TRANSFORM linkedShaderFiles APPEND "\",")
                list(JOIN linkedShaderFiles "\n" shaderLines)
                set(shaderInitializers "\n            {\n${shaderLines}\n            }")
            endif()
            pangu_configure_linked_game("${CMAKE_CURRENT_BINARY_DIR}/LinkedGame.cpp")
            target_sources("${projectHostTarget}" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/LinkedGame.cpp")
            target_include_directories("${projectHostTarget}" PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
            target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_LINKED_GAME)
        endif()
    endif()
    target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_STATIC_CATALOG)
endif()
if(projectGraphicsHost OR PANGU_LINK_MODE STREQUAL Modular OR (IOS AND projectGameTarget))
    target_link_libraries("${projectHostTarget}" PRIVATE ThirdParty::NlohmannJson)
endif()
if(PANGU_LINK_MODE STREQUAL Modular)
    target_link_libraries("${projectHostTarget}" PRIVATE ThirdParty::TomlPlusPlus)
    if(PANGU_TARGET_KIND STREQUAL "Editor" AND TARGET PanguSceneEditorCore)
        target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_EDITOR_SCENE)
        target_link_libraries("${projectHostTarget}" PRIVATE PanguSceneEditorCore)
        if(TARGET PanguSceneEditorFrontend)
            pangu_attach_preview_tools(PanguSceneEditorFrontend)
            if(NOT projectGraphicsHost)
                _pangu_attach_stage_startup("${projectHostTarget}")
                target_sources("${projectHostTarget}" PRIVATE GameInputAssets.cpp)
            endif()
            target_sources("${projectHostTarget}" PRIVATE EditorStage.cpp)
            target_compile_definitions("${projectHostTarget}" PRIVATE PG_PROJECT_DESKTOP_EDITOR)
            set(editorLoop "../../Editor/SceneEditor/Frontend/SceneEditorWindow.cpp")
            target_sources("${projectHostTarget}" PRIVATE "${editorLoop}")
            target_link_libraries("${projectHostTarget}" PRIVATE PanguSceneEditorFrontend)
            if(WIN32)
                _pangu_stage_win32_graphics_runtime("${projectHostTarget}")
            elseif(APPLE AND NOT IOS)
                if(NOT CMAKE_OBJCXX_COMPILER_ID STREQUAL "Clang")
                    message(FATAL_ERROR "PanguEditor requires Clang Objective-C++ on macOS.")
                endif()
                set_source_files_properties(ProjectLaunch.cpp "${editorLoop}" PROPERTIES LANGUAGE OBJCXX)
                target_compile_options("${projectHostTarget}" PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
                set_target_properties("${projectHostTarget}" PROPERTIES OBJCXX_STANDARD 23
                    OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
            endif()
        endif()
    endif()
    if(IOS AND projectGameTarget)
        target_link_libraries("${projectHostTarget}" PRIVATE ${projectHostModules})
    endif()
endif()
pangu_stage_host_runtime(TARGET "${projectHostTarget}" APPLICATION)
