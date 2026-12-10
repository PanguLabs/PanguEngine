cmake_minimum_required(VERSION 4.0)
include("${PANGU_SOURCE_ROOT}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")

foreach(level IN ITEMS -1 5 1.5 invalid)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/InvalidLogLevel" -B "${PANGU_TEST_ROOT}/Build" -G Ninja
            "-DPANGU_SOURCE_ROOT=${PANGU_SOURCE_ROOT}" "-DPANGU_LOG_COMPILED_MIN_LEVEL=${level}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    file(APPEND "${PANGU_TEST_ROOT}/commands.log" "level=${level} exit=${result}\n${output}\n${error}\n")
    if(result STREQUAL "0" OR NOT error MATCHES "PANGU_LOG_COMPILED_MIN_LEVEL must be an integer from 0 to 4")
        message(FATAL_ERROR "日志级别 '${level}' 的配置诊断不符合预期 (exit=${result})\n${output}\n${error}")
    endif()
endforeach()
