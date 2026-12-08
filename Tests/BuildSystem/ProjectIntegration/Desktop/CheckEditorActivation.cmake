foreach(name IN ITEMS FixtureGameA FixtureGameB)
    configure(Modular Editor "${fixture}" "${name}")
    _pangu_build_project_fixture("${name}ForEditor")
endforeach()
set(hosts "${producer}/Bin/PanguEditor${suffix}")
_pangu_run_project_command(PASS "" ${entryEnvironment} "${hosts}")
_pangu_run_project_command(PASS "FixtureEditor registered for FixtureGameA"
    ${entryEnvironment} "${hosts}" --project "${entryProjectFixtureGameA}/Project.toml")
_pangu_require_test_text("${commandOutput}" "FixtureGameA activated")
_pangu_reject_test_text("${commandStdout}" "game A start")
_pangu_run_project_command(PASS "FixtureGameB activated"
    ${entryEnvironment} "${hosts}" --project "${entryProjectFixtureGameB}/Project.toml")
_pangu_reject_test_text("${commandStdout}" "game B start")
_pangu_reject_test_text("${commandOutput}" "FixtureEditor")
set(manifest "${binary}/Project.run.json")
file(READ "${manifest}" json)
set(selectedRoot "${entryProjectFixtureGameB}")
set(otherRoot "${PANGU_TEST_ROOT}/Other/FixtureGameB")
file(MAKE_DIRECTORY "${otherRoot}")
string(
    JSON misplaced
    SET "${json}"
    sourceRoot
    "\"${otherRoot}\""
)
string(
    JSON misplaced
    SET "${misplaced}"
    modules
    "[]"
)
file(WRITE "${manifest}" "${misplaced}")
_pangu_run_project_command(
    FAIL
    "Project source owner mismatch"
    ${entryEnvironment} "${hosts}"
    --project
    "${selectedRoot}/Project.toml"
)
_pangu_require_test_text("${commandOutput}" "selected=${selectedRoot}")
_pangu_require_test_text("${commandOutput}" "deployed=${otherRoot}")
string(
    JSON modulePath
    GET "${json}"
    modules
    0
    path
)
cmake_path(GET manifest PARENT_PATH directory)
cmake_path(ABSOLUTE_PATH modulePath BASE_DIRECTORY "${directory}" NORMALIZE)
# 合法的 16 字节身份与真实 Query 不匹配，应在 Module 接纳阶段失败。
set(wrongId "\"00000000000000000000000000000001\"")
string(
    JSON wrong
    SET "${json}"
    modules
    0
    id
    "${wrongId}"
)
string(
    JSON wrong
    SET "${wrong}"
    gameModuleId
    "${wrongId}"
)
file(WRITE "${manifest}" "${wrong}")
_pangu_run_project_command(
    FAIL
    "EngineHost startup failed"
    ${entryEnvironment} "${hosts}"
    --project
    "${entryProjectFixtureGameB}/Project.toml"
)
file(WRITE "${manifest}" "${json}")
file(RENAME "${modulePath}" "${modulePath}.missing")
_pangu_run_project_command(
    FAIL
    "${modulePath}"
    ${entryEnvironment} "${hosts}"
    --project
    "${entryProjectFixtureGameB}/Project.toml"
)
file(RENAME "${modulePath}.missing" "${modulePath}")
