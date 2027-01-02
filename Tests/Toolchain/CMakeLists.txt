cmake_minimum_required(VERSION 4.0)

# 真实 ThirdParty 库与 Pangu Module 使用相同平台工具链、不同目标策略。
add_subdirectory(ThirdParty)
add_subdirectory(Module)
add_subdirectory(Flecs)
option(PANGU_BUILD_FORGE_LINK_CHECK "Enable the explicit The Forge link check" OFF)
option(PANGU_BUILD_TRIANGLE_SHADER_CHECK "Enable the explicit Forge triangle shader build" OFF)
if(PANGU_BUILD_FORGE_LINK_CHECK OR PANGU_BUILD_TRIANGLE_SHADER_CHECK)
    add_subdirectory(TheForge EXCLUDE_FROM_ALL)
endif()
pangu_test_build_dependencies(
    AREA toolchain
    TIER full
    TARGETS
        ThirdPartyCompiledProbe
        PanguToolchainProbe
        FlecsCompileProbe
)

block(SCOPE_FOR VARIABLES)
    get_target_property(thirdPartyType ThirdPartyCompiledProbe TYPE)
    get_target_property(thirdPartyLinks ThirdPartyCompiledProbe LINK_LIBRARIES)
    if(NOT thirdPartyType STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "ThirdParty compiled probe must be a real static library.")
    endif()
    if(thirdPartyLinks MATCHES "PanguBuildOptions")
        message(FATAL_ERROR "ThirdParty toolchain probe must not inherit Pangu target policy.")
    endif()
endblock()

if(NOT CMAKE_CROSSCOMPILING)
    add_executable(PanguToolchainLinkTests LinkProbe.cpp)
    target_compile_features(PanguToolchainLinkTests PRIVATE cxx_std_23)
    target_link_libraries(
        PanguToolchainLinkTests
        PRIVATE
            ThirdParty::CompiledProbe
            PanguToolchainProbe
    )
    set_target_properties(
        PanguToolchainLinkTests
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${PANGU_TEST_ARTIFACT_ROOT}/Toolchain"
    )
    pangu_register_test(
        NAME ToolchainLibraryLink
        COMMAND
            PanguToolchainLinkTests
        BOUNDARY integration
        AREA toolchain
        TIER precommit
        BUILD_TARGETS
            PanguToolchainLinkTests
        TYPES
            contract
    )
endif()
