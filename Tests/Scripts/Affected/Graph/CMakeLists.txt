cmake_minimum_required(VERSION 4.0)
project(AffectedGraphFixture LANGUAGES CXX)
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|AppleClang)$")
    message(FATAL_ERROR "AffectedGraphFixture requires Clang")
endif()
if(FAIL_CONFIGURE)
    message(FATAL_ERROR "Requested configure failure")
endif()

enable_testing()
include("${PANGU_FIXTURE_CMAKE}/PanguTesting.cmake")
pangu_test_context(OWNER engine ENABLED ON)
set_property(GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE "${CMAKE_COMMAND}")
set(PANGU_REAL_NINJA "${PANGU_FIXTURE_NINJA}" CACHE INTERNAL "Fixture native Ninja")
file(TOUCH "${CMAKE_CURRENT_BINARY_DIR}/EngineBuildIdentity.cmake")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp" "int main() { return 0; }\n")
file(GLOB testInputs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.input")
add_executable(CoreTests "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp")
add_custom_target(Observer)
add_custom_target(PrepareOnly)
pangu_register_gtest(TARGET CoreTests BOUNDARY unit AREA core TIER fast)
pangu_register_test(NAME ScriptCheck BOUNDARY integration AREA script TIER precommit
    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/Check; Space.cmake"
    BUILD_TARGETS Observer INPUTS "Fixture Space.input")
pangu_register_test(NAME DynamicScript BOUNDARY integration AREA script TIER precommit
    COMMAND "${PANGU_FIXTURE_PYTHON}" runner "$<TARGET_FILE:CoreTests>"
    INPUTS "Fixture Space.input")
pangu_register_test(NAME UnresolvedScript BOUNDARY integration AREA script TIER precommit
    COMMAND "${PANGU_FIXTURE_PYTHON}" runner)
pangu_register_test(NAME DeclaredScript BOUNDARY integration AREA script TIER precommit
    COMMAND "${PANGU_FIXTURE_PYTHON}" runner INPUTS "runner" INPUTS_COMPLETE)
pangu_register_test(NAME EmptyDeclaration BOUNDARY integration AREA script TIER precommit
    COMMAND "${PANGU_FIXTURE_PYTHON}" runner INPUTS_COMPLETE)
pangu_test_build_dependencies(TARGETS PrepareOnly AREA script TIER precommit)

if(SCRIPT_SELECTION_FIXTURE)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Main.cpp" [=[
#include <iostream>
#include <string_view>

int main(int argc, char** argv)
{
    if (argc > 1 && std::string_view{argv[1]} == "--gtest_list_tests")
    {
        std::cout << "Isolated.\n  Runs\n";
    }
    return 0;
}
]=])
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Stale.cpp" [=[
#include <iostream>

int main()
{
    std::cerr << "STALE_DISCOVERY_RAN\n";
    return 37;
}
]=])
    add_executable(StaleTests "${CMAKE_CURRENT_BINARY_DIR}/Stale.cpp")
    target_compile_features(CoreTests PRIVATE cxx_std_23)
    target_compile_features(StaleTests PRIVATE cxx_std_23)
    pangu_register_gtest(TARGET StaleTests BOUNDARY unit AREA stale TIER fast)
    if(FAIL_UNRELATED_BUILD)
        add_custom_target(UnrelatedFailure
            COMMAND "${CMAKE_COMMAND}" -E echo "UNRELATED_BUILD_RAN"
            COMMAND "${CMAKE_COMMAND}" -E false)
        pangu_test_build_dependencies(TARGETS UnrelatedFailure AREA stale TIER fast)
    endif()
    set(nested "${CMAKE_CURRENT_BINARY_DIR}/Nested")
    file(MAKE_DIRECTORY "${nested}")
    file(WRITE "${nested}/CTestTestfile.cmake"
        "add_test(NestedPass \"${CMAKE_COMMAND}\" -E true)\n")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/RunNested.cmake"
        "if(DEFINED ENV{PANGU_CTEST_SELECTION})\n"
        "    message(FATAL_ERROR \"Outer selection reached child CTest\")\n"
        "endif()\n"
        "execute_process(COMMAND \"${CMAKE_CTEST_COMMAND}\" --test-dir \"${nested}\""
        " --no-tests=error -V COMMAND_ERROR_IS_FATAL ANY)\n")
    pangu_register_test(NAME NestedCheck BOUNDARY integration AREA core TIER fast
        COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_BINARY_DIR}/RunNested.cmake")
endif()
