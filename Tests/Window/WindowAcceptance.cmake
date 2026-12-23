cmake_minimum_required(VERSION 4.0)
if(NOT linux)
    execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_LIST_DIR}/ObserveWindow.ps1" -Controls COMMAND_ERROR_IS_FATAL ANY)
endif()
include("${engineSource}/cmake/PanguTestBuildJobs.cmake")
include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
include("${engineSource}/Tests/SceneGraph/SceneProjectFixture.cmake")
_pangu_begin_test_run("${testRoot}")
set(source "${testRoot}/Project")
set(original "${CMAKE_CURRENT_LIST_DIR}/Fixtures/WindowProject")
function(fixture_hash root out)
    file(GLOB_RECURSE files RELATIVE "${root}" "${root}/*")
    set(hashes)
    foreach(path IN LISTS files)
        file(SHA256 "${root}/${path}" hash)
        list(APPEND hashes "${path}=${hash}")
    endforeach()
    set("${out}" "${hashes}" PARENT_SCOPE)
endfunction()
fixture_hash("${original}" before)
file(COPY "${original}/" DESTINATION "${source}")
file(WRITE "${source}/Assets/Scenes/window.scene.json" [=[
{"version":1,"kind":"scene","asset":"00000000000000000000000000000100","nodes":[{"id":"00000000000000000000000000000101","name":"Root","parent":null,"components":[]}],"placements":[],"overrides":[]}
]=])
file(COPY_FILE "${source}/Assets/Input/Gameplay.input.json" "${source}/Assets/Input/Inactive.input.json")
file(READ "${source}/Project.toml" manifest)
if(linux)
    set(origin "${engineSource}/Projects/OriginGame")
    file(COPY "${origin}/Assets/Meshes/wall.gltf" "${origin}/Assets/Meshes/wall-data.bin"
        DESTINATION "${source}/Assets/Meshes")
    file(COPY "${origin}/Assets/Textures/brick.png" "${origin}/Assets/Textures/tile.png"
        DESTINATION "${source}/Assets/Textures")
    file(COPY "${origin}/Shaders/FSL/retained-scene.list" DESTINATION "${source}/Shaders/FSL")
    string(REPLACE "[assets]\n" "[assets]\nmeshes=['Meshes/wall.gltf']\nbaseColorTextures=['Textures/brick.png','Textures/tile.png']\n"
        manifest "${manifest}")
    file(WRITE "${source}/Project.toml" "${manifest}")
    file(WRITE "${source}/Assets/Scenes/window.scene.json" [=[
{
  "version":1,"kind":"scene","asset":"00000000000000000000000000000100",
  "nodes":[{"id":"00000000000000000000000000000101","name":"Panel","parent":null,"components":[
    {"id":"70672e7363656e650000000000000001","fields":[
      {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000001","json":"[0.55,0,0,0,0,0.55,0,0,0,0,1,0,0,0,0.5,1]","reference":null}}
    ]},
    {"id":"70672e7363656e650000000000000002","fields":[
      {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002","json":"\"Meshes/wall.gltf\"","reference":null}},
      {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002","json":"\"Textures/brick.png\"","reference":null}}
    ]}
  ]}],"placements":[],"overrides":[]
}
]=])
endif()
pangu_test_pin_scene_project("${source}")
foreach(mode IN ITEMS Modular Monolithic)
    set(graph "${testRoot}/${mode}")
    file(WRITE "${source}/Project.toml" "${manifest}")
    pangu_test_configure_scene_project("${source}" "${graph}" "${testRoot}/Engine${mode}" Game "${mode}")
    set(suffix)
    if(NOT linux)
        set(suffix ".exe")
    endif()
    if(mode STREQUAL Modular)
        set(exe "PanguGame${suffix}")
    else()
        set(exe "WindowProject${suffix}")
    endif()
    foreach(phase IN ITEMS Default Configured)
        if(phase STREQUAL Configured)
            file(APPEND "${source}/Project.toml" "\n[window]\ntitle='Window Fixture'\nwidth=960\nheight=540\nresizable=true\n")
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
            --target WindowProjectDeployGame COMMAND_ERROR_IS_FATAL ANY
            OUTPUT_FILE "${testRoot}/${mode}-${phase}.log" ERROR_FILE "${testRoot}/${mode}-${phase}.log")
        if(linux)
            execute_process(COMMAND "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/ObserveWaylandWindow.py"
                "${graph}/Deploy/${exe}" "${testRoot}/Observe/${mode}/${phase}" "${phase}"
                RESULT_VARIABLE status)
            if(NOT status STREQUAL "0")
                list(APPEND failed "${mode}:${phase}")
            endif()
        else()
            execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_LIST_DIR}/ObserveWindow.ps1" -Executable "${graph}/Deploy/${exe}"
                -Evidence "${testRoot}/Observe/${mode}/${phase}" -LinkMode "${mode}" -Phase "${phase}"
                COMMAND_ERROR_IS_FATAL ANY)
        endif()
    endforeach()
endforeach()
fixture_hash("${original}" after)
if(NOT before STREQUAL after)
    message(FATAL_ERROR "Window acceptance changed the source project")
endif()
if(failed)
    message(FATAL_ERROR "Window acceptance failed for ${failed}")
endif()
