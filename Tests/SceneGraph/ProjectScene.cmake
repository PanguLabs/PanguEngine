cmake_minimum_required(VERSION 4.0)

include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${testRoot}")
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
execute_process(COMMAND git -C "${engineSource}" rev-parse HEAD OUTPUT_FILE "${source}/Engine.commit"
    COMMAND_ERROR_IS_FATAL ANY)
set(platformArgs)
if(CMAKE_TOOLCHAIN_FILE)
    list(APPEND platformArgs "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${graph}" -G Ninja
    "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${testRoot}/Producer"
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    -DCMAKE_BUILD_TYPE=Release ${platformArgs} -DPANGU_LINK_MODE=Monolithic
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}" COMMAND_ERROR_IS_FATAL ANY)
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
endif()
execute_process(COMMAND "${executable}" --scene "${sceneKey}"
    WORKING_DIRECTORY "${game}" TIMEOUT 60 RESULT_VARIABLE status OUTPUT_VARIABLE gameOut ERROR_VARIABLE gameError)
if(NOT EXISTS "${game}/Docking.snapshot")
    message(FATAL_ERROR "Docking did not write its cooked World snapshot (${status}): ${gameOut}\n${gameError}")
endif()
if(status STREQUAL "0" AND gameOut MATCHES "Docking Game presented")
    message(STATUS "Docking Game loaded and presented the cooked scene")
elseif(CMAKE_HOST_APPLE AND status STREQUAL "1" AND gameError MATCHES "No renderer device available")
    message(STATUS "Docking Game loaded the cooked scene. This macOS host has no renderer device.")
else()
    message(FATAL_ERROR "Docking Game did not present (${status}): ${gameOut}\n${gameError}")
endif()
execute_process(COMMAND "${projectCompare}" WORKING_DIRECTORY "${editor}" COMMAND_ERROR_IS_FATAL ANY)

# 旧项目选择值即使看似场景文件，也交给业务入口解释。
execute_process(COMMAND "${executable}" --scene legacy.scene.json
    WORKING_DIRECTORY "${game}" TIMEOUT 30 RESULT_VARIABLE legacyStatus
    OUTPUT_VARIABLE legacyOut ERROR_VARIABLE legacyError)
if(NOT legacyOut MATCHES "Docking received the legacy scene selection" OR
        NOT (legacyStatus STREQUAL "0" OR
             (CMAKE_HOST_APPLE AND legacyStatus STREQUAL "1" AND legacyError MATCHES "No renderer device available")))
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
