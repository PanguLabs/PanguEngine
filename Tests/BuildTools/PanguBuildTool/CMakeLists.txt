cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguBuildTool tests require Clang.")
endif()

pangu_register_test(
    NAME InputCook
    COMMAND "${CMAKE_COMMAND}" "-DPANGU_TOOL_EXE=$<TARGET_FILE:PanguBuildTool>"
        "-DPANGU_ENGINE_ROOT=${PANGU_ENGINE_ROOT}" "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/InputCook"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/InputCookTests.cmake"
    AREA build BOUNDARY system TIER precommit BUILD_TARGETS PanguBuildTool REQUIRES subprocess
)

pangu_register_test(NAME WindowSettings
    COMMAND "${CMAKE_COMMAND}" "-DPANGU_TOOL_EXE=$<TARGET_FILE:PanguBuildTool>" "-DPANGU_ENGINE_ROOT=${PANGU_ENGINE_ROOT}"
        "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/WindowSettings" -P "${CMAKE_CURRENT_SOURCE_DIR}/WindowSettingsTests.cmake"
    AREA build BOUNDARY system TIER precommit BUILD_TARGETS PanguBuildTool REQUIRES subprocess)

pangu_register_test(
    NAME AssetBatch
    COMMAND "${CMAKE_COMMAND}"
        "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/AssetBatch/路径 空格"
        "-DPANGU_ENGINE_ROOT=${PANGU_ENGINE_ROOT}"
        "-DPANGU_TEST_NINJA=${CMAKE_MAKE_PROGRAM}"
        "-DPANGU_TOOL_EXE=$<TARGET_FILE:PanguBuildTool>"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/AssetBatchTests.cmake"
    BOUNDARY system
    AREA build
    TIER precommit
    TYPES contract regression
    BUILD_TARGETS PanguBuildTool
    REQUIRES subprocess nested-build
)

pangu_require_googletest(RTTI ON)
if(TARGET PanguBuildOptions)
    message(FATAL_ERROR "BuildTools tests must not import the Runtime PanguBuildOptions policy")
endif()
add_executable(
    PanguPluginManifestTests
    PluginManifestTests.cpp
    TestWorkspaceTests.cpp
)
target_link_libraries(
    PanguPluginManifestTests
    PRIVATE
        PanguPluginManifest
        ThirdParty::GoogleTestMain
)
add_executable(PanguPluginDiscoveryTests PluginDiscoveryTests.cpp)
target_link_libraries(
    PanguPluginDiscoveryTests
    PRIVATE
        PanguPluginDiscovery
        ThirdParty::GoogleTestMain
)
add_executable(
    PanguAssetToolsTests
    AssetIdentityTests.cpp AssetScanTests.cpp AssetAnalysisTests.cpp AssetRegistryTests.cpp AssetDomainTests.cpp
    AssetGraphTests.cpp AssetDatabaseTests.cpp AssetInspectionTests.cpp
)
add_executable(PanguAssetDatabaseWorker AssetDatabaseWorker.cpp)
target_include_directories(PanguAssetDatabaseWorker PRIVATE "${PANGU_ENGINE_ROOT}/Tests/Support")
target_link_libraries(PanguAssetDatabaseWorker PRIVATE
    PanguAssetInspection PanguAssetTools ThirdParty::GoogleTest ThirdParty::NlohmannJson)
target_compile_options(PanguAssetDatabaseWorker PRIVATE -fno-exceptions)
add_dependencies(PanguAssetToolsTests PanguAssetDatabaseWorker)
target_compile_definitions(PanguAssetToolsTests PRIVATE
    "PANGU_ASSET_DATABASE_WORKER=\"$<TARGET_FILE:PanguAssetDatabaseWorker>\"")
target_include_directories(PanguAssetToolsTests PRIVATE "${PANGU_ENGINE_ROOT}/Source/Developer/AssetTools/Private")
target_link_libraries(PanguAssetToolsTests PRIVATE
    PanguAssetInspection PanguAssetTools ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
foreach(target IN ITEMS PanguPluginManifestTests PanguPluginDiscoveryTests PanguAssetToolsTests)
    target_include_directories("${target}" PRIVATE "${PANGU_ENGINE_ROOT}/Tests/Support")
    target_compile_options("${target}" PRIVATE -fno-exceptions)
endforeach()
pangu_register_gtest(TARGET PanguPluginManifestTests BOUNDARY unit AREA build TIER fast)
pangu_register_gtest(TARGET PanguPluginDiscoveryTests BOUNDARY integration AREA build TIER precommit)
pangu_register_gtest(TARGET PanguAssetToolsTests BOUNDARY integration AREA build TIER precommit REQUIRES subprocess)
add_executable(PanguBuiltinCookTests AssetCookPlanTests.cpp BuiltinBuilderTests.cpp BuiltinRecipeTests.cpp CookCandidateTests.cpp BuiltinCookIntegrationTests.cpp)
add_executable(PanguAssetStageTests StageCookTests.cpp CatalogCodecTests.cpp CatalogSetTests.cpp DeploymentReadTests.cpp
    RenderDefaultsTests.cpp StageManifestTests.cpp StageCommandTests.cpp DesktopPublishTests.cpp AssetMigrationTests.cpp)
target_compile_definitions(PanguAssetStageTests PRIVATE
    "PANGU_MIGRATION_ORIGIN=\"${PANGU_ENGINE_ROOT}/Projects/OriginGame\"")
add_executable(PanguStageWorker StageWorker.cpp)
target_compile_options(PanguStageWorker PRIVATE -fno-exceptions)
target_link_libraries(PanguStageWorker PRIVATE PanguBuiltinCook)
add_dependencies(PanguAssetStageTests PanguStageWorker)
target_compile_definitions(PanguAssetStageTests PRIVATE "PANGU_STAGE_WORKER=\"$<TARGET_FILE:PanguStageWorker>\"")
foreach(target IN ITEMS PanguBuiltinCookTests PanguAssetStageTests)
    target_include_directories("${target}" PRIVATE
        "${PANGU_ENGINE_ROOT}/Tests/Support"
        "${PANGU_ENGINE_ROOT}/Source/Developer/AssetTools/Private"
        "${PANGU_ENGINE_ROOT}/Source/Runtime/ECS/Private/Content")
    target_compile_options("${target}" PRIVATE -fno-exceptions)
    target_link_libraries("${target}" PRIVATE PanguBuiltinCook PanguInputCookCore ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
    add_dependencies("${target}" PanguAssetDatabaseWorker PanguBuildTool)
    target_compile_definitions("${target}" PRIVATE
        "PANGU_ASSET_DATABASE_WORKER=\"$<TARGET_FILE:PanguAssetDatabaseWorker>\""
        "PANGU_COOK_EXE=\"$<TARGET_FILE:PanguBuildTool>\""
        "PANGU_COOK_CMAKE=\"${CMAKE_COMMAND}\"")
    pangu_register_gtest(TARGET "${target}" BOUNDARY integration AREA build TIER precommit REQUIRES subprocess)
endforeach()
add_executable(PanguDerivedDataCacheTests DerivedDataKeyTests.cpp DerivedDataCacheTests.cpp DerivedDataCleanupTests.cpp DerivedDataProcessTests.cpp)
add_executable(PanguDerivedDataWorker DerivedDataWorker.cpp)
target_include_directories(PanguDerivedDataWorker PRIVATE "${PANGU_ENGINE_ROOT}/Source/Developer/DerivedDataCache/Private")
target_compile_options(PanguDerivedDataWorker PRIVATE -fno-exceptions)
target_link_libraries(PanguDerivedDataWorker PRIVATE PanguDerivedDataCache)
add_dependencies(PanguDerivedDataCacheTests PanguDerivedDataWorker)
target_compile_definitions(PanguDerivedDataCacheTests PRIVATE
    "PANGU_DERIVED_DATA_WORKER=\"$<TARGET_FILE:PanguDerivedDataWorker>\"")
target_include_directories(PanguDerivedDataCacheTests PRIVATE
    "${PANGU_ENGINE_ROOT}/Source/Developer/DerivedDataCache/Private")
target_include_directories(PanguDerivedDataCacheTests PRIVATE "${PANGU_ENGINE_ROOT}/Tests/Support")
target_compile_options(PanguDerivedDataCacheTests PRIVATE -fno-exceptions)
target_link_libraries(PanguDerivedDataCacheTests PRIVATE PanguDerivedDataCache ThirdParty::GoogleTestMain)
pangu_register_gtest(TARGET PanguDerivedDataCacheTests BOUNDARY integration AREA build TIER precommit REQUIRES subprocess)
pangu_register_test(
    NAME PluginCli
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPANGU_TOOL_EXE=$<TARGET_FILE:PanguBuildTool>"
        "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/PluginCli/路径 空格"
        -P
        "${CMAKE_CURRENT_SOURCE_DIR}/PluginCliTests.cmake"
    BOUNDARY system
    AREA build
    TIER precommit
    BUILD_TARGETS
        PanguBuildTool
    REQUIRES
        subprocess
)
pangu_register_test(
    NAME SceneCook
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPANGU_TOOL_EXE=$<TARGET_FILE:PanguBuildTool>"
        "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/SceneCook/路径 空格"
        "-DPANGU_ENGINE_ROOT=${PANGU_ENGINE_ROOT}"
        "-DPANGU_TEST_NINJA=${CMAKE_MAKE_PROGRAM}"
        -P
        "${CMAKE_CURRENT_SOURCE_DIR}/SceneCookTests.cmake"
    BOUNDARY system
    AREA build
    TIER precommit
    TYPES regression
    BUILD_TARGETS
        PanguBuildTool
    REQUIRES
        subprocess
)

if(PANGU_BUILD_FORGE_ASSET_PIPELINE)
    add_executable(PanguForgeCookTests
        ForgeCookTests.cpp BuiltinCookIntegrationTests.cpp BuiltinCookCostsTests.cpp StageForgeTests.cpp
        OriginMigrationCookTests.cpp MigrationRecoveryTests.cpp)
    add_executable(PanguMigrationWorker MigrationWorker.cpp)
    target_compile_options(PanguMigrationWorker PRIVATE -fno-exceptions)
    target_link_libraries(PanguMigrationWorker PRIVATE PanguBuiltinCook)
    add_dependencies(PanguForgeCookTests PanguMigrationWorker)
    add_executable(PanguForgeValidationWorker ForgeValidationWorker.cpp)
    target_include_directories(PanguForgeValidationWorker PRIVATE
        "${PANGU_ENGINE_ROOT}/BuildTools/ForgeAssetPipeline/Private")
    target_compile_options(PanguForgeValidationWorker PRIVATE -fno-exceptions)
    add_dependencies(PanguForgeCookTests PanguBuildTool PanguRenderAssetTool ForgeAssetPipelineCmd PanguForgeValidationWorker)
    target_include_directories(PanguForgeCookTests PRIVATE "${PANGU_ENGINE_ROOT}/Tests/Support")
    target_compile_options(PanguForgeCookTests PRIVATE -fno-exceptions)
    target_compile_definitions(PanguForgeCookTests PRIVATE
        "PANGU_MIGRATION_WORKER=\"$<TARGET_FILE:PanguMigrationWorker>\""
        "PANGU_COOK_EXE=\"$<TARGET_FILE:PanguBuildTool>\""
        "PANGU_COOK_CMAKE=\"${CMAKE_COMMAND}\""
        "PANGU_FORGE_VALIDATION_WORKER=\"$<TARGET_FILE:PanguForgeValidationWorker>\""
        "PANGU_RENDER_ASSET_TOOL=\"$<TARGET_FILE:PanguRenderAssetTool>\""
        "PANGU_FORGE_CONVERTER=\"$<TARGET_FILE:ForgeAssetPipelineCmd>\""
        "PANGU_FORGE_FIXTURE_ROOT=\"${PANGU_ENGINE_ROOT}\"")
    target_include_directories(PanguForgeCookTests PRIVATE
        "${PANGU_ENGINE_ROOT}/Source/Runtime/ECS/Private/Content"
        "${PANGU_ENGINE_ROOT}/Source/Developer/DerivedDataCache/Private"
        "${PANGU_ENGINE_ROOT}/Source/Developer/AssetTools/Private")
    target_link_libraries(PanguForgeCookTests PRIVATE PanguBuiltinCook PanguInputCookCore ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
    pangu_register_gtest(TARGET PanguForgeCookTests BOUNDARY system AREA build TIER full REQUIRES subprocess)
    # 全部写点依次在子进程真实 Cook、持久化和恢复，避免与千纹理成本采集争用磁盘。
    set(migrationSchedule "${CMAKE_CURRENT_BINARY_DIR}/MigrationSchedule.cmake")
    file(GENERATE OUTPUT "${migrationSchedule}" CONTENT [=[
if(EXISTS "$<TARGET_FILE:PanguForgeCookTests>")
    set_tests_properties(PanguForgeCookTests.MigrationRecovery.InterruptedAtEachWrite
        PanguForgeCookTests.MigrationRecovery.InterruptedPreparation
        PanguForgeCookTests.MigrationRecovery.InterruptedCandidates
        PROPERTIES RUN_SERIAL ON)
endif()
]=])
    set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${migrationSchedule}")
endif()
