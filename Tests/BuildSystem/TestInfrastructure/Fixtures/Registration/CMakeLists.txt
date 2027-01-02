cmake_minimum_required(VERSION 4.0)
project(PanguTestingFixture LANGUAGES CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Testing fixture requires Clang")
endif()
include(CTest)
include("${PANGU_ENGINE_ROOT}/cmake/PanguTestDependencies.cmake")
include("${PANGU_ENGINE_ROOT}/cmake/PanguTesting.cmake")
set(BUILD_SHARED_LIBS ON)
if(MODE STREQUAL "include-only")
    foreach(
        name
        IN
        ITEMS
            gtest
            gtest_main
            gmock
            gmock_main
            PanguTestsFast
            PanguTestsPrecommit
            PanguTestsFull
    )
        if(TARGET "${name}")
            message(FATAL_ERROR "include created target ${name}")
        endif()
    endforeach()
    return()
endif()
if(MODE STREQUAL "disabled")
    pangu_test_context(OWNER engine ENABLED off)
    pangu_tests_enabled(enabled)
    if(enabled)
        message(FATAL_ERROR "disabled context enabled tests")
    endif()
    return()
endif()
if(MODE STREQUAL "plain")
    pangu_test_context(OWNER project ENABLED ON PLUGIN_ID fixture.tests)
    add_custom_target(
        FixtureDependency
        COMMAND
            "${CMAKE_COMMAND}" -E touch "${CMAKE_CURRENT_BINARY_DIR}/dependency-built"
    )
    pangu_register_test(
        NAME PlainFast
        COMMAND
            "${CMAKE_COMMAND}"
            -E
            true
        BOUNDARY unit
        AREA build
        TIER fast
    )
    pangu_register_test(
        NAME PlainPrecommit
        COMMAND
            "${CMAKE_COMMAND}"
            -E
            true
        BOUNDARY integration
        AREA build-tools
        TIER precommit
        BUILD_TARGETS
            FixtureDependency
        PROCESSORS 2
    )
    pangu_register_test(
        NAME PlainFull
        COMMAND
            "${CMAKE_COMMAND}"
            -E
            true
        BOUNDARY system
        AREA build
        TIER full
        TIMEOUT 900
    )
    return()
endif()
if(MODE STREQUAL "foreign")
    add_library(gtest INTERFACE)
endif()
if(MODE STREQUAL "rtti-off")
    pangu_require_googletest(RTTI OFF)
    return()
endif()
pangu_require_googletest(RTTI ON)
if(NOT BUILD_SHARED_LIBS)
    message(FATAL_ERROR "BUILD_SHARED_LIBS changed")
endif()
if(MODE STREQUAL "repeat")
    pangu_require_googletest(RTTI ON)
    return()
elseif(MODE STREQUAL "conflict")
    set_property(
        TARGET
            gtest
        PROPERTY
            PANGU_TEST_RTTI
                OFF
    )
    pangu_require_googletest(RTTI ON)
    return()
elseif(MODE STREQUAL "contract-conflict")
    target_compile_options(gtest PRIVATE -fexceptions)
    pangu_require_googletest(RTTI ON)
    return()
elseif(MODE STREQUAL "definitions-conflict")
    set_property(
        TARGET
            gtest
        PROPERTY
            COMPILE_DEFINITIONS
                "GTEST_HAS_EXCEPTIONS=1;GTEST_HAS_RTTI=1"
    )
    pangu_require_googletest(RTTI ON)
    return()
elseif(MODE STREQUAL "rtti-definitions-conflict")
    set_property(
        TARGET
            gtest
        PROPERTY
            INTERFACE_COMPILE_DEFINITIONS
                "GTEST_HAS_EXCEPTIONS=0;GTEST_HAS_RTTI=0"
    )
    pangu_require_googletest(RTTI ON)
    return()
endif()
foreach(name IN ITEMS gtest gtest_main gmock gmock_main)
    get_target_property(kind "${name}" TYPE)
    if(NOT kind STREQUAL "STATIC_LIBRARY")
        message(FATAL_ERROR "${name} must be STATIC")
    endif()
endforeach()
if(NOT MODE STREQUAL "missing-owner")
    pangu_test_context(OWNER engine ENABLED ON)
endif()
if(MODE STREQUAL "empty")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Empty.cpp" "#include <gtest/gtest.h>\n")
    add_executable(Registration "${CMAKE_CURRENT_BINARY_DIR}/Empty.cpp")
else()
    add_executable(Registration SampleTests.cpp)
endif()
target_link_libraries(Registration PRIVATE ThirdParty::GoogleTestMain)
target_compile_features(Registration PRIVATE cxx_std_23)
target_compile_options(Registration PRIVATE -fno-exceptions)
set(tier fast)
if(MODE STREQUAL "invalid-tier")
    set(tier immediate)
elseif(MODE STREQUAL "empty")
    set(tier precommit)
endif()
pangu_register_gtest(
    TARGET Registration
    BOUNDARY unit
    AREA foundation
    TIER "${tier}"
    TYPES
        contract
        regression
    REQUIRES
        subprocess
)
if(MODE STREQUAL "duplicate")
    pangu_register_gtest(TARGET Registration BOUNDARY unit AREA foundation TIER fast)
endif()
