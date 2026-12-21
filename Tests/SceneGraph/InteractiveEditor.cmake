cmake_minimum_required(VERSION 4.0)

include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SceneProjectFixture.cmake")
_pangu_begin_test_run("${testRoot}")

set(source "${testRoot}/P")
set(producer "${testRoot}/E")
set(editorGraph "${source}/Build/Windows/Editor/Modular/Release")
set(origin "${engineSource}/Projects/OriginGame")
file(COPY "${origin}/CMakeLists.txt" "${origin}/Project.toml" "${origin}/Assets"
    "${origin}/Shaders" "${origin}/Source" "${origin}/Tests" DESTINATION "${source}")
# 仅在编辑器项目副本中观察鼠标事件、请求捕获和退出。
set(door "${source}/Source/OriginGame/Door.cpp")
file(READ "${door}" originalDoor)
string(REPLACE "door.Opening = !door.Opening;" [=[
        if (pg::test::PiePointerProbe::TryExit(*input))
        {
            return;
        }
        door.Opening = !door.Opening;]=] editorDoor "${originalDoor}")
if(editorDoor STREQUAL originalDoor)
    message(FATAL_ERROR "Missing Door interaction in the Editor fixture")
endif()
set(pointerProbe "${source}/Source/OriginGame/PiePointerProbe.h")
file(COPY_FILE "${CMAKE_CURRENT_LIST_DIR}/PiePointerProbe.h" "${pointerProbe}")
string(REPLACE "bool Opening{};" "bool Opening{};\n    pg::test::PiePointerProbe Pointer{};" editorDoor "${editorDoor}")
string(REPLACE "    if (!door.Closed)" "    door.Pointer.Observe(*input);\n    if (!door.Closed)" editorDoor "${editorDoor}")
file(WRITE "${door}" "#include \"PiePointerProbe.h\"\n${editorDoor}")
pangu_test_pin_scene_project("${source}")
pangu_test_configure_scene_project("${source}" "${editorGraph}" "${producer}" Editor Modular)

function(build_project graph target phase)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
        --target "${target}" RESULT_VARIABLE status
        OUTPUT_FILE "${testRoot}/${phase}.log" ERROR_FILE "${testRoot}/${phase}.log")
    if(NOT status STREQUAL "0")
        message(FATAL_ERROR "${target} failed (${status}), see ${testRoot}/${phase}.log")
    endif()
    string(TIMESTAMP completed "%Y-%m-%dT%H:%M:%SZ" UTC)
    file(APPEND "${testRoot}/build-times.log" "${phase} ${completed}\n")
    message(STATUS "${phase} completed at ${completed}")
endfunction()

build_project("${editorGraph}" OriginGameForEditor prepare-editor)

file(READ "${source}/Assets/Scenes/origin.scene.json" originScene)
string(JSON variantScene SET "${originScene}" asset "\"00000000000000000000000000001100\"")
string(JSON variantScene SET "${variantScene}" nodes 2 components 1 fields 1 value json "\"0.14\"")
string(JSON companionScene SET "${originScene}" asset "\"00000000000000000000000000001200\"")
file(WRITE "${source}/Assets/Scenes/variant.scene.json" "${variantScene}")
file(WRITE "${source}/Assets/Scenes/companion.scene.json" "${companionScene}")
file(READ "${source}/Project.toml" originalManifest)
string(REPLACE "baseColorTextures = [" "baseColorTextures = [\"Textures/spare.png\", " manifest "${originalManifest}")
file(WRITE "${source}/Project.toml" "${manifest}")

function(observe phase executable)
    execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_LIST_DIR}/ObserveInteractiveEditor.ps1" -Executable "${executable}"
        -Project "${source}/Project.toml" -Evidence "${testRoot}/Observe" -Phase "${phase}"
        COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(editor "${producer}/Bin/PanguEditor.exe")
observe(Edit "${editor}")
observe(Dock "${editor}")

set(texture "${editorGraph}/CompiledAssets/Textures/Textures/tile.tex")
file(RENAME "${texture}" "${testRoot}/tile.before.tex")
set(convertedTexture "${editorGraph}/Targets/OriginGameForEditor/CompiledAssets/Textures/Textures/tile.tex")
file(RENAME "${convertedTexture}" "${testRoot}/tile.before-conversion.tex")
observe(Missing "${editor}")
if(EXISTS "${texture}" OR EXISTS "${convertedTexture}")
    message(FATAL_ERROR "The Editor recreated a missing compiled texture")
endif()
build_project("${editorGraph}" OriginGameForEditor build-texture)
file(SHA256 "${texture}" rebuiltTexture)
file(SHA256 "${testRoot}/tile.before.tex" originalTexture)
if(NOT rebuiltTexture STREQUAL originalTexture)
    message(FATAL_ERROR "Explicit build did not restore the same test texture")
endif()
observe(Reopen "${editor}")

file(WRITE "${door}" "${originalDoor}")
file(REMOVE "${pointerProbe}")
file(READ "${source}/Assets/Scenes/variant.scene.json" gameScene)
string(JSON gameScene SET "${gameScene}" asset "\"00000000000000000000000000001000\"")
file(WRITE "${source}/Assets/Scenes/origin.scene.json" "${gameScene}")
set(gameGraph "${source}/Build/Windows/Game/Monolithic/Release")
pangu_test_configure_scene_project("${source}" "${gameGraph}" "${testRoot}/G" Game Monolithic)
build_project("${gameGraph}" OriginGameDeployGame prepare-game)
find_program(ninja NAMES ninja REQUIRED)
execute_process(COMMAND "${ninja}" -C "${gameGraph}" -t commands "Bin/OriginGame.exe"
    OUTPUT_VARIABLE gameCommands COMMAND_ERROR_IS_FATAL ANY)
file(WRITE "${testRoot}/game-target-commands.log" "${gameCommands}")
if(gameCommands MATCHES "(PanguSceneEditor|[/\\\\]ImGui[/\\\\])")
    message(FATAL_ERROR "Standalone Game build graph contains Windows Editor dependencies")
endif()
if(EXISTS "${gameGraph}/Deploy/PanguEditor.exe" OR EXISTS "${gameGraph}/Deploy/PanguEditor-OriginGame.dll")
    message(FATAL_ERROR "Standalone Game deployment contains an Editor product")
endif()
observe(Game "${gameGraph}/Deploy/OriginGame.exe")
