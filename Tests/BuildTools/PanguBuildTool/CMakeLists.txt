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
