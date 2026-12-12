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
        "${origin}/Assets/Meshes/A"
        "${origin}/Assets/Meshes/B"
        "${origin}/Assets/Textures"
        "${rpg}/Source/RpgGame"
        "${rpg}/Assets/材质"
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
[assets]
meshes = ["Meshes/A/wall.gltf", 'Meshes\B\wall.gltf']
baseColorTextures = ["Textures/brick.png"]
]=]
)
foreach(asset IN ITEMS Meshes/A/wall.gltf Meshes/B/wall.gltf Textures/brick.png)
    file(WRITE "${origin}/Assets/${asset}" "")
endforeach()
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
file(WRITE "${rpg}/Assets/材质/砖~01.png" "")
file(WRITE "${rpg}/Assets/材质/brick~1.png" "")
file(WRITE "${rpg}/Assets/材质/brick.png" "")
file(
    WRITE "${rpg}/Project.toml"
    "[project]\nname = 'RpgGame'\n[modules]\ngame = 'RpgGame'\n[assets]\n"
    "baseColorTextures = ['材质/砖~01.png', '材质/brick~1.png', '材质/brick.png']\n"
)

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

string(JSON meshCount LENGTH "${json}" 0 assets meshes)
string(JSON textureCount LENGTH "${json}" 0 assets baseColorTextures)
string(JSON legacyMeshCount LENGTH "${json}" 1 assets meshes)
string(JSON legacyTextureCount LENGTH "${json}" 1 assets baseColorTextures)
if(NOT meshCount EQUAL 2 OR NOT textureCount EQUAL 1 OR NOT legacyMeshCount EQUAL 0 OR NOT legacyTextureCount EQUAL 0)
    message(FATAL_ERROR "Unexpected asset collections: ${json}")
endif()
_pangu_expect_manifest_json("${json}" Meshes/A/wall.gltf 0 assets meshes 0)
_pangu_expect_manifest_json("${json}" Meshes/B/wall.gltf 0 assets meshes 1)
_pangu_expect_manifest_json("${json}" Textures/brick.png 0 assets baseColorTextures 0)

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
    _pangu_expect_manifest_json("${commandStdout}" "材质/砖~01.png" 0 assets baseColorTextures 0)
    _pangu_expect_manifest_json("${commandStdout}" "材质/brick~1.png" 0 assets baseColorTextures 1)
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

file(MAKE_DIRECTORY "${bad}/Assets/Meshes")
file(WRITE "${bad}/Assets/Meshes/wall.gltf" "")
file(MAKE_DIRECTORY "${bad}/Assets/Meshes/wall.bin")
file(WRITE "${bad}/Assets/Meshes/wall.bin/child.gltf" "")
set(assetManifest "[project]\nname = 'InvalidGame'\n[modules]\ngame = 'InvalidGame'\n[assets]\n")
file(MAKE_DIRECTORY "${bad}/Assets/Art" "${bad}/Assets/ART")
file(WRITE "${bad}/Assets/Art/a.png" "")
file(WRITE "${bad}/Assets/ART/b.png" "")
set(conflictingDirectories "${assetManifest}baseColorTextures = ['Art/a.png', 'ART/b.png']")
foreach(attempt RANGE 1 2)
    _pangu_reject_manifest("${conflictingDirectories}" "conflicting directory spelling" "assets.baseColorTextures" "ART/b.png")
endforeach()
_pangu_reject_manifest("${assetManifest}baseColorTextures = ['ART/b.png', 'Art/a.png']"
    "conflicting directory spelling" "assets.baseColorTextures" "Art/a.png")
file(WRITE "${bad}/Assets/Art/a.gltf" "")
file(WRITE "${bad}/Project.toml" "${assetManifest}meshes = ['Art/a.gltf']\nbaseColorTextures = ['ART/b.png']\n")
_pangu_run_project_command(PASS "" "${tool}" projects --engine-root "${engine}" --project "${bad}")
_pangu_expect_manifest_json("${commandStdout}" Art/a.gltf 0 assets meshes 0)
_pangu_expect_manifest_json("${commandStdout}" ART/b.png 0 assets baseColorTextures 0)
file(MAKE_DIRECTORY "${bad}/Assets/Textures")
file(WRITE "${bad}/Assets/Textures/a;b.png" "")
_pangu_reject_manifest("${assetManifest}baseColorTextures = ['Textures/a;b.png']"
    "assets.baseColorTextures: Textures/a;b.png cannot be an independent CMake build output")
file(REMOVE "${bad}/Assets/Textures/a;b.png")
foreach(stem IN ITEMS "a;b" "a[b" "a]b")
    file(WRITE "${bad}/Assets/Meshes/${stem}.gltf" "")
    _pangu_reject_manifest("${assetManifest}meshes = ['Meshes/${stem}.gltf']" "assets.meshes: Meshes/${stem}.gltf"
        "cannot be an independent CMake build output")
    file(REMOVE "${bad}/Assets/Meshes/${stem}.gltf")
endforeach()
_pangu_reject_manifest(
    "${assetManifest}meshes = ['Meshes/wall.gltf', 'Meshes\\wall.gltf']"
    "assets.meshes"
    "Meshes\\wall.gltf"
    "conflicting"
)
_pangu_reject_manifest(
    "${assetManifest}meshes = ['Meshes/wall.gltf', 'meshes/WALL.gltf']"
    "assets.meshes"
    "meshes/WALL.gltf"
    "conflicting"
)
_pangu_reject_manifest(
    "${assetManifest}meshes = ['Meshes/wall.gltf', 'Meshes/wall.bin/child.gltf']"
    "assets.meshes"
    "Meshes/wall.bin/child.gltf"
    "conflicting"
)
_pangu_reject_manifest(
    "${assetManifest}meshes = ['Meshes/wall.bin/child.gltf', 'Meshes/wall.gltf']"
    "assets.meshes"
    "Meshes/wall.gltf"
    "conflicting"
)
_pangu_reject_manifest("${assetManifest}meshes = ['../wall.gltf']" "assets.meshes" "../wall.gltf")
_pangu_reject_manifest("${assetManifest}meshes = ['C:/wall.gltf']" "assets.meshes" "C:/wall.gltf")
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['Textures/wall.jpg']"
    "assets.baseColorTextures"
    "Textures/wall.jpg"
)
_pangu_reject_manifest("${assetManifest}meshes = [42]" "assets.meshes" "42")
_pangu_reject_manifest("${assetManifest}baseColorTextures = 'brick.png'" "assets.baseColorTextures" "brick.png")
_pangu_reject_manifest("${assetManifest}meshes = ['missing.gltf']" "assets.meshes" "missing.gltf" "regular file")
if(NOT CMAKE_HOST_WIN32)
    file(WRITE "${bad}/outside.gltf" "")
    file(CREATE_LINK "${bad}/outside.gltf" "${bad}/Assets/linked.gltf" SYMBOLIC)
    _pangu_reject_manifest("${assetManifest}meshes = ['linked.gltf']" "assets.meshes" "linked.gltf" "inside Assets")

    file(MAKE_DIRECTORY "${bad}/Assets/A" "${bad}/Assets/B" "${bad}/Assets/Raw")
    file(WRITE "${bad}/Assets/Raw/tile.a" "")
    file(WRITE "${bad}/Assets/Raw/tile.b" "")
    file(CREATE_LINK "../Raw/tile.a" "${bad}/Assets/A/tile.png" SYMBOLIC)
    file(CREATE_LINK "../Raw/tile.b" "${bad}/Assets/B/tile.png" SYMBOLIC)
    file(WRITE "${bad}/Project.toml" "${assetManifest}baseColorTextures = ['A/tile.png', 'B/tile.png']")
    _pangu_run_project_command(PASS "" "${tool}" projects --engine-root "${engine}" --project "${bad}")
    _pangu_expect_manifest_json("${commandStdout}" A/tile.png 0 assets baseColorTextures 0)
    _pangu_expect_manifest_json("${commandStdout}" B/tile.png 0 assets baseColorTextures 1)
endif()

file(MAKE_DIRECTORY "${bad}/Assets/Textures")
file(WRITE "${bad}/Assets/Textures/É.png" "")
if(NOT EXISTS "${bad}/Assets/Textures/é.png")
    # 源宿主允许两个 Unicode 拼写同时存在，部署输出仍需要检查大小写冲突。
    file(WRITE "${bad}/Assets/Textures/é.png" "")
endif()
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['Textures/É.png', 'Textures/é.png']"
    "assets.baseColorTextures"
    "Textures/é.png"
    "conflicting"
)
string(ASCII 204 129 combiningAcute)
set(decomposed "Textures/e${combiningAcute}.png")
if(NOT EXISTS "${bad}/Assets/${decomposed}")
    file(WRITE "${bad}/Assets/${decomposed}" "")
endif()
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['Textures/é.png', '${decomposed}']"
    "assets.baseColorTextures"
    "${decomposed}"
    "conflicting"
)

file(MAKE_DIRECTORY "${bad}/Assets/LongDirectory" "${bad}/Assets/LONGDI~1")
file(WRITE "${bad}/Assets/LongDirectory/tile.png" "")
file(WRITE "${bad}/Assets/LONGDI~1/tile.png" "")
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['LongDirectory/tile.png', 'LONGDI~1/tile.png']"
    "assets.baseColorTextures"
    "LONGDI~1/tile.png"
    "conflicting"
)
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['LONGDI~1/tile.png', 'LongDirectory/tile.png']"
    "assets.baseColorTextures"
    "LongDirectory/tile.png"
    "conflicting"
)
file(MAKE_DIRECTORY "${bad}/Assets/Répertoire" "${bad}/Assets/RÉPERT~1")
file(WRITE "${bad}/Assets/Répertoire/tile.png" "")
file(WRITE "${bad}/Assets/RÉPERT~1/tile.png" "")
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['Répertoire/tile.png', 'RÉPERT~1/tile.png']"
    "assets.baseColorTextures"
    "RÉPERT~1/tile.png"
    "conflicting"
)
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['RÉPERT~1/tile.png', 'Répertoire/tile.png']"
    "assets.baseColorTextures"
    "Répertoire/tile.png"
    "conflicting"
)
file(WRITE "${bad}/Assets/Textures/LongTextureName.png" "")
file(WRITE "${bad}/Assets/Textures/LONGTE~1.png" "")
_pangu_reject_manifest(
    "${assetManifest}baseColorTextures = ['Textures/LongTextureName.png', 'Textures/LONGTE~1.png']"
    "assets.baseColorTextures"
    "Textures/LONGTE~1.png"
    "conflicting"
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
