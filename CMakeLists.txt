cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(
        FATAL_ERROR
        "Configure PanguEngine as a standalone Engine producer. Projects use cmake/ProjectConsumer or Templates/PanguProject."
    )
endif()

include(cmake/PanguBuildLayout.cmake)
include(cmake/ValidateBuildEnvironment.cmake)
include(cmake/PanguBuildLauncher.cmake)
_pangu_initialize_engine_launcher()
project(
    PanguEngine
    LANGUAGES
        C
        CXX
)
pangu_claim_standalone_engine_config_root()
pangu_check_engine_graph()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/Platform/Common/BuildOptions.cmake)
include(cmake/PanguPlatform.cmake)
include(cmake/PanguLinkMode.cmake)
pangu_initialize_link_mode()
if((ANDROID OR IOS) AND EXISTS "${CMAKE_BINARY_DIR}/EngineBuildIdentity.cmake")
    set(PANGU_ENGINE_PRODUCER ON)
    include(cmake/PanguSharedHost.cmake)
    pangu_check_published_producer_environment()
endif()
pangu_initialize_build_layout()
include(cmake/PanguRuntimeDeployment.cmake)
include(cmake/PanguApplication.cmake)
include(cmake/Platform/Common/Module.cmake)

if(APPLE)
    _pangu_enable_apple_graphics_languages()
endif()

option(PANGU_BUILD_BENCHMARKS "Build native performance benchmarks" OFF)
option(PANGU_BUILD_META_BENCHMARKS "Build generated metadata access benchmarks" OFF)
set(flecsAssertBenchmarks OFF)
if(
    PANGU_BUILD_BENCHMARKS
    AND NOT CMAKE_CROSSCOMPILING
    AND PANGU_LINK_MODE
        STREQUAL
        "Monolithic"
    AND CMAKE_BUILD_TYPE
        STREQUAL
        "Release"
)
    set(flecsAssertBenchmarks ON)
endif()

block(
    SCOPE_FOR
        VARIABLES
    PROPAGATE
        CMAKE_ARCHIVE_OUTPUT_DIRECTORY
        CMAKE_LIBRARY_OUTPUT_DIRECTORY
        CMAKE_RUNTIME_OUTPUT_DIRECTORY
)
    pangu_owned_build_root(engineBuildRoot engine)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${engineBuildRoot}/Lib")
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${engineBuildRoot}/Bin")
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${engineBuildRoot}/Bin")
endblock()
foreach(
    directory
    IN
    ITEMS
        Source/ThirdParty/NlohmannJson
        Source/ThirdParty/TomlPlusPlus
        Source/ThirdParty/Fmt
        Source/ThirdParty/Spdlog
        Source/ThirdParty/Flecs
        Source/ThirdParty/Taskflow
        Source/Runtime/Foundation
        Source/Runtime/Log
        Source/Runtime/Module
        Source/Runtime/Task
        Source/Runtime/Asset
        Source/Runtime/Input
        Source/Runtime/EngineHost
        Source/Runtime/ECS
)
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/${directory}"
        OWNER engine
        RELATIVE_BINARY_DIR "${directory}"
    )
endforeach()

include(CTest)
if(NOT BUILD_TESTING)
    # CMake 不会在关闭测试时覆盖旧注册，清空根入口以避免复用构建树时暴露旧测试。
    file(WRITE "${CMAKE_BINARY_DIR}/CTestTestfile.cmake" "# Testing disabled\n")
endif()
option(PANGU_BUILD_ENGINE_TESTS "Build PanguEngine's own CTest targets" ON)
unset(PANGU_VALIDATE_TOOLCHAIN CACHE)
include(cmake/PanguTesting.cmake)
if(NOT CMAKE_CROSSCOMPILING)
    pangu_require_full_testing(OWNER engine)
endif()
# Engine 核心和 Engine 根下 Plugin 共用此策略。
pangu_test_context(OWNER engine ENABLED "${PANGU_BUILD_ENGINE_TESTS}")

if(WIN32 OR ANDROID OR (IOS AND PANGU_TARGET_KIND STREQUAL "Game")
    OR ((LINUX OR (APPLE AND NOT IOS)) AND (PANGU_TARGET_KIND STREQUAL "Game"
    OR (PANGU_TARGET_KIND STREQUAL "Editor" AND PANGU_LINK_MODE STREQUAL "Modular")
    OR (BUILD_TESTING AND PANGU_BUILD_ENGINE_TESTS))))
    pangu_add_owned_subdirectory(SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source/Runtime/Window"
        OWNER engine RELATIVE_BINARY_DIR Source/Runtime/Window EXCLUDE_FROM_ALL)
endif()

set(PANGU_ENGINE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
include(cmake/PanguPlugins.cmake)
set(PANGU_ENABLED_PLUGINS "" CACHE STRING "Enabled source Plugin IDs")
if(NOT "$ENV{PANGU_ENGINE_PROJECT_REQUEST}" STREQUAL "1")
    # 独立配置读取 Engine 自己的插件选择，清除上次 Project 留在缓存中的请求。
    unset(PANGU_ENGINE_PLUGINS CACHE)
    unset(PANGU_ENGINE_MODULES CACHE)
    unset(PANGU_ENGINE_META_REQUESTS CACHE)
endif()
if(DEFINED PANGU_ENGINE_PLUGINS)
    set(enginePlugins "${PANGU_ENGINE_PLUGINS}")
else()
    set(enginePlugins "${PANGU_ENABLED_PLUGINS}")
endif()
if(NOT "${enginePlugins}" STREQUAL "" AND (NOT (ANDROID OR IOS) OR PANGU_ENGINE_PRODUCER))
    include(cmake/PanguEngineSdk.cmake)
    set(panguCapturePluginSdks ON)
    variable_watch(CMAKE_CURRENT_LIST_DIR _pangu_capture_plugin_sdks)
endif()
pangu_add_enabled_plugins(ENGINE_ROOT "${PANGU_ENGINE_SOURCE_DIR}" ENABLED ${enginePlugins})
unset(panguCapturePluginSdks)
include(cmake/PanguProjects.cmake)
if((WIN32 OR LINUX OR (APPLE AND NOT IOS)) AND NOT ANDROID
    AND (PANGU_TARGET_KIND STREQUAL "Editor" OR (BUILD_TESTING AND PANGU_BUILD_ENGINE_TESTS)))
    pangu_add_owned_subdirectory(
        SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Source/Editor/SceneEditor"
        OWNER engine
        RELATIVE_BINARY_DIR Source/Editor/SceneEditor
    )
endif()
if(PANGU_LINK_MODE STREQUAL "Modular" AND NOT (ANDROID OR IOS))
    pangu_add_engine_host()
    add_custom_target("Pangu${PANGU_TARGET_KIND}" ALL DEPENDS PanguProjectHost)
else()
    pangu_require_game_application()
    if(PANGU_LINK_MODE STREQUAL "Monolithic" AND (WIN32 OR LINUX OR (APPLE AND NOT IOS)))
        pangu_add_monolithic_game_support()
    endif()
    add_custom_target("Pangu${PANGU_TARGET_KIND}" ALL DEPENDS PanguApplication PanguECS)
    if(IOS AND PANGU_TARGET_KIND STREQUAL "Game")
        add_dependencies(PanguGame PanguWindow)
    endif()
endif()
if((WIN32 OR LINUX OR (APPLE AND NOT IOS)) AND PANGU_ENGINE_PRODUCER AND PANGU_TARGET_KIND STREQUAL "Game")
    # 独立消费者按需请求图形入口；纯输入工程的默认生产图无需构建该入口。
    if(PANGU_LINK_MODE STREQUAL "Modular")
        set(graphicsHost PanguProjectHost)
        set_target_properties(PanguGame PROPERTIES EXCLUDE_FROM_ALL ON)
    else()
        set(graphicsHost PanguGameHostSupport)
    endif()
    set_target_properties("${graphicsHost}" PROPERTIES EXCLUDE_FROM_ALL ON)
    if(TARGET "${graphicsHost}EngineEntry")
        set_target_properties("${graphicsHost}EngineEntry" PROPERTIES EXCLUDE_FROM_ALL ON)
    endif()
endif()
if(NOT (ANDROID OR IOS) OR PANGU_ENGINE_PRODUCER)
    include(cmake/PanguSharedHost.cmake)
    pangu_begin_engine_publication()
    set(engineModules Foundation Log Module Task Asset Input EngineHost ECS Renderer Application)
    if(TARGET PanguWindow)
        list(APPEND engineModules Window)
    endif()
    list(TRANSFORM engineModules PREPEND Pangu OUTPUT_VARIABLE engineModuleTargets)
    set(requestedModules ${PANGU_ENGINE_MODULES})
    pangu_resolve_engine_modules(engineRequestedTargets ${requestedModules})
    set(engineExport ON)
endif()

if(BUILD_TESTING AND PANGU_BUILD_ENGINE_TESTS)
    pangu_add_owned_subdirectory(SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Tests" OWNER engine RELATIVE_BINARY_DIR Tests)
endif()

if(engineExport)
    cmake_language(DEFER CALL pangu_export_engine_targets)
endif()

if((PANGU_BUILD_BENCHMARKS OR PANGU_BUILD_META_BENCHMARKS) AND NOT CMAKE_CROSSCOMPILING)
    include(cmake/PanguTestDependencies.cmake)
    pangu_require_googlebenchmark()
    pangu_add_owned_subdirectory(SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Benchmarks" OWNER engine RELATIVE_BINARY_DIR Benchmarks)
endif()
