include_guard(GLOBAL)

function(pangu_test_pin_scene_project source)
    execute_process(COMMAND git -C "${engineSource}" rev-parse HEAD
        OUTPUT_FILE "${source}/Engine.commit" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

function(pangu_test_macos_shader_tools output)
    set(available ON)
    foreach(tool IN ITEMS metal metallib)
        execute_process(COMMAND /usr/bin/xcrun --sdk macosx --find "${tool}"
            RESULT_VARIABLE found ERROR_QUIET OUTPUT_QUIET)
        if(NOT found STREQUAL "0")
            set(available OFF)
        endif()
    endforeach()
    set("${output}" "${available}" PARENT_SCOPE)
endfunction()

function(pangu_test_docking_macos_presentation_limit output status diagnostic consoleUser shaderToolsMissing)
    set(reason "")
    if(CMAKE_HOST_APPLE AND status STREQUAL "1")
        if(diagnostic MATCHES "No renderer device available")
            set(reason "Metal device unavailable")
        elseif(consoleUser STREQUAL "root" AND diagnostic MATCHES "domain=70672e6d6163 code=5([^0-9]|$)")
            set(reason "native window unavailable")
        elseif(shaderToolsMissing
            AND diagnostic MATCHES "Project OriginGame: shader unavailable: CompiledShaders/MACOS/[^\r\n]+[.]metal"
            AND diagnostic MATCHES "Game entry failed for project OriginGame,[^\r\n]+domain=70672e72656e64 code=1035([^0-9]|$)")
            # RendererStage::kSubmit 与 RendererError::kShaderUnavailable。
            set(reason "Metal shader compiler unavailable")
        endif()
    endif()
    set("${output}" "${reason}" PARENT_SCOPE)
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
