include_guard(GLOBAL)

function(pangu_test_pin_scene_project source)
    execute_process(COMMAND git -C "${engineSource}" rev-parse HEAD
        OUTPUT_FILE "${source}/Engine.commit" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

function(pangu_test_configure_scene_project source graph producer kind mode)
    set(platformArgs)
    if(CMAKE_TOOLCHAIN_FILE)
        list(APPEND platformArgs "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${graph}" -G Ninja
        "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}" "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
        "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}"
        -DCMAKE_BUILD_TYPE=Release ${platformArgs} "-DPANGU_TARGET_KIND=${kind}" "-DPANGU_LINK_MODE=${mode}"
        "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()
