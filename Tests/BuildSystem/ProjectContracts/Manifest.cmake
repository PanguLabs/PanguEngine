cmake_minimum_required(VERSION 4.0)
include("${projectFixtures}/ProjectTestHelpers.cmake")
cmake_path(NORMAL_PATH PANGU_TEST_ROOT)
_pangu_begin_test_run("${PANGU_TEST_ROOT}")

set(toolSource "${PANGU_TEST_ROOT}/ToolFixture")
set(toolBinary "${PANGU_TEST_ROOT}/ToolBuild")
file(MAKE_DIRECTORY "${toolSource}")
file(
    WRITE "${toolSource}/CMakeLists.txt"
    "cmake_minimum_required(VERSION 4.0)\n"
    "project(ProjectManifestFixture LANGUAGES NONE)\n"
    "include([=[${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguBuildTool.cmake]=])\n"
    "pangu_prepare_build_tool(tool)\n"
    "file(WRITE \"\${CMAKE_BINARY_DIR}/tool.txt\" \"\${tool}\")\n"
)
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -S
    "${toolSource}"
    -B
    "${toolBinary}"
    -G
    Ninja
)
file(READ "${toolBinary}/tool.txt" tool)

set(engine "${PANGU_TEST_ROOT}/FixtureEngine")
# 夹具目录与清单名称不同，用例验证项目身份来自清单。
set(origin "${engine}/Projects/OriginProject")
set(x1 "${engine}/Projects/X1Project")
set(rpg "${PANGU_TEST_ROOT}/角色游戏 🎮")
file(
    MAKE_DIRECTORY
        "${x1}/Source/X1Game"
        "${x1}/Assets"
        "${engine}/Projects/NoManifest"
        "${origin}/Source/OriginGame"
        "${origin}/Source/OriginEditor"
        "${rpg}/Source/RpgGame"
)
file(WRITE "${x1}/Assets/legacy.png" "")
file(
    WRITE "${origin}/Project.toml"
    [=[
[project]
name = "OriginGame"
[modules]
game = "OriginGame"
editor = "OriginEditor"
]=]
)
file(
    WRITE "${x1}/Project.toml"
    [=[
[project]
name = "X1Game"
[modules]
game = "X1Game"
[plugins]
editor = [
    { id = "x1.inspector", modules = ["X1Inspector"] },
]
]=]
)
file(
    WRITE "${rpg}/Project.toml"
    "[project]\nname = 'RpgGame'\n[modules]\ngame = 'RpgGame'\n"
)

_pangu_run_project_command(FAIL "Author assets require AssetStage.json"
    "${tool}" projects --engine-root "${engine}" --project "${x1}")
file(REMOVE "${x1}/Assets/legacy.png")

function(_pangu_expect_manifest_json json expected)
    string(JSON actual GET "${json}" ${ARGN})
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Expected '${expected}' at ${ARGN}, got '${actual}' in:\n${json}")
    endif()
endfunction()

_pangu_run_project_command(
    PASS
    ""
    "${tool}"
    projects
    --engine-root
    "${engine}"
)
set(json "${commandStdout}")
_pangu_expect_manifest_json("${json}" "Pangu Application" 0 window title)
_pangu_expect_manifest_json("${json}" "720" 0 window width)
_pangu_expect_manifest_json("${json}" "480" 0 window height)
string(JSON policyType TYPE "${json}" 0 assetPolicy)
if(NOT policyType STREQUAL "NULL")
    message(FATAL_ERROR "Empty project selected an asset policy")
endif()
string(JSON count LENGTH "${json}")
if(NOT count EQUAL 2)
    message(FATAL_ERROR "Expected two discovered projects, got: ${json}")
endif()
_pangu_expect_manifest_json(
    "${json}"
    OriginGame
    0
    name
)
_pangu_expect_manifest_json(
    "${json}"
    X1Game
    1
    name
)
_pangu_expect_manifest_json(
    "${json}"
    "${origin}"
    0
    root
)
_pangu_expect_manifest_json(
    "${json}"
    OriginGame
    0
    game
)
_pangu_expect_manifest_json(
    "${json}"
    OriginEditor
    0
    editor
)
string(
    JSON editorType
    TYPE "${json}"
    1
    editor
)
string(
    JSON gamePlugins
    LENGTH "${json}"
    1
    plugins
    game
)
string(
    JSON editorPlugins
    LENGTH "${json}"
    0
    plugins
    editor
)
if(NOT editorType STREQUAL "NULL" OR NOT gamePlugins EQUAL 0 OR NOT editorPlugins EQUAL 0)
    message(FATAL_ERROR "Expected null editor and empty plugin defaults: ${json}")
endif()
_pangu_expect_manifest_json(
    "${json}"
    x1.inspector
    1
    plugins
    editor
    0
    id
)
_pangu_expect_manifest_json(
    "${json}"
    X1Inspector
    1
    plugins
    editor
    0
    modules
    0
)

foreach(index IN ITEMS 0 1)
    foreach(field IN ITEMS assets input)
        string(JSON value ERROR_VARIABLE missing GET "${json}" ${index} "${field}")
        if(NOT missing)
            message(FATAL_ERROR "Empty project produced ${field}: ${json}")
        endif()
    endforeach()
endforeach()

foreach(selection IN ITEMS "${rpg}" "${rpg}/Project.toml")
    _pangu_run_project_command(
        PASS
        ""
        "${tool}"
        projects
        --engine-root
        "${engine}"
        --project
        "${selection}"
    )
    string(JSON count LENGTH "${commandStdout}")
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "Expected only the explicit project: ${commandStdout}")
    endif()
    _pangu_expect_manifest_json(
        "${commandStdout}"
        RpgGame
        0
        name
    )
    _pangu_expect_manifest_json(
        "${commandStdout}"
        "${rpg}"
        0
        root
    )
endforeach()

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    # ext4 接受非法 UTF-8 文件名字节，清单本身仍是有效 TOML。
    string(ASCII 255 invalidByte)
    set(invalidPath "${engine}/Projects/Z-InvalidUtf8${invalidByte}")
    file(MAKE_DIRECTORY "${invalidPath}/Source/BadEncoding")
    file(WRITE "${invalidPath}/Project.toml" "[project]\nname = 'BadEncoding'\n[modules]\ngame = 'BadEncoding'\n")
    execute_process(
        COMMAND
            "${tool}" projects --engine-root "${engine}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE stdout
        ERROR_VARIABLE stderr
    )
    if(NOT result EQUAL 1 OR NOT stdout STREQUAL "")
        message(FATAL_ERROR "Expected project path encoding error with empty stdout, got exit ${result}")
    endif()
    _pangu_require_test_text("${stderr}" "Z-InvalidUtf8")
    _pangu_require_test_text("${stderr}" "Project.toml")
    _pangu_require_test_text("${stderr}" "UTF-8")
    file(REMOVE "${invalidPath}/Project.toml")
endif()

set(bad "${engine}/Projects/Invalid")
file(MAKE_DIRECTORY "${bad}/Source/InvalidGame")
function(_pangu_reject_manifest body diagnostic)
    file(WRITE "${bad}/Project.toml" "${body}")
    _pangu_run_project_command(
        FAIL
        "${diagnostic}"
        "${tool}"
        projects
        --engine-root
        "${engine}"
    )
    _pangu_require_test_text("${commandOutput}" "${bad}/Project.toml")
    foreach(input IN LISTS ARGN)
        _pangu_require_test_text("${commandOutput}" "${input}")
    endforeach()
    if(NOT commandStdout STREQUAL "")
        message(FATAL_ERROR "Invalid project published a partial result: ${commandStdout}")
    endif()
endfunction()
_pangu_reject_manifest("[project]\nname = 'InvalidGame'\n" "game")
_pangu_reject_manifest("[project]\nname = 'InvalidGame'\n[modules]\ngame = 'Absent'\n" "Source/Absent")
_pangu_reject_manifest("[project]\nname = 'InvalidGame'\n[modules]\ngame = 'directory/game'\n" "game")
_pangu_reject_manifest(
    [=[
[project]
name = "InvalidGame"
[modules]
game = 'directory\game'
]=]
    "game"
)
_pangu_reject_manifest("[project]\nname = 'InvalidGame'\n[modules]\ngame = 42\n" "game")
foreach(module IN ITEMS My-Game 2Game class)
    file(MAKE_DIRECTORY "${bad}/Source/${module}")
    _pangu_reject_manifest("[project]\nname = '2-Game'\n[modules]\ngame = '${module}'\n" "C++ namespace")
endforeach()
_pangu_reject_manifest(
    "[project]\nname = 'InvalidGame'\n[modules]\ngame = 'InvalidGame'\n[plugins]\neditor = [{ id = 'x1.inspector', modules = [42] }]\n"
    "plugins.editor"
)

foreach(collision IN ITEMS project module)
    if(collision STREQUAL "project")
        set(name "x1GAME")
        set(game "InvalidGame")
    else()
        set(name "InvalidGame")
        set(game "x1GAME")
    endif()
    file(MAKE_DIRECTORY "${bad}/Source/${game}")
    file(WRITE "${bad}/Project.toml" "[project]\nname = '${name}'\n[modules]\ngame = '${game}'\n")
    _pangu_run_project_command(
        FAIL
        "Duplicate ${collision}"
        "${tool}"
        projects
        --engine-root
        "${engine}"
    )
    _pangu_require_test_text("${commandOutput}" "${bad}/Project.toml")
    _pangu_require_test_text("${commandOutput}" "${x1}/Project.toml")
endforeach()
