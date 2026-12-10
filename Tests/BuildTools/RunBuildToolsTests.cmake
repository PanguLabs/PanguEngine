cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/Testing/TestWorkDirectory.cmake")
foreach(required IN ITEMS BINARY_DIR REGEX RESULT_DIR JOBS)
    if(NOT DEFINED PANGU_BUILD_TOOLS_TEST_${required} OR "${PANGU_BUILD_TOOLS_TEST_${required}}" STREQUAL "")
        message(FATAL_ERROR "PANGU_BUILD_TOOLS_TEST_${required} is required")
    endif()
endforeach()
if(NOT PANGU_BUILD_TOOLS_TEST_JOBS MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR "PANGU_BUILD_TOOLS_TEST_JOBS must be a positive integer")
endif()
_pangu_begin_test_run("${PANGU_BUILD_TOOLS_TEST_RESULT_DIR}")
set(report "${PANGU_BUILD_TOOLS_TEST_RESULT_DIR}/result.xml")
set(log "${PANGU_BUILD_TOOLS_TEST_RESULT_DIR}/ctest.log")
execute_process(
    COMMAND
        "${CMAKE_CTEST_COMMAND}" --test-dir "${PANGU_BUILD_TOOLS_TEST_BINARY_DIR}" -R "${PANGU_BUILD_TOOLS_TEST_REGEX}"
        --no-tests=error --output-on-failure --parallel "${PANGU_BUILD_TOOLS_TEST_JOBS}" --output-junit "${report}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
)
file(WRITE "${log}" "${output}\n${error}")
message("${output}\n${error}")
if(NOT result STREQUAL "0")
    message(FATAL_ERROR "BuildTools CTest failed (${result}); preserved log: ${log}")
endif()
if(NOT EXISTS "${report}")
    message(FATAL_ERROR "BuildTools CTest produced no JUnit report: ${report}")
endif()
file(READ "${report}" xml)
if(xml MATCHES "<skipped[ />]" OR xml MATCHES "status=\"(disabled|notrun)\"")
    message(FATAL_ERROR "BuildTools critical test skipped; preserved report: ${report}")
endif()
