cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguInputTests requires Clang.")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_executable(PanguInputTests ActionTests.cpp StepTests.cpp AxisTests.cpp MappingTransactionTests.cpp LifecycleTests.cpp TouchTests.cpp)
target_link_libraries(PanguInputTests PRIVATE PanguBuildOptions Pangu::Input ThirdParty::GoogleTestMain)
pangu_stage_host_runtime(TARGET PanguInputTests)
pangu_register_gtest(TARGET PanguInputTests AREA input BOUNDARY unit TIER fast)

set(inputSourceDir "${PROJECT_SOURCE_DIR}/Source/Runtime/Input")
add_executable(PanguInputCodecTests
    MappingCodecTests.cpp
    RecipeTests.cpp
    "${inputSourceDir}/Private/Content/MappingCodec.cpp"
    "${inputSourceDir}/Private/Content/BindingValidation.cpp"
    "${inputSourceDir}/Private/Content/InputRecipe.cpp"
)
target_include_directories(PanguInputCodecTests PRIVATE "${inputSourceDir}/Public" "${inputSourceDir}/Private" "${inputSourceDir}/../Foundation/Public")
target_compile_definitions(PanguInputCodecTests PRIVATE PG_INPUT_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/Fixtures")
target_link_libraries(PanguInputCodecTests PRIVATE PanguBuildOptions ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
pangu_register_gtest(TARGET PanguInputCodecTests AREA input BOUNDARY unit TIER fast)

get_property(inputCookTool GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
pangu_register_test(
    NAME Input.Cook
    COMMAND "${CMAKE_COMMAND}" "-DPANGU_TOOL_EXE=${inputCookTool}"
        "-DPANGU_ENGINE_ROOT=${PROJECT_SOURCE_DIR}" "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/Input.Cook"
        -P "${PROJECT_SOURCE_DIR}/Tests/BuildTools/PanguBuildTool/InputCookTests.cmake"
    AREA input BOUNDARY integration TIER precommit REQUIRES subprocess
)

pangu_module_library_type(moduleType)
foreach(name IN ITEMS Plugin Replacement)
    set(fixture PanguInputSession${name})
    add_library(${fixture} ${moduleType} Fixtures/SessionPlugin.cpp)
    pangu_configure_module(${fixture})
    target_link_libraries(${fixture} PRIVATE Pangu::Input)
    target_include_directories(${fixture} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures")
    pangu_export_module_query(TARGET ${fixture} ID pg::input::test::kPluginId ID_HEADER SessionModules.h
        QUERY pg::input::test::Query${name} HEADER SessionModules.h)
endforeach()
target_compile_definitions(PanguInputSessionReplacement PRIVATE PG_INPUT_REPLACEMENT=1)

set(parityFixture "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/InputProject")
set(parityRoot "${CMAKE_CURRENT_BINARY_DIR}/Parity")
set(parityAssets "${parityRoot}/CompiledAssets")
file(MAKE_DIRECTORY "${parityRoot}/Source/X2Game")
configure_file("${parityFixture}/Project.toml" "${parityRoot}/Project.toml" COPYONLY)
set(parityRecipes)
foreach(pair IN ITEMS "01;game" "02;overlay")
    list(GET pair 0 prefix)
    list(GET pair 1 name)
    set(id "${prefix}000000000000000000000000000000")
    set(recipe "${parityAssets}/Input/${id}.input.recipe")
    configure_file("${parityFixture}/Assets/${name}.input.json" "${parityRoot}/Assets/${name}.input.json" COPYONLY)
    add_custom_command(OUTPUT "${recipe}"
        COMMAND "${inputCookTool}" input-cook --project "${parityRoot}/Project.toml" --id "${id}"
            --output "${recipe}" --depfile "${recipe}.d"
        DEPENDS "${inputCookTool}" "${parityRoot}/Project.toml" "${parityRoot}/Assets/${name}.input.json" VERBATIM)
    list(APPEND parityRecipes "${recipe}")
endforeach()
add_custom_command(OUTPUT "${parityAssets}/Input/index.json"
    COMMAND "${inputCookTool}" input-index --project "${parityRoot}/Project.toml" --root "${parityAssets}"
        --output "${parityAssets}/Input/index.json"
    DEPENDS ${parityRecipes} "${parityFixture}/Project.toml" "${inputCookTool}" VERBATIM)
add_custom_target(PanguInputParityAssets DEPENDS "${parityAssets}/Input/index.json")
add_executable(PanguInputIntegrationTests SessionTests.cpp ParityTests.cpp StageStartupTests.cpp
    "${inputSourceDir}/../ProjectHost/GameInputAssets.cpp")
_pangu_attach_stage_startup(PanguInputIntegrationTests)
add_dependencies(PanguInputIntegrationTests PanguInputParityAssets)
target_compile_definitions(PanguInputIntegrationTests PRIVATE PG_INPUT_PARITY_ROOT="${parityRoot}")
target_link_libraries(PanguInputIntegrationTests PRIVATE PanguBuildOptions Pangu::Input Pangu::EngineHost ThirdParty::GoogleTestMain ThirdParty::NlohmannJson)
target_include_directories(PanguInputIntegrationTests PRIVATE "${inputSourceDir}/Private"
    "${inputSourceDir}/../ProjectHost")
if(PANGU_LINK_MODE STREQUAL "Modular")
    add_dependencies(PanguInputIntegrationTests PanguInputSessionPlugin PanguInputSessionReplacement)
    target_compile_definitions(PanguInputIntegrationTests PRIVATE
        PG_INPUT_PLUGIN_PATH="$<TARGET_FILE:PanguInputSessionPlugin>"
        PG_INPUT_REPLACEMENT_PATH="$<TARGET_FILE:PanguInputSessionReplacement>")
else()
    target_link_libraries(PanguInputIntegrationTests PRIVATE PanguInputSessionPlugin PanguInputSessionReplacement)
endif()
_pangu_set_platform_graphics_runtime_files(PanguInputIntegrationTests)
pangu_stage_host_runtime(TARGET PanguInputIntegrationTests)
pangu_register_gtest(TARGET PanguInputIntegrationTests AREA input BOUNDARY integration TIER precommit REQUIRES threads)

pangu_register_test(NAME Input.IndependentProject
    COMMAND "${CMAKE_COMMAND}" "-DPANGU_ENGINE_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
        ${headlessObserverArg} "-DinputProjectRoot=${PANGU_TEST_ARTIFACT_ROOT}/Input.IndependentProject"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
        "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}" -P "${CMAKE_CURRENT_SOURCE_DIR}/IndependentProject.cmake"
    AREA input BOUNDARY integration TIER full REQUIRES subprocess nested-build
    PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT 1800)

add_executable(PanguWorldInputTests WorldInputTests.cpp)
target_include_directories(PanguWorldInputTests PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Application/Private/Desktop")
target_link_libraries(PanguWorldInputTests PRIVATE PanguBuildOptions Pangu::Application Pangu::Input ThirdParty::GoogleTestMain)
pangu_stage_host_runtime(TARGET PanguWorldInputTests)
pangu_register_gtest(TARGET PanguWorldInputTests AREA input BOUNDARY integration TIER precommit)

set(inputDeploymentTimeout 1800)
if(APPLE AND NOT IOS)
    # SMB 源码上的多轮严格 Git 校验使实测时间超过 1800 秒。
    set(inputDeploymentTimeout 2700)
endif()
pangu_register_test(
    NAME Input.Deployment
    COMMAND "${CMAKE_COMMAND}" "-DengineSource=${PROJECT_SOURCE_DIR}" "-Dtool=${inputCookTool}"
        "-DtestRoot=${PANGU_TEST_ARTIFACT_ROOT}/Input.Deployment"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
        "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
        "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Deployment.cmake"
    AREA input BOUNDARY integration TIER full REQUIRES subprocess nested-build
    PROCESSORS "${PANGU_TEST_BUILD_JOBS}" TIMEOUT "${inputDeploymentTimeout}"
)
