cmake_minimum_required(VERSION 4.0)

set(sceneShaders
    Graph.frag.metal
    Graph.vert.metal
)
set(overlayShaders
    Overlay.frag.metal
    Overlay.vert.metal
)

function(_pangu_check_shader_deployment manifest graph kind)
    set(expected ${sceneShaders})
    set(expectedRoot "${graph}/CompiledShaders")
    if(kind STREQUAL "Editor")
        list(APPEND expected ${overlayShaders})
        set(expectedRoot CompiledShaders)
    endif()

    file(READ "${manifest}" metadata)
    string(JSON actualKind GET "${metadata}" kind)
    string(JSON shaderRoot GET "${metadata}" shaderRoot)
    if(NOT actualKind STREQUAL kind OR NOT shaderRoot STREQUAL expectedRoot)
        message(FATAL_ERROR "Unexpected ${kind} shader manifest header: ${actualKind}, ${shaderRoot}")
    endif()
    set(expectedMembers ${expected})
    list(TRANSFORM expectedMembers PREPEND "MACOS/")
    string(JSON count LENGTH "${metadata}" shaders)
    set(members)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE ${last})
            string(
                JSON member
                GET "${metadata}"
                shaders
                ${index}
            )
            list(APPEND members "${member}")
        endforeach()
    endif()
    list(SORT members)
    if(NOT members STREQUAL expectedMembers)
        message(FATAL_ERROR "Unexpected ${kind} shader manifest members: ${members}; expected ${expectedMembers}")
    endif()

    set(directory "${graph}/CompiledShaders/MACOS")
    file(GLOB actual RELATIVE "${directory}" "${directory}/*")
    if(NOT actual STREQUAL expected)
        message(FATAL_ERROR "Unexpected ${kind} deployed shaders: ${actual}; expected ${expected}")
    endif()
    foreach(shader IN LISTS expected)
        file(SIZE "${directory}/${shader}" size)
        file(READ "${directory}/${shader}" magic LIMIT 4 HEX)
        # 容器包含 36 字节头和至少一个 24 字节派生表条目。
        if(size LESS_EQUAL 60 OR NOT magic STREQUAL "4046534c")
            message(FATAL_ERROR "Invalid FSL container: ${directory}/${shader}")
        endif()
    endforeach()
endfunction()

function(_pangu_check_shader_rebuild compiled srt)
    file(
        TIMESTAMP "${srt}"
        changed
        "%s.%f"
        UTC
    )
    if(NOT changed)
        message(FATAL_ERROR "Missing SRT input: ${srt}")
    endif()
    foreach(shader IN LISTS overlayShaders)
        file(
            TIMESTAMP "${compiled}/${shader}"
            built
            "%s.%f"
            UTC
        )
        if(NOT built OR built VERSION_LESS changed)
            message(FATAL_ERROR "SRT change did not rebuild ${shader}")
        endif()
    endforeach()
endfunction()

if(DEFINED checkManifest)
    _pangu_check_shader_deployment("${checkManifest}" "${checkGraph}" "${checkKind}")
    if(DEFINED checkSrt)
        _pangu_check_shader_rebuild("${checkGraph}/CompiledShaders/MACOS" "${checkSrt}")
    endif()
    return()
endif()

include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${testRoot}")

foreach(case IN ITEMS MissingStage WrongSuffix GameWithOverlay StaleSrt)
    set(graph "${testRoot}/Negative/${case}")
    set(directory "${graph}/CompiledShaders/MACOS")
    file(MAKE_DIRECTORY "${directory}")
    set(kind Editor)
    set(shaderRoot CompiledShaders)
    set(shaders
        ${sceneShaders}
        ${overlayShaders}
    )
    if(case STREQUAL "MissingStage")
        list(REMOVE_ITEM shaders Overlay.frag.metal)
        set(diagnostic "Unexpected Editor deployed shaders")
    elseif(case STREQUAL "WrongSuffix")
        list(
            TRANSFORM shaders
            REPLACE
                "^Overlay[.]vert[.]metal$"
                "Overlay.vert"
        )
        set(diagnostic "Unexpected Editor deployed shaders")
    elseif(case STREQUAL "GameWithOverlay")
        set(kind Game)
        set(shaderRoot "${graph}/CompiledShaders")
        set(diagnostic "Unexpected Game shader manifest members")
    else()
        set(diagnostic "SRT change did not rebuild")
    endif()

    string(REPEAT "0" 64 payload)
    foreach(shader IN LISTS shaders)
        file(WRITE "${directory}/${shader}" "@FSL${payload}")
    endforeach()
    if(kind STREQUAL "Editor")
        set(shaders
            ${sceneShaders}
            ${overlayShaders}
        )
    endif()
    list(JOIN shaders "\",\"MACOS/" members)
    set(manifest "${graph}/manifest.json")
    file(
        WRITE "${manifest}"
        "{\"kind\":\"${kind}\",\"shaderRoot\":\"${shaderRoot}\",\"shaders\":[\"MACOS/${members}\"]}"
    )
    set(incremental)
    if(case STREQUAL "StaleSrt")
        execute_process(
            COMMAND
                "${CMAKE_COMMAND}" -E sleep 1
            COMMAND_ERROR_IS_FATAL ANY
        )
        set(srt "${graph}/Overlay.srt.h")
        file(WRITE "${srt}" "// 已修改的 SRT\n")
        set(incremental "-DcheckSrt=${srt}")
    endif()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" "-DcheckManifest=${manifest}" "-DcheckGraph=${graph}" "-DcheckKind=${kind}"
            ${incremental} -P "${CMAKE_CURRENT_LIST_FILE}"
        RESULT_VARIABLE result
        ERROR_VARIABLE error
    )
    if(result EQUAL 0 OR NOT error MATCHES "${diagnostic}")
        message(FATAL_ERROR "${case} must be rejected with '${diagnostic}': ${error}")
    endif()
    message(STATUS "Rejected ${case}")
endforeach()

if(checkerOnly)
    return()
endif()

set(projectSource "${testRoot}/Source")
include("${engineSource}/Tests/BuildSystem/Fixtures/IntegrationProjectFixture.cmake")
_pangu_prepare_integration_game_module("${projectSource}" OverlayCheck OverlayGame Overlay 0xa2)
file(COPY "${engineSource}/Templates/PanguProject/CMakeLists.txt" DESTINATION "${projectSource}")
file(WRITE "${projectSource}/Project.toml" "[project]\nname='OverlayCheck'\n[modules]\ngame='OverlayGame'\n")
file(MAKE_DIRECTORY "${projectSource}/Shaders/FSL")
file(COPY "${engineSource}/Shaders/FSL/shaders.list" DESTINATION "${projectSource}/Shaders/FSL")
execute_process(
    COMMAND
        git -C "${engineSource}" rev-parse HEAD
    OUTPUT_FILE "${projectSource}/Engine.commit"
    COMMAND_ERROR_IS_FATAL ANY
)

foreach(kind IN ITEMS Editor Game)
    set(graph "${testRoot}/${kind}")
    set(target "OverlayCheckFor${kind}")
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${projectSource}" -B "${graph}" -G Ninja "-DPANGU_ENGINE_SOURCE_DIR=${engineSource}"
            "-DPANGU_ENGINE_BUILD_ROOT=${testRoot}/Producer/${kind}" "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}"
            "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}" "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}"
            -DCMAKE_BUILD_TYPE=Release "-DPANGU_TARGET_KIND=${kind}" -DPANGU_LINK_MODE=Modular
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    file(GLOB_RECURSE manifests "${graph}/Project.run.inputs.json")
    list(GET manifests 0 manifest)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${graph}" --target "${target}_StageShaders"
        COMMAND_ERROR_IS_FATAL ANY
    )
    _pangu_check_shader_deployment("${manifest}" "${graph}" "${kind}")

    if(kind STREQUAL "Editor")
        set(overlayWork "${graph}/Generated/TriangleShaders/${target}_OverlayShaders/Release")
        set(srt "${overlayWork}/Inputs/Overlay.srt.h")
        if(NOT EXISTS "${srt}")
            message(FATAL_ERROR "Missing SRT input: ${srt}")
        endif()
        execute_process(
            COMMAND
                "${CMAKE_COMMAND}" -E sleep 1
            COMMAND_ERROR_IS_FATAL ANY
        )
        file(APPEND "${srt}" "\n// 验收图只修改其私有 SRT 输入。\n")
        execute_process(
            COMMAND
                "${CMAKE_COMMAND}" --build "${graph}" --target "${target}_StageShaders"
            COMMAND_ERROR_IS_FATAL ANY
        )
        _pangu_check_shader_rebuild("${overlayWork}/CompiledShaders/MACOS" "${srt}")
        _pangu_check_shader_deployment("${manifest}" "${graph}" "${kind}")
    endif()
endforeach()
