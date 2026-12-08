cmake_minimum_required(VERSION 4.0)

# 复用 Game Monolithic 消费图，直接执行三个可显式构建的目标。
_pangu_build_project_fixture(MyGameProbe)
file(STRINGS "${binary}/MyGameProbe.path" probe LIMIT_COUNT 1)
_pangu_run_project_command(PASS "" "${probe}")

find_program(python NAMES python3 python REQUIRED)
set(runner "${CMAKE_CURRENT_LIST_DIR}/RunGTestCase.py")
set(targets MyGameGameplayPluginTests MyGamePluginCollaborationTests)
set(cases GameplayPlugin.DependsOnPhysics ProjectPluginCollaboration.RegistersProviderFirst)
foreach(target case IN ZIP_LISTS targets cases)
    _pangu_build_project_fixture("${target}")
    file(STRINGS "${binary}/${target}.path" executable LIMIT_COUNT 1)
    _pangu_run_project_command(PASS "" "${python}" -B "${runner}" "${executable}" "${case}" "${PANGU_TEST_ROOT}")
    message(STATUS "${commandStdout}")
endforeach()
_pangu_run_project_command(FAIL "Expected one completed GoogleTest case" "${python}" -B "${runner}"
    "${executable}" ProjectPluginCollaboration.MissingCase "${PANGU_TEST_ROOT}")

_pangu_run_project_command(PASS "" "${CMAKE_CTEST_COMMAND}" --test-dir "${binary}" --show-only=json-v1)
foreach(oldName IN ITEMS MyGameProbe
    MyGameGameplayPluginTests.GameplayPlugin.DependsOnPhysics
    MyGamePluginCollaborationTests.ProjectPluginCollaboration.RegistersProviderFirst)
    _pangu_reject_test_text("${commandStdout}" "\"${oldName}\"")
endforeach()
