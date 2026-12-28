cmake_minimum_required(VERSION 4.0)
include("${state}/Native.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../StageProjectShaders.cmake")
_pangu_require_shader_directory("${owner}" "${owner}" "${state}")
file(LOCK "${state}/Package.lock" GUARD PROCESS TIMEOUT 300)
include("${CMAKE_CURRENT_LIST_DIR}/StageBundle.cmake")

execute_process(COMMAND ${verify} --publish-ios-bundle "${appRoot}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${tool}" recover-ios-receipt "${appRoot}"
    RESULT_VARIABLE recoveryResult ERROR_VARIABLE recoveryError)
if(NOT recoveryResult STREQUAL "0")
    message(WARNING "iOS App 已交付，辅助回执待恢复: ${recoveryError}")
endif()
message(STATUS "iOS asset stage verified: ${appRoot} (${batch})")
