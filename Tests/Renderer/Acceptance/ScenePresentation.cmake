cmake_minimum_required(VERSION 4.0)
include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${testRoot}")
set(source "${testRoot}/Source")
set(origin "${engineSource}/Projects/OriginGame")
file(COPY "${origin}/Project.toml" "${origin}/AssetStage.json" "${origin}/Assets" "${origin}/Shaders" "${origin}/Source"
    DESTINATION "${source}")
file(COPY "${engineSource}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${source}")
execute_process(COMMAND git -C "${engineSource}" rev-parse HEAD OUTPUT_FILE "${source}/Engine.commit" COMMAND_ERROR_IS_FATAL ANY)
set(mode "${PANGU_LINK_MODE}")
if(CMAKE_HOST_LINUX)
    find_program(python NAMES python3 REQUIRED)
    set(platformArgs "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
endif()
set(graph "${testRoot}/${mode}")
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${graph}" -G Ninja
    "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${testRoot}/Producer/${mode}"
    "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON ${platformArgs} "-DPANGU_LINK_MODE=${mode}"
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${graph}" --parallel "${PANGU_TEST_BUILD_JOBS}" --target OriginGameDeployGame
    COMMAND_ERROR_IS_FATAL ANY)
file(READ "${graph}/Generated/AssetStage/Deploy/LatestReceipt.json" receipt)
string(JSON deploymentRoot GET "${receipt}" deploymentRoot)
if(mode STREQUAL Monolithic)
    set(executable OriginGame)
else()
    set(executable PanguGame)
endif()
# 同一个部署包覆盖默认入口、四个旧场景和两个常驻场景创建顺序。
set(cases default clear triangle indexed-mesh mesh-transform forward reverse)
set(targets MeshTransform FirstFrame FirstTriangle IndexedMesh MeshTransform ScenePresentation ScenePresentation)
foreach(case target IN ZIP_LISTS cases targets)
    set(cwd "${graph}/Observe/${case}")
    file(MAKE_DIRECTORY "${cwd}")
    file(WRITE "${cwd}/observe-scenes" "")
    set(scene "${case}")
    if(target STREQUAL "ScenePresentation")
        set(scene retained-scene)
        if(case STREQUAL "reverse")
            file(WRITE "${cwd}/reverse-order" "")
        endif()
    endif()
    if(CMAKE_HOST_WIN32)
        if(target STREQUAL "ScenePresentation")
            # 第二个窗口的停止信号只应作用于该窗口。
            file(MAKE_DIRECTORY "${cwd}/OtherWindow")
            file(WRITE "${cwd}/OtherWindow/stop" "")
        endif()
        set(sceneArgs)
        if(NOT scene STREQUAL "default")
            set(sceneArgs -Scene "${scene}")
        endif()
        execute_process(COMMAND powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_LIST_DIR}/ObserveWin32.ps1" -Executable "${deploymentRoot}/${executable}.exe"
            -WorkingDirectory "${cwd}" -LinkMode "${mode}" -Target "${target}" ${sceneArgs} -VerifyPackage
            COMMAND_ERROR_IS_FATAL ANY)
    else()
        set(sceneArgs)
        if(NOT scene STREQUAL "default")
            set(sceneArgs --scene "${scene}")
        endif()
        execute_process(COMMAND "${python}" "${CMAKE_CURRENT_LIST_DIR}/ObserveWayland.py"
            "${deploymentRoot}/${executable}" "${target}" ${sceneArgs}
            WORKING_DIRECTORY "${cwd}" COMMAND_ERROR_IS_FATAL ANY)
    endif()
endforeach()
