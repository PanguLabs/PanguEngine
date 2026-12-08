cmake_minimum_required(VERSION 4.0)

pangu_module_library_type(moduleType)
add_library(
    PanguToolchainProbe
    ${moduleType}
    PolicyProbe.cpp
)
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
