cmake_minimum_required(VERSION 4.0)
if(CMAKE_HOST_APPLE)
    include("${engineSource}/Tests/SceneGraph/SceneProjectFixture.cmake")
    pangu_test_macos_shader_tools(metalTools)
    execute_process(COMMAND "${macObserver}" --test-restored-frame COMMAND_ERROR_IS_FATAL ANY TIMEOUT 20)
    execute_process(COMMAND "${macObserver}" --preflight RESULT_VARIABLE preflight TIMEOUT 20)
    if(NOT preflight MATCHES "^(0|77)$")
        message(FATAL_ERROR "AppKit Game preflight failed (${preflight})")
    endif()
    if(preflight STREQUAL "77" OR NOT metalTools)
        message(STATUS "AppKit Game acceptance pending (observer=${preflight}, metal and metallib=${metalTools})")
        return()
    endif()
    file(LOCK "$ENV{HOME}/PanguEngineBuild/macOS/Tests/AppKitDesktop.lock" GUARD PROCESS TIMEOUT 30)
    string(RANDOM LENGTH 16 ALPHABET 0123456789abcdef runId)
    set(testRoot "${testRoot}/${runId}")
elseif(NOT linux)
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
pangu_generate_fixture_assets("${source}")
file(READ "${source}/AssetStage.json" policy)
if(linux OR CMAKE_HOST_APPLE)
    set(origin "${engineSource}/Projects/OriginGame")
    file(COPY "${origin}/Assets/Meshes/wall.gltf" "${origin}/Assets/Meshes/wall-data.bin"
        DESTINATION "${source}/Assets/Meshes")
    file(COPY "${origin}/Assets/Textures/brick.png" "${origin}/Assets/Textures/tile.png"
        DESTINATION "${source}/Assets/Textures")
    file(COPY "${origin}/Shaders/FSL/retained-scene.list" DESTINATION "${source}/Shaders/FSL")
    set(docking "${engineSource}/Tests/SceneGraph/Fixtures/Docking/Assets")
    file(COPY "${docking}/Meshes" "${docking}/Textures" "${docking}/Materials" DESTINATION "${source}/Assets")
    string(JSON policy SET "${policy}" cook roots 2 "\"00000000000000000000000000006001\"")
    file(WRITE "${source}/Assets/Scenes/window.scene" [=[
{
  "version":2,"kind":"scene","asset":"00000000000000000000000000000100",
  "nodes":[{"id":"00000000000000000000000000000101","name":"Panel","parent":null,"components":[
    {"id":"70672e7363656e650000000000000001","fields":[
      {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000001","json":"[0.55,0,0,0,0,0.55,0,0,0,0,1,0,0,0,0.5,1]","reference":null}}
    ]},
    {"id":"70672e7363656e650000000000000002","fields":[
      {"id":"00000000000000000000000000000001","value":{"type":"70672e7363656e650000000000000002","json":"{\"asset\":\"00000000000000000000000000004000\",\"subId\":0}","reference":null}},
      {"id":"00000000000000000000000000000002","value":{"type":"70672e7363656e650000000000000002","json":"{\"asset\":\"00000000000000000000000000006000\",\"subId\":0}","reference":null}}
    ]}
  ]}],"placements":[],"overrides":[]
}
]=])
endif()
pangu_test_pin_scene_project("${source}")
foreach(mode IN ITEMS Modular Monolithic)
    set(graph "${testRoot}/${mode}")
    file(WRITE "${source}/AssetStage.json" "${policy}")
    pangu_test_configure_scene_project("${source}" "${graph}" "${testRoot}/Engine${mode}" Game "${mode}")
    set(suffix)
    if(CMAKE_HOST_WIN32)
        set(suffix ".exe")
    endif()
    if(mode STREQUAL Modular)
        set(exe "PanguGame${suffix}")
    else()
        set(exe "WindowProject${suffix}")
    endif()
    foreach(phase IN ITEMS Default Configured)
        if(phase STREQUAL Configured)
            string(JSON configured SET "${policy}" window
                [=[{"title":"Window Fixture","width":960,"height":540,"mode":"Windowed","resizable":true}]=])
            file(WRITE "${source}/AssetStage.json" "${configured}")
        endif()
        set(receipt "${graph}/Generated/AssetStage/Deploy/LatestReceipt.json")
        file(REMOVE "${receipt}")
        execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
            --target WindowProjectDeployGame COMMAND_ERROR_IS_FATAL ANY
            OUTPUT_FILE "${testRoot}/${mode}-${phase}.log" ERROR_FILE "${testRoot}/${mode}-${phase}.log")
        pangu_verify_fixture_stage("${source}" "${receipt}")
        if(CMAKE_HOST_APPLE)
            set(evidence "${testRoot}/Observe/${mode}/${phase}")
            file(MAKE_DIRECTORY "${evidence}")
            execute_process(COMMAND "${macObserver}" "${fixtureStage}/${exe}" "${evidence}" "${phase}"
                RESULT_VARIABLE status TIMEOUT 240)
            if(NOT status STREQUAL "0")
                list(APPEND failed "${mode}:${phase} (${status}), see ${evidence}")
            endif()
        elseif(linux)
            execute_process(COMMAND "${python}" -B "${CMAKE_CURRENT_LIST_DIR}/ObserveWaylandWindow.py"
                "${fixtureStage}/${exe}" "${testRoot}/Observe/${mode}/${phase}" "${phase}"
                RESULT_VARIABLE status)
            if(NOT status STREQUAL "0")
                list(APPEND failed "${mode}:${phase}")
            endif()
        else()
            execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_LIST_DIR}/ObserveWindow.ps1" -Executable "${fixtureStage}/${exe}"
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
