cmake_minimum_required(VERSION 4.0)

include(MetaFixtureHost.cmake)
add_executable(
    PanguMetaIntegrationTests
    MetaIntegrationTests.cpp
    MetaUnloadTests.cpp
)
_pangu_configure_meta_fixture_host(PanguMetaIntegrationTests)
target_link_libraries(PanguMetaIntegrationTests PRIVATE ThirdParty::GoogleTestMain)
pangu_register_gtest(TARGET PanguMetaIntegrationTests BOUNDARY integration AREA meta TIER precommit)

add_executable(PanguMetaLifetimeFixture MetaLifetimeFixture.cpp)
_pangu_configure_meta_fixture_host(PanguMetaLifetimeFixture)
pangu_register_test(
    NAME MetaLifetime
    BOUNDARY integration
    AREA meta
    TIER precommit
    REQUIRES
        subprocess
    BUILD_TARGETS
        PanguMetaLifetimeFixture
    COMMAND
        "${CMAKE_COMMAND}"
        "-DFIXTURE=$<TARGET_FILE:PanguMetaLifetimeFixture>"
        "-DMARKER_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/MetaLifetime"
        "-DMODULAR=$<STREQUAL:${PANGU_LINK_MODE},Modular>"
        -P
        "${CMAKE_CURRENT_SOURCE_DIR}/MetaLifetimeTests.cmake"
)
