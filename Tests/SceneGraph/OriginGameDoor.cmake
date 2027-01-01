cmake_minimum_required(VERSION 4.0)

# 与 DoorTrajectory.GameEntryAndEditorPlayMatchEveryFixedStep 相同的 12 步位姿。
function(_pangu_verify_origin_trajectory output)
    string(REGEX MATCHALL "origin (step=[^\r\n]+|trajectory [^\r\n]+)" actual "${output}")
    set(expected)
    foreach(device IN ITEMS E FaceSouth)
        set(index 0)
        foreach(x IN ITEMS 0.482400 0.514800 0.547200 0.514800 0.482400 0.450000
                           0.482400 0.514800 0.547200 0.579600 0.601200 0.601200)
            math(EXPR index "${index} + 1")
            list(APPEND expected "origin step=${index} x=${x}")
        endforeach()
        list(APPEND expected "origin trajectory ${device} steps=12")
    endforeach()
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Unexpected OriginGame trajectory: ${actual}")
    endif()
endfunction()

if(NOT CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    return()
endif()

include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${testRoot}")
set(origin "${engineSource}/Projects/OriginGame")
set(source "${testRoot}/OriginGame")
set(graph "${source}/Build/${platform}/Tests/Project")
file(COPY "${origin}/Assets" "${origin}/Shaders" "${origin}/Source" "${origin}/Tests"
    "${origin}/CMakeLists.txt" "${origin}/Project.toml" "${origin}/AssetStage.json" DESTINATION "${source}")
execute_process(COMMAND git -C "${engineSource}" rev-parse HEAD OUTPUT_FILE "${source}/Engine.commit"
    COMMAND_ERROR_IS_FATAL ANY)

set(platformArgs)
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND platformArgs "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${graph}" -G Ninja
    "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${testRoot}/Producer"
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    -DCMAKE_BUILD_TYPE=Release ${platformArgs} -DPANGU_LINK_MODE=Monolithic -DBUILD_TESTING=ON
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
    --target PanguDoorTests PanguDoorTrajectoryTests COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${graph}" --output-on-failure
    --no-tests=error -R "^(PanguDoorTests[.]DoorSimulation|PanguDoorTrajectoryTests[.]DoorTrajectory)[.]"
    COMMAND_ERROR_IS_FATAL ANY)

set(cases
    PanguDoorTests.DoorSimulation.ReverseFromCurrentPose
    PanguDoorTests.DoorSimulation.MultiplePresses
    PanguDoorTests.DoorSimulation.RenameAndRestart
    PanguDoorTests.DoorSimulation.DrawTwice
    PanguDoorTests.DoorSimulation.FailedPoseCanRetryAndReverse
    PanguDoorTests.DoorSimulation.FailedEarlierWriteLeavesBothDoorsAtCommittedProgress
    PanguDoorTrajectoryTests.DoorTrajectory.GameplayRegistration
    PanguDoorTrajectoryTests.DoorTrajectory.GameEntryAndEditorPlayMatchEveryFixedStep)
foreach(case IN LISTS cases)
    string(REGEX REPLACE "^.*[.]" "" test "${case}")
    set(xml "${source}/Build/${platform}/Tests/${case}/result.xml")
    if(NOT EXISTS "${xml}")
        message(FATAL_ERROR "Missing current ${case} XML: ${xml}")
    endif()
    file(READ "${xml}" result)
    if(NOT result MATCHES "<testsuites tests=\"1\" failures=\"0\" disabled=\"0\" errors=\"0\""
        OR NOT result MATCHES "<testcase name=\"${test}\"[^\n]*status=\"run\"[^\n]*result=\"completed\"")
        message(FATAL_ERROR "Unexpected ${case} XML: ${xml}")
    endif()
endforeach()
