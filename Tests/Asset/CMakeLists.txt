cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguAssetTests requires Clang.")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_executable(PanguAssetTests AssetSourceTests.cpp AssetIoTests.cpp AssetIoProgressTests.cpp ControlledSource.h)
# 仅桌面测试图编译私有摘要同步点，测试与实现使用相同的 BlockRead 布局。
target_compile_definitions(PanguAsset PRIVATE PG_ASSET_TEST_DIGEST_GATE)
target_compile_definitions(PanguAssetTests PRIVATE PG_ASSET_TEST_DIGEST_GATE)
target_link_libraries(PanguAssetTests PRIVATE PanguBuildOptions Pangu::Asset ThirdParty::GoogleTestMain)
target_include_directories(PanguAssetTests PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Asset/Private")
_pangu_attach_deployment(PanguAssetTests)
target_sources(PanguAssetTests PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost/Deployment/AssetSourceAdapter.cpp")
get_target_property(assetLinks PanguAsset LINK_LIBRARIES)
if(assetLinks MATCHES "Pangu(::)?(Input|Renderer|EngineHost|ECS|Window|AssetTools|BuiltinCook)")
    message(FATAL_ERROR "Asset has a forbidden Runtime or tool dependency: ${assetLinks}")
endif()
pangu_stage_host_runtime(TARGET PanguAssetTests)
pangu_register_gtest(TARGET PanguAssetTests AREA asset BOUNDARY integration TIER fast REQUIRES threads)

pangu_module_library_type(providerType)
add_library(PanguLoaderProvider ${providerType} Fixtures/LoaderProvider.cpp Fixtures/LoaderProvider.h)
pangu_configure_module(PanguLoaderProvider)
target_include_directories(PanguLoaderProvider PRIVATE Fixtures)
target_link_libraries(PanguLoaderProvider PRIVATE Pangu::Asset PanguScopeTestSupport)
pangu_export_module_query(
    TARGET PanguLoaderProvider
    ID pg::asset::test::kLoaderProviderId
    ID_HEADER LoaderProvider.h
    QUERY pg::asset::test::QueryLoaderProvider
    HEADER LoaderProvider.h
)

add_executable(PanguAssetLoaderTests LoaderRegistryTests.cpp AssetRecordTests.cpp RecordFixture.h AssetBudgetTests.cpp
    AssetRequestTests.cpp RequestFixture.h AssetSyncTests.cpp AssetBatchTests.cpp AssetCloseTests.cpp)
target_link_libraries(PanguAssetLoaderTests PRIVATE
    PanguBuildOptions Pangu::EngineHost Pangu::Asset PanguScopeTestSupport ThirdParty::GoogleTestMain)
target_include_directories(PanguAssetLoaderTests PRIVATE
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Asset/Private"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/EngineHost/Private")
_pangu_attach_deployment(PanguAssetLoaderTests)
target_sources(PanguAssetLoaderTests PRIVATE
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/AssetLoaderBridge.cpp"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost/Deployment/AssetSourceAdapter.cpp")
if(PANGU_LINK_MODE STREQUAL "Modular")
    target_compile_definitions(PanguLoaderProvider PRIVATE PG_TEST_MODULAR=1)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # ELF 动态夹具与消费方共享可见的 Sample RTTI，保留严格的类型匹配。
        set_target_properties(PanguAssetLoaderTests PROPERTIES ENABLE_EXPORTS ON)
    endif()
    add_dependencies(PanguAssetLoaderTests PanguLoaderProvider)
    target_compile_definitions(PanguAssetLoaderTests PRIVATE PG_LOADER_PROVIDER_PATH="$<TARGET_FILE:PanguLoaderProvider>")
    set(loaderRequires threads subprocess)
else()
    target_link_libraries(PanguAssetLoaderTests PRIVATE PanguLoaderProvider)
    set(loaderRequires threads)
endif()
pangu_stage_host_runtime(TARGET PanguAssetLoaderTests)
pangu_register_gtest(TARGET PanguAssetLoaderTests AREA asset BOUNDARY integration TIER fast REQUIRES ${loaderRequires})

add_executable(PanguAssetDomainTests AssetDomainTests.cpp AssetUpdateTests.cpp RenderBindingTests.cpp RenderUpdateTests.cpp RenderFixture.h
    RenderFallbackTests.cpp MobileRenderSourceTests.cpp
    ../Renderer/RenderWorldFixture.h
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/AssetLoaderBridge.cpp"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost/GameInputAssets.cpp")
target_link_libraries(PanguAssetDomainTests PRIVATE
    PanguBuildOptions Pangu::Application Pangu::EngineHost Pangu::Asset ThirdParty::GoogleTestMain)
target_include_directories(PanguAssetDomainTests PRIVATE
    "${PROJECT_SOURCE_DIR}/Tests/Renderer"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Asset/Private"
    "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private")
add_dependencies(PanguAssetDomainTests PanguInputParityAssets)
target_compile_definitions(PanguAssetDomainTests PRIVATE
    PG_INPUT_PARITY_ROOT="${CMAKE_CURRENT_BINARY_DIR}/../Input/Parity/CompiledAssets")
_pangu_attach_stage_startup(PanguAssetDomainTests)
# 仅此目标装配真实 Application 与冷 Renderer，会加载平台运行库。独立目录避免污染纯 Asset 测试。
set_target_properties(PanguAssetDomainTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Bin")
_pangu_set_platform_graphics_runtime_files(PanguAssetDomainTests)
pangu_stage_host_runtime(TARGET PanguAssetDomainTests)
pangu_register_gtest(TARGET PanguAssetDomainTests AREA asset BOUNDARY integration TIER fast REQUIRES threads)

if(TARGET PanguSceneEditorFrontend)
    set(hostRoot "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost")
    add_executable(PanguEditorStageTests EditorStageTests.cpp RenderFixture.h ../SceneGraph/EditorAssetFlowTests.cpp
        "${hostRoot}/EditorStage.cpp" "${hostRoot}/GameInputAssets.cpp")
    target_link_libraries(PanguEditorStageTests PRIVATE PanguBuildOptions PanguSceneEditorFrontend
        Pangu::Application Pangu::EngineHost ThirdParty::GoogleTestMain)
    target_include_directories(PanguEditorStageTests PRIVATE "${PROJECT_SOURCE_DIR}/Tests/Renderer"
        "${PROJECT_SOURCE_DIR}/Source/Runtime/Renderer/Private")
    _pangu_attach_stage_startup(PanguEditorStageTests)
    set_target_properties(PanguEditorStageTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Editor")
    _pangu_set_platform_graphics_runtime_files(PanguEditorStageTests)
    pangu_stage_host_runtime(TARGET PanguEditorStageTests)
    pangu_register_gtest(TARGET PanguEditorStageTests AREA asset BOUNDARY integration TIER fast REQUIRES threads)
endif()

get_property(stageTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
set(forgeTools "${PANGU_TEST_ARTIFACT_ROOT}/PanguBuiltinForge")
# 借用正式 Cook 测试子图的工具。precommit 只构建转换器，full 串行复用同一子图。
add_custom_target(PanguAssetForgeTools
    COMMAND "${CMAKE_COMMAND}" --build "${forgeTools}" --parallel "${PANGU_TEST_BUILD_JOBS}"
        --target PanguRenderAssetTool ForgeAssetPipelineCmd
    VERBATIM)
add_dependencies(PanguAssetForgeTools PanguBuiltinForgeTestsPrecommit)
add_executable(PanguAssetHostTests AssetHostTests.cpp OriginInputTests.cpp
    "${PROJECT_SOURCE_DIR}/Source/Runtime/ProjectHost/GameInputAssets.cpp")
target_link_libraries(PanguAssetHostTests PRIVATE
    PanguBuildOptions Pangu::Application Pangu::EngineHost ThirdParty::GoogleTestMain)
target_compile_definitions(PanguAssetHostTests PRIVATE PG_ORIGIN_ASSETS="${PROJECT_SOURCE_DIR}/Projects/OriginGame/Assets")
_pangu_attach_stage_startup(PanguAssetHostTests)
set_target_properties(PanguAssetHostTests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/Host"
    TEST_LAUNCHER "${CMAKE_COMMAND};-Dengine=${PROJECT_SOURCE_DIR};-Dtool=${stageTool};-Dforge=${forgeTools};-P;${CMAKE_CURRENT_SOURCE_DIR}/StageOriginInput.cmake")
add_dependencies(PanguAssetHostTests PanguAssetForgeTools)
_pangu_set_platform_graphics_runtime_files(PanguAssetHostTests)
pangu_stage_host_runtime(TARGET PanguAssetHostTests)
pangu_register_gtest(TARGET PanguAssetHostTests AREA asset BOUNDARY integration TIER precommit REQUIRES threads subprocess)
