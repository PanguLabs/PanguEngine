cmake_minimum_required(VERSION 4.0)

pangu_module_library_type(moduleType)
add_library(
    PanguToolchainProbe
    ${moduleType}
    PolicyProbe.cpp
    PlatformContract.cpp
)
string(TOUPPER "${PANGU_TARGET_PLATFORM}" expectedPlatform)
target_compile_definitions(PanguToolchainProbe PRIVATE PG_TEST_EXPECTED_PLATFORM=PG_PLATFORM_${expectedPlatform})
target_include_directories(PanguToolchainProbe PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../../Source/Runtime/Foundation/Public")
pangu_configure_module(PanguToolchainProbe EXPORT_MACRO PG_TOOLCHAIN_PROBE_API)
set_target_properties(
    PanguToolchainProbe
    PROPERTIES
        ARCHIVE_OUTPUT_DIRECTORY
            "${PANGU_TEST_ARTIFACT_ROOT}/Toolchain"
        LIBRARY_OUTPUT_DIRECTORY
            "${PANGU_TEST_ARTIFACT_ROOT}/Toolchain"
        RUNTIME_OUTPUT_DIRECTORY
            "${PANGU_TEST_ARTIFACT_ROOT}/Toolchain"
)
