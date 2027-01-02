cmake_minimum_required(VERSION 4.0)
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(nativeLinuxToolchain "${CMAKE_CURRENT_LIST_DIR}/../../cmake/Platform/Linux/Toolchain.cmake")
    if(NOT CMAKE_TOOLCHAIN_FILE)
        set(CMAKE_TOOLCHAIN_FILE "${nativeLinuxToolchain}" CACHE FILEPATH "Native Linux build-tool toolchain")
    endif()
    # 旧缓存的 CMakeSystem 可能未记录 Toolchain，仍须在 project 前初始化宿主策略。
    include("${nativeLinuxToolchain}")
endif()
project(PanguBuildTool LANGUAGES CXX)

if(
    CMAKE_HOST_SYSTEM_NAME
        STREQUAL
        "Linux"
    AND (
        NOT CMAKE_CXX_FLAGS
            MATCHES
            "-nostdinc[+][+]"
        OR NOT CMAKE_EXE_LINKER_FLAGS
            MATCHES
            "-stdlib=libc[+][+]"
    )
)
    message(
        FATAL_ERROR
        "PanguBuildTool requires the native Linux libc++ toolchain; use a fresh BuildRoot or reset stale CMAKE_CXX_FLAGS/CMAKE_EXE_LINKER_FLAGS"
    )
endif()

if(
    NOT CMAKE_CXX_COMPILER_ID
        STREQUAL
        "Clang"
    OR NOT CMAKE_CXX_COMPILER_VERSION
        VERSION_GREATER_EQUAL
        "23.0"
    OR CMAKE_CXX_COMPILER_VERSION
        VERSION_GREATER_EQUAL
        "24.0"
)
    message(
        FATAL_ERROR
        "PanguBuildTool requires host Clang 23.x, got ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}"
    )
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/ThirdParty/TomlPlusPlus"
    "${CMAKE_CURRENT_BINARY_DIR}/ThirdParty/TomlPlusPlus"
)

add_library(PanguPluginManifest STATIC Private/PluginManifest.cpp)
target_include_directories(PanguPluginManifest PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Private")
target_link_libraries(PanguPluginManifest PRIVATE ThirdParty::TomlPlusPlus)
target_compile_options(PanguPluginManifest PRIVATE -fno-exceptions)

add_library(
    PanguPluginDiscovery
    STATIC
    Private/PluginDiscovery.cpp
    Private/PluginJson.cpp
    Private/PluginPathInputs.cpp
)
target_link_libraries(PanguPluginDiscovery PUBLIC PanguPluginManifest)
target_compile_options(PanguPluginDiscovery PRIVATE -fno-exceptions)

add_executable(PanguBuildTool Private/Main.cpp)
target_include_directories(PanguBuildTool PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Runtime/Foundation/Public")
target_sources(
    PanguBuildTool
    PRIVATE
        Private/Affected/Command.cpp
        Private/BuildLayout.cpp
        Private/ProjectManifest.cpp
        Private/RawResources.cpp
)
target_link_libraries(
    PanguBuildTool
    PRIVATE
        PanguPluginDiscovery
        ThirdParty::TomlPlusPlus
)
target_compile_options(PanguBuildTool PRIVATE -fno-exceptions)

# 宿主 Ninja 与 CMake 使用独立工具图固定的绝对路径，支持 try_compile 的任意工作目录。
set(PANGU_VALIDATED_STANDALONE_HOST ON)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../Source/ThirdParty/NlohmannJson"
    "${CMAKE_CURRENT_BINARY_DIR}/ThirdParty/NlohmannJson")
add_library(PanguAffectedCore STATIC Private/Affected/Graph.cpp Private/Affected/Selection.cpp)
target_include_directories(PanguAffectedCore PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Private")
target_compile_options(PanguAffectedCore PRIVATE -fno-exceptions)
target_link_libraries(PanguAffectedCore PRIVATE ThirdParty::NlohmannJson)
target_link_libraries(PanguBuildTool PRIVATE PanguAffectedCore)
set(sceneSource "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Runtime/ECS")
add_library(
    PanguSceneCookCore
    STATIC
    "${sceneSource}/Private/Content/PrefabComposition.cpp"
    "${sceneSource}/Private/Content/SceneDocumentCodec.cpp"
    "${sceneSource}/Private/Content/SceneRecipeCodec.cpp"
)
target_include_directories(PanguSceneCookCore PRIVATE "${sceneSource}/Public" "${sceneSource}/Private/Content")
target_compile_options(PanguSceneCookCore PRIVATE -fno-exceptions)
target_link_libraries(PanguSceneCookCore PRIVATE ThirdParty::NlohmannJson)
set(inputSource "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Runtime/Input")
add_library(PanguInputCookCore STATIC
    "${inputSource}/Private/Content/MappingCodec.cpp"
    "${inputSource}/Private/Content/BindingValidation.cpp"
    "${inputSource}/Private/Content/InputRecipe.cpp"
    "${inputSource}/Private/Content/InputIndex.cpp"
)
target_include_directories(PanguInputCookCore PUBLIC "${inputSource}/Public" "${inputSource}/Private/Content"
    PRIVATE "${inputSource}/../Foundation/Public")
target_compile_options(PanguInputCookCore PRIVATE -fno-exceptions)
target_link_libraries(PanguInputCookCore PRIVATE ThirdParty::NlohmannJson)
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Developer/DerivedDataCache"
    "${CMAKE_CURRENT_BINARY_DIR}/Developer/DerivedDataCache"
)
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Developer/AssetTools"
    "${CMAKE_CURRENT_BINARY_DIR}/Developer/AssetTools"
)
set(projectHostSource "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Runtime/ProjectHost")
add_library(PanguBuiltinCook STATIC
    Private/WindowSettings.cpp
    Private/BuiltinBuilder.cpp
    Private/BuiltinCook.cpp
    Private/BuiltinCookCommand.cpp
    Private/RenderDefaults.cpp
    Private/CatalogPolicy.cpp
    Private/CatalogWriter.cpp
    Private/CookCandidate.cpp
    Private/DeploymentManifest.cpp
    Private/ForgeCook.cpp
    Private/BuiltinRecipes.h
    Private/SceneAssetCook.cpp
    Private/MaterialCook.cpp
    Private/MappingAssetCook.cpp
    Private/StageBatch.cpp
    Private/BundleStage.cpp
    Private/DesktopPublish.cpp
    Private/NativeFramework.cpp
    Private/StageCommand.cpp
    Private/PreviewStage.cpp
    Private/StageDirectory.cpp
    Private/StageRequest.cpp
    "${projectHostSource}/Deployment/Catalog.cpp"
    "${projectHostSource}/Deployment/CatalogSet.cpp"
    "${projectHostSource}/Deployment/Entry.cpp"
    "${projectHostSource}/Deployment/FileSource.cpp"
    "${projectHostSource}/Deployment/MemberPath.cpp"
)
target_include_directories(PanguBuiltinCook PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Private" "${projectHostSource}"
    "${inputSource}/Public" "${projectHostSource}/../Window/Public"
    PRIVATE "${sceneSource}/Private/Content" "${CMAKE_CURRENT_SOURCE_DIR}/../ForgeAssetPipeline/Private"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Developer/AssetTools/Private")
target_include_directories(PanguBuiltinCook PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Developer/DerivedDataCache/Private")
target_link_libraries(PanguBuiltinCook PUBLIC PanguAssetTools PanguDerivedDataCache
    PRIVATE PanguSceneCookCore PanguInputCookCore ThirdParty::NlohmannJson ThirdParty::TomlPlusPlus)
target_compile_options(PanguBuiltinCook PRIVATE -fno-exceptions)
# 预览写入边界由宿主工具固定，不从项目的作者策略取得。
if(WIN32)
    get_filename_component(previewHostRoot "${CMAKE_CURRENT_SOURCE_DIR}/../../Build/Windows" ABSOLUTE)
elseif(APPLE)
    set(previewHostRoot "$ENV{HOME}/PanguEngineBuild/macOS")
else()
    set(previewHostRoot "$ENV{HOME}/PanguEngineBuild/Linux")
endif()
if(APPLE)
    find_library(panguCookCoreFoundation CoreFoundation REQUIRED)
    target_link_libraries(PanguBuiltinCook PRIVATE "${panguCookCoreFoundation}")
endif()
target_link_libraries(PanguBuildTool PRIVATE PanguBuiltinCook)

add_library(PanguAssetInspection OBJECT Private/AssetInspection.cpp)
target_include_directories(PanguAssetInspection PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Private")
target_compile_options(PanguAssetInspection PRIVATE -fno-exceptions)
target_link_libraries(PanguAssetInspection PRIVATE PanguAssetTools)
target_link_libraries(PanguBuildTool PRIVATE PanguAssetInspection PanguAssetTools)
add_executable(PanguProjectBuildLauncher Private/ProjectBuildLauncher.cpp)
target_link_libraries(PanguBuildTool PRIVATE ThirdParty::NlohmannJson)
target_link_libraries(PanguProjectBuildLauncher PRIVATE ThirdParty::NlohmannJson)
target_compile_options(PanguProjectBuildLauncher PRIVATE -fno-exceptions)
target_compile_definitions(PanguProjectBuildLauncher PRIVATE PG_REAL_NINJA="${CMAKE_MAKE_PROGRAM}" PG_CMAKE="${CMAKE_COMMAND}")

include(CTest)
if(PANGU_BUILD_FORGE_ASSET_PIPELINE)
    enable_language(C)
    add_subdirectory("../ForgeAssetPipeline" "${CMAKE_CURRENT_BINARY_DIR}/ForgeAssetPipeline")
endif()
if(BUILD_TESTING)
    get_filename_component(PANGU_ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    include("${PANGU_ENGINE_ROOT}/cmake/PanguTestDependencies.cmake")
    include("${PANGU_ENGINE_ROOT}/cmake/PanguTesting.cmake")
    pangu_test_context(OWNER engine ENABLED "${BUILD_TESTING}")
    # 工具测试图有独立的短根。完整用例名再嵌套批次路径会超出 Win32 文件名限制。
    set(previewHostRoot "${PANGU_TEST_ARTIFACT_ROOT}/Preview")
    file(MAKE_DIRECTORY "${previewHostRoot}")
    add_subdirectory(
        "${PANGU_ENGINE_ROOT}/Tests/BuildTools/PanguBuildTool"
        "${CMAKE_CURRENT_BINARY_DIR}/Tests/BuildTools/PanguBuildTool"
    )
endif()
set_source_files_properties(Private/PreviewStage.cpp PROPERTIES COMPILE_DEFINITIONS "PANGU_PREVIEW_HOST_ROOT=\"${previewHostRoot}\"")
