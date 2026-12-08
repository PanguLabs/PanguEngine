set(fixtureSource "${PANGU_PROJECT_OWNER_SOURCE}")
if(CMAKE_CROSSCOMPILING)
    # 移动端最终链接由 mobile-link 的真实 MobileHost 覆盖。
    return()
endif()
add_library(AssertOtherConsumer STATIC "${fixtureSource}/OtherConsumer.cpp")
target_link_libraries(
    AssertOtherConsumer
    PRIVATE
        PanguBuildOptions
        Pangu::Foundation
)
target_compile_definitions(
    AssertOtherConsumer
    PRIVATE
        EXPECT_ASSERTS=${EXPECT_ASSERTS}
        EXPECT_LEVEL=3
)
add_library(AssertThirdParty STATIC "${fixtureSource}/ThirdParty.cpp")
target_compile_features(AssertThirdParty PRIVATE cxx_std_23)
target_compile_definitions(AssertThirdParty PRIVATE EXPECT_NDEBUG=$<NOT:$<CONFIG:Debug>>)
add_executable(AssertConfigConsumer "${fixtureSource}/Consumer.cpp")
target_link_libraries(
    AssertConfigConsumer
    PRIVATE
        PanguBuildOptions
        Pangu::Foundation
        AssertOtherConsumer
        AssertThirdParty
)
target_compile_definitions(
    AssertConfigConsumer
    PRIVATE
        EXPECT_ASSERTS=${EXPECT_ASSERTS}
        EXPECT_LEVEL=3
)
add_executable(PanguFoundationFatalFixture "${PANGU_SOURCE_ROOT}/Tests/Foundation/FatalFixture.cpp")
target_link_libraries(
    PanguFoundationFatalFixture
    PRIVATE
        PanguBuildOptions
        Pangu::Foundation
)
set_target_properties(
    AssertConfigConsumer
    PanguFoundationFatalFixture
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
add_custom_target(
    AssertConfigFixtures
    DEPENDS
        AssertConfigConsumer
        PanguFoundationFatalFixture
)
include("${PANGU_SOURCE_ROOT}/Tests/Log/NoAllocationFixture.cmake")
_pangu_add_log_allocation_fixture("${PANGU_SOURCE_ROOT}" "${CMAKE_BINARY_DIR}")
add_dependencies(AssertConfigFixtures PanguLogNoAllocationFixture)
