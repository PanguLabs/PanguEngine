cmake_minimum_required(VERSION 4.0)
execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_LIST_DIR}/ObserveWindow.ps1" -Controls COMMAND_ERROR_IS_FATAL ANY)
include("${engineSource}/cmake/PanguTestBuildJobs.cmake")
include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
include("${engineSource}/Tests/SceneGraph/SceneProjectFixture.cmake")
_pangu_begin_test_run("${testRoot}")
set(source "${testRoot}/P")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/Fixtures/WindowProject/" DESTINATION "${source}")
file(WRITE "${source}/Assets/Scenes/window.scene.json" [=[
{"version":1,"kind":"scene","asset":"00000000000000000000000000000100","nodes":[{"id":"00000000000000000000000000000101","name":"Root","parent":null,"components":[]}],"placements":[],"overrides":[]}
]=])
file(COPY_FILE "${source}/Assets/Input/Gameplay.input.json" "${source}/Assets/Input/Inactive.input.json")
file(READ "${source}/Project.toml" manifest)
pangu_test_pin_scene_project("${source}")
foreach(mode IN ITEMS Modular Monolithic)
    set(graph "${testRoot}/${mode}")
    file(WRITE "${source}/Project.toml" "${manifest}")
    pangu_test_configure_scene_project("${source}" "${graph}" "${testRoot}/Engine${mode}" Game "${mode}")
    if(mode STREQUAL Modular)
        set(exe PanguGame.exe)
    else()
        set(exe WindowProject.exe)
    endif()
    foreach(phase IN ITEMS Default Configured)
        if(phase STREQUAL Configured)
            file(APPEND "${source}/Project.toml" "\n[window]\ntitle='Window Fixture'\nwidth=960\nheight=540\nresizable=true\n")
        endif()
        execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}"
            --target WindowProjectDeployGame COMMAND_ERROR_IS_FATAL ANY
            OUTPUT_FILE "${testRoot}/${mode}-${phase}.log" ERROR_FILE "${testRoot}/${mode}-${phase}.log")
        execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_LIST_DIR}/ObserveWindow.ps1" -Executable "${graph}/Deploy/${exe}"
            -Evidence "${testRoot}/Observe/${mode}/${phase}" -LinkMode "${mode}" -Phase "${phase}"
            COMMAND_ERROR_IS_FATAL ANY)
    endforeach()
endforeach()
