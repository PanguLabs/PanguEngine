cmake_minimum_required(VERSION 4.0)

include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/SceneProjectFixture.cmake")
_pangu_begin_test_run("${testRoot}")
if(CMAKE_HOST_APPLE)
    set(shaderDiagnostic "Project OriginGame: shader unavailable: CompiledShaders/MACOS/Graph.vert.metal")
    set(entryDiagnostic "Game entry failed for project OriginGame, module 001: domain=70672e72656e64 code=1035")
    pangu_test_docking_macos_presentation_limit(shaderControl 1 "${shaderDiagnostic}\n${entryDiagnostic}" user ON)
    pangu_test_docking_macos_presentation_limit(hasToolsControl 1 "${shaderDiagnostic}\n${entryDiagnostic}" user OFF)
    pangu_test_docking_macos_presentation_limit(wrongErrorControl 1 "${shaderDiagnostic}" user ON)
    if(NOT shaderControl STREQUAL "Metal shader compiler unavailable" OR hasToolsControl OR wrongErrorControl)
        message(FATAL_ERROR "The Docking shader diagnostic must qualify only when the Metal tools are missing")
    endif()
endif()
set(origin "${engineSource}/Projects/OriginGame")
set(fixtures "${CMAKE_CURRENT_LIST_DIR}/Fixtures")
set(source "${testRoot}/Source")
set(graph "${testRoot}/Build")
set(game "${testRoot}/Game")
set(editor "${testRoot}/Editor")
set(sceneKey "Scenes/dock.scene.json")
set(module "${source}/Source/OriginGame")
file(MAKE_DIRECTORY "${module}" "${editor}")
file(COPY "${fixtures}/Docking/Assets" "${origin}/Shaders" DESTINATION "${source}")
file(COPY "${origin}/Assets/Meshes" "${origin}/Assets/Textures" DESTINATION "${source}/Assets")
file(COPY "${origin}/Source/OriginGame/OriginGameModule.h" "${fixtures}/ProjectGame.cpp"
    "${fixtures}/Docking/DockingSnapshot.h" "${fixtures}/Docking/DockingProject.h" DESTINATION "${module}")
file(COPY "${engineSource}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${source}")
configure_file("${fixtures}/Docking/ProjectSceneSchema.json" "${source}/Assets/Scenes/project.schema.json" COPYONLY)
file(READ "${source}/Assets/${sceneKey}" dock)
file(READ "${fixtures}/Docking/ProjectSceneComponent.json" control)
string(JSON dock SET "${dock}" nodes 0 components 2 "${control}")
file(WRITE "${source}/Assets/${sceneKey}" "${dock}")
file(READ "${fixtures}/Docking/Project.toml" manifest)
string(REPLACE "name = \"Docking\"" "name = \"OriginGame\"" manifest "${manifest}")
string(REPLACE "\"Scenes/dock.scene.json\"" [=['./Scenes\dock.scene.json']=] manifest "${manifest}")
string(REPLACE "\"Prefabs/engine.prefab.json\"" [=['./Prefabs\engine.prefab.json']=] manifest "${manifest}")
string(APPEND manifest [=[

sceneSchema = './Scenes\project.schema.json'
]=])
file(WRITE "${source}/Project.toml" "${manifest}\nmeshes = [\"Meshes/wall.gltf\"]\n"
    "baseColorTextures = [\"Textures/brick.png\", \"Textures/tile.png\"]\n")
pangu_test_pin_scene_project("${source}")
pangu_test_configure_scene_project("${source}" "${graph}" "${testRoot}/Producer" Game Monolithic)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
    --target OriginGameDeployGame COMMAND_ERROR_IS_FATAL ANY)
if(CMAKE_HOST_WIN32)
    include("${CMAKE_CURRENT_LIST_DIR}/ProjectSceneEditor.cmake")
endif()
# 运行副本只依赖 Cook 成员，源文档留给下面的 Editor 对照。
file(COPY "${graph}/Deploy/" DESTINATION "${game}"
    PATTERN "*.scene.json" EXCLUDE PATTERN "*.prefab.json" EXCLUDE)
file(RENAME "${source}/Assets" "${editor}/Assets")
if(NOT EXISTS "${game}/CompiledAssets/Scenes/dock.scene.recipe" OR
        EXISTS "${game}/CompiledAssets/${sceneKey}" OR EXISTS "${game}/Assets/${sceneKey}" OR
        EXISTS "${game}/Assets/Prefabs/ship.prefab.json" OR EXISTS "${game}/Assets/Prefabs/engine.prefab.json" OR
        EXISTS "${source}/Assets")
    message(FATAL_ERROR "Cooked Docking recipe or source isolation is missing")
endif()
set(executable "${game}/OriginGame")
if(CMAKE_HOST_WIN32)
    string(APPEND executable ".exe")
elseif(CMAKE_HOST_APPLE)
    execute_process(COMMAND /usr/bin/stat -f %Su /dev/console OUTPUT_VARIABLE consoleUser
        OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    pangu_test_macos_shader_tools(metalCompiler)
    file(READ "${game}/Project.run.json" run)
    string(JSON shaderCount LENGTH "${run}" shaders)
    if(NOT metalCompiler AND shaderCount EQUAL 0)
        set(shaderToolsMissing ON)
    endif()
endif()
execute_process(COMMAND "${executable}" --scene "${sceneKey}"
    WORKING_DIRECTORY "${game}" TIMEOUT 60 RESULT_VARIABLE status OUTPUT_VARIABLE gameOut ERROR_VARIABLE gameError)
if(NOT EXISTS "${game}/Docking.snapshot")
    message(FATAL_ERROR "Docking did not write its cooked World snapshot (${status}): ${gameOut}\n${gameError}")
endif()
pangu_test_docking_macos_presentation_limit(presentationUnavailable "${status}" "${gameError}"
    "${consoleUser}" "${shaderToolsMissing}")
if(status STREQUAL "0" AND gameOut MATCHES "Docking Game presented")
    message(STATUS "Docking Game loaded and presented the cooked scene")
elseif(presentationUnavailable)
    message(STATUS "Docking Game loaded the cooked scene and wrote its World snapshot: ${gameError}")
else()
    message(FATAL_ERROR "Docking Game did not present (${status}): ${gameOut}\n${gameError}")
endif()
execute_process(COMMAND "${projectCompare}" WORKING_DIRECTORY "${editor}" COMMAND_ERROR_IS_FATAL ANY)

# 旧项目选择值即使看似场景文件，也交给业务入口解释。
execute_process(COMMAND "${executable}" --scene legacy.scene.json
    WORKING_DIRECTORY "${game}" TIMEOUT 30 RESULT_VARIABLE legacyStatus
    OUTPUT_VARIABLE legacyOut ERROR_VARIABLE legacyError)
pangu_test_docking_macos_presentation_limit(legacyUnavailable "${legacyStatus}" "${legacyError}"
    "${consoleUser}" "${shaderToolsMissing}")
if(NOT legacyOut MATCHES "Docking received the legacy scene selection" OR
        NOT (legacyStatus STREQUAL "0" OR legacyUnavailable))
    message(FATAL_ERROR "Docking did not receive its legacy selection (${legacyStatus}): ${legacyOut}\n${legacyError}")
endif()

# 损坏的部署成员应在进入项目循环前被拒绝。
set(recipe "${game}/CompiledAssets/Scenes/dock.scene.recipe")
file(RENAME "${recipe}" "${recipe}.saved")
file(WRITE "${recipe}" "{")
execute_process(COMMAND "${executable}" --scene "${sceneKey}"
    WORKING_DIRECTORY "${game}" TIMEOUT 30 RESULT_VARIABLE invalidStatus
    OUTPUT_VARIABLE invalidOut ERROR_VARIABLE invalidError)
file(RENAME "${recipe}.saved" "${recipe}")
if(NOT invalidStatus STREQUAL "1" OR NOT invalidError MATCHES "invalid recipe" OR
        invalidOut MATCHES "Docking Game presented")
    message(FATAL_ERROR "Docking accepted a damaged recipe (${invalidStatus}): ${invalidOut}\n${invalidError}")
endif()

file(RENAME "${recipe}" "${recipe}.saved")
execute_process(COMMAND "${executable}" --scene "${sceneKey}"
    WORKING_DIRECTORY "${game}" TIMEOUT 30 RESULT_VARIABLE missingStatus
    OUTPUT_VARIABLE missingOut ERROR_VARIABLE missingError)
file(RENAME "${recipe}.saved" "${recipe}")
if(NOT missingStatus STREQUAL "1" OR NOT missingError MATCHES "cannot read" OR
        missingOut MATCHES "Docking Game presented")
    message(FATAL_ERROR "Docking accepted a missing declared recipe (${missingStatus}): ${missingOut}\n${missingError}")
endif()
if(presentationUnavailable OR legacyUnavailable)
    message(STATUS "Docking macOS presentation pending: ${presentationUnavailable} ${legacyUnavailable}")
endif()
