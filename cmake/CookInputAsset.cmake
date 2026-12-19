cmake_minimum_required(VERSION 4.0)

include("${CMAKE_CURRENT_LIST_DIR}/StageProjectShaders.cmake")
_pangu_require_shader_directory("${owner}" "${physicalOwner}" "${root}/Input")
_pangu_require_shader_directory("${owner}" "${physicalOwner}" "${state}")
if(DEFINED id)
    execute_process(COMMAND "${tool}" input-cook --project "${manifest}" --id "${id}"
        --output "${output}" --depfile "${state}/${id}.d" --registration "${state}/${id}.source"
        COMMAND_ERROR_IS_FATAL ANY)
else()
    execute_process(COMMAND "${tool}" input-index --project "${manifest}" --root "${root}" --output "${output}"
        COMMAND_ERROR_IS_FATAL ANY)
endif()
