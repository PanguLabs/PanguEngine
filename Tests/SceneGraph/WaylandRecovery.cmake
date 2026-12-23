cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_HOST_LINUX)
    message(FATAL_ERROR "Wayland GPU recovery requires Linux")
endif()
if(NOT DEFINED rounds)
    set(rounds 50)
endif()
if(NOT rounds MATCHES "^([1-9][0-9]?|100)$")
    message(FATAL_ERROR "Set -Drounds=1..100 for PIE device restarts")
endif()
set(editorTestName SceneGraph.WaylandRecovery)
include("${CMAKE_CURRENT_LIST_DIR}/EditorProjectFixture.cmake")

# 只构建独立宿主，项目副本使用本专项自己的生产构建图。
execute_process(COMMAND "${CMAKE_COMMAND}" --preset linux-tests
    WORKING_DIRECTORY "${engineSource}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build --preset linux-full --parallel "${PANGU_TEST_BUILD_JOBS}"
    --target PanguEditorRecoveryTests WORKING_DIRECTORY "${engineSource}" COMMAND_ERROR_IS_FATAL ANY)
file(READ "${testBase}/Engine/WaylandRecoveryHost.txt" recoveryHost)
pangu_prepare_editor_project()

message(STATUS "Wayland GPU recovery: ${rounds} PIE restarts, evidence in ${testRoot}/Gpu")
execute_process(COMMAND "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/WaylandRecovery.py"
    "${recoveryHost}" "${source}/Project.toml" "${editorHome}" "${testRoot}/Gpu" "${rounds}"
    WORKING_DIRECTORY "${testRoot}" RESULT_VARIABLE status TIMEOUT 1200)
pangu_check_editor_source()
if(NOT status STREQUAL "0")
    message(FATAL_ERROR "Wayland GPU recovery failed (${status}), see ${testRoot}/Gpu")
endif()
message(STATUS "Wayland GPU recovery passed")
