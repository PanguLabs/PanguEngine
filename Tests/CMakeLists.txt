cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Pangu Engine tests require Clang.")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestBuildJobs.cmake")

# 交叉编译也保留仅编译的 Toolchain 验证。
add_subdirectory(Toolchain)

if(CMAKE_CROSSCOMPILING)
    message(STATUS "Pangu CTest executables skipped for cross-compiled targets.")
    return()
endif()

pangu_register_test(
    NAME BuildEnvironment
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPANGU_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        -P
        "${CMAKE_CURRENT_SOURCE_DIR}/BuildSystem/EnvironmentTests.cmake"
    BOUNDARY system
    AREA toolchain
    TIER precommit
    TYPES
        regression
    REQUIRES
        subprocess
)
pangu_register_test(
    NAME LocalBuildScripts
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPANGU_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
        "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/LocalBuildScripts"
        -P
        "${CMAKE_CURRENT_SOURCE_DIR}/Scripts/BuildScriptsTests.cmake"
    BOUNDARY system
    AREA toolchain
    TIER precommit
    TYPES
        regression
    REQUIRES
        subprocess
)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/PanguTestPython.txt" CONTENT "@Python3_EXECUTABLE@\n" @ONLY)
pangu_prepare_build_tool(affectedSelectionTool)
pangu_register_test(
    NAME AffectedSelection
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/Scripts/AffectedTests.py"
    BOUNDARY integration
    AREA toolchain
    TIER precommit
    REQUIRES subprocess
    TIMEOUT 600
)
set_property(TEST AffectedSelection APPEND PROPERTY ENVIRONMENT
    "PANGU_AFFECTED_TEST_TOOL=${affectedSelectionTool}"
    "PANGU_AFFECTED_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/AffectedSelection"
    "PANGU_AFFECTED_TEST_CXX=${CMAKE_CXX_COMPILER}"
    "PANGU_AFFECTED_TEST_CMAKE=${CMAKE_COMMAND}"
    "PANGU_AFFECTED_TEST_CTEST=${CMAKE_CTEST_COMMAND}"
)
pangu_register_test(
    NAME PlatformMacroUsage
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/Toolchain/PlatformMacroUsage.py"
    BOUNDARY system
    AREA toolchain
    TIER precommit
    TYPES contract
)
add_subdirectory(Foundation)
add_subdirectory(Log)
add_subdirectory(Meta/Fixtures)
add_subdirectory(Module)
add_subdirectory(EngineHost)
add_subdirectory(Task)
add_subdirectory(Asset)
add_subdirectory(ECS)
if(TARGET Pangu::Window)
    add_subdirectory(Window)
endif()
if(WIN32)
    set(headlessObserverBuildTargets BUILD_TARGETS PanguHeadlessObserver)
    set(headlessObserverArg "-DheadlessObserver=$<TARGET_FILE:PanguHeadlessObserver>"
        "-DheadlessLoadFixture=$<TARGET_FILE:PanguWindowLoadFixture>")
endif()
add_subdirectory(Input)
add_subdirectory(SceneGraph)
add_subdirectory(Renderer)
add_subdirectory(Meta)
add_subdirectory(BuildSystem/PluginIntegration)
add_subdirectory(BuildSystem/TestInfrastructure)
# TestClassification 核对整个引擎图的用例标签，不能读取未构建的发现占位项。
pangu_test_build_dependencies(AREA testing TIER full TARGETS PanguTestDiscovery)
add_subdirectory(BuildSystem/PanguMeta)

include("${CMAKE_CURRENT_SOURCE_DIR}/BuildTools/PanguBuildToolsTesting.cmake")
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP Affected
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS PanguAffectedTests PanguBuildTool
    TEST_REGEX "^PanguAffectedTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP PluginManifest
    BOUNDARY unit
    TIER fast
    BUILD_TARGETS
        PanguPluginManifestTests
    TEST_REGEX "^PanguPluginManifestTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP PluginDiscovery
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS
        PanguPluginDiscoveryTests
    TEST_REGEX "^PanguPluginDiscoveryTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP AssetTools
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS PanguAssetToolsTests PanguBuildTool
    TEST_REGEX "^PanguAssetToolsTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP BuiltinCook
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS PanguBuiltinCookTests PanguBuildTool
    TEST_REGEX "^PanguBuiltinCookTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP AssetStage
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS PanguAssetStageTests PanguBuildTool PanguStageWorker
    TEST_REGEX "^PanguAssetStageTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP DerivedDataCache
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS PanguDerivedDataCacheTests
    TEST_REGEX "^PanguDerivedDataCacheTests[.]"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP PluginCli
    BOUNDARY system
    TIER precommit
    BUILD_TARGETS
        PanguBuildTool
    TEST_REGEX "^PluginCli$"
)
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP PackageResources
    BOUNDARY system
    TIER precommit
    BUILD_TARGETS
        PanguBuildTool
    TEST_REGEX "^PackageResources$"
)

pangu_add_build_tools_tests(
    TOOL_NAME PanguBuildTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP AssetBatch
    BOUNDARY system
    TIER precommit
    BUILD_TARGETS PanguBuildTool
    TEST_REGEX "^AssetBatch$"
)

pangu_add_build_tools_tests(
    TOOL_NAME PanguMetaTool
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguMetaTool"
    GROUP MetaClang
    BOUNDARY integration
    TIER precommit
    BUILD_TARGETS
        PanguMetaTool
        PanguMetaClangTests
        PanguMetaDependencySmoke
    TEST_REGEX "^(PanguMetaClangTests[.])?MetaClang[.]"
)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # 外层需要容纳两个 600 秒的发现用例及组内其余检查。
    set_tests_properties(BuildTools.PanguMetaTool.MetaClang PROPERTIES TIMEOUT 1500)
endif()
foreach(
    group
    IN
    ITEMS
        Model
        Request
        Context
        Ownership
        Attr
        CodeGen
        Publish
        Cli
)
    set(target "PanguMeta${group}Tests")
    set(rootGroup "Meta${group}")
    set(boundary integration)
    if(group STREQUAL "Model")
        set(rootGroup MetaIR)
        set(boundary unit)
    elseif(group STREQUAL "Ownership")
        set(target PanguMetaContextTests)
        set(boundary unit)
    elseif(group STREQUAL "Cli")
        set(target PanguMetaTool)
    elseif(group STREQUAL "Request" OR group STREQUAL "CodeGen")
        set(boundary unit)
    endif()
    if(group STREQUAL "Cli")
        set(expression "^${rootGroup}[.]")
    else()
        set(expression "^${target}[.]${rootGroup}[.]")
    endif()
    pangu_add_build_tools_tests(
        TOOL_NAME PanguMetaTool
        SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguMetaTool"
        GROUP "${rootGroup}"
        BOUNDARY "${boundary}"
        TIER precommit
        BUILD_TARGETS
            "${target}"
        TEST_REGEX "${expression}"
    )
endforeach()
add_subdirectory(BuildSystem/DiagnosticsConfig)

set(forgeTestArgs -DPANGU_BUILD_FORGE_ASSET_PIPELINE=ON)
if(CMAKE_HOST_WIN32)
    set(forgeCompilerSuffix .exe)
else()
    set(forgeCompilerSuffix "")
endif()
list(APPEND forgeTestArgs "-DCMAKE_C_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang${forgeCompilerSuffix}")
if(CMAKE_HOST_APPLE)
    list(APPEND forgeTestArgs "-DCMAKE_OBJCXX_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang++")
endif()
pangu_add_build_tools_tests(
    TOOL_NAME PanguBuiltinForge
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/BuildTools/PanguBuildTool"
    GROUP Cook
    BOUNDARY system
    TIER full
    CMAKE_ARGS ${forgeTestArgs}
    BUILD_TARGETS PanguForgeCookTests PanguRenderAssetTool ForgeAssetPipelineCmd
    TEST_REGEX "^PanguForgeCookTests[.]"
)
add_dependencies(PanguBuiltinForgeTestsFull PanguAssetForgeTools)
