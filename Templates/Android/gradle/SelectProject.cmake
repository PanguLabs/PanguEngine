cmake_minimum_required(VERSION 4.0)
file(REAL_PATH "${CMAKE_CURRENT_LIST_DIR}/../../.." engine)
include("${engine}/cmake/PanguBuildTool.cmake")
# 首次执行时 AGP 尚未生成原生构建目录，使用引擎的宿主工具引导流程。
pangu_prepare_build_tool(tool "${engine}/Build/Windows")
set(options)
if(NOT policy STREQUAL "")
    list(APPEND options --asset-mode stage --asset-policy "${policy}")
endif()
execute_process(COMMAND "${tool}" projects --engine-root "${engine}" --project "${manifest}" --target Android ${options}
    OUTPUT_VARIABLE description OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
message(STATUS "PanguProject=${description}")
