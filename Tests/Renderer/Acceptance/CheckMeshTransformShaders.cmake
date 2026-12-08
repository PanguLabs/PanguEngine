cmake_minimum_required(VERSION 4.0)

include("${engineSource}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${testRoot}")

foreach(order IN ITEMS LegacyFirst TransformFirst)
    set(build "${testRoot}/${order}")
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${CMAKE_CURRENT_LIST_DIR}/ShaderDeployment" -B "${build}" -G Ninja
            "-DengineSource=${engineSource}" "-Dorder=${order}" "-DCMAKE_C_COMPILER=${compiler}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${build}"
        COMMAND_ERROR_IS_FATAL ANY
    )
    if(CMAKE_HOST_WIN32)
        set(platform DIRECT3D12)
    else()
        set(platform VULKAN)
    endif()
    foreach(deploy IN ITEMS Legacy MeshTransform Shared)
        set(directory "${build}/${deploy}/${platform}")
        set(expected
            Graph.vert
            Graph.frag
        )
        if(CMAKE_HOST_WIN32)
            list(APPEND expected default.rootsig)
        endif()
        if(NOT deploy STREQUAL "Legacy")
            list(APPEND expected MeshTransform.vert)
        endif()
        file(GLOB actual RELATIVE "${directory}" "${directory}/*")
        list(SORT expected)
        if(NOT actual STREQUAL expected)
            message(FATAL_ERROR "${directory}: expected ${expected}, found ${actual}")
        endif()
        foreach(name IN LISTS expected)
            file(READ "${directory}/${name}" header LIMIT 4 HEX)
            if(NOT header STREQUAL "4046534c")
                message(FATAL_ERROR "Invalid FSL container: ${directory}/${name}")
            endif()
        endforeach()
    endforeach()
endforeach()

# 在空目录里只调用路径校验，不执行 shader 发布或清理。
set(guardRoot "${testRoot}/Ownership")
file(
    MAKE_DIRECTORY
        "${guardRoot}/Project"
        "${guardRoot}/Empty"
)
file(REAL_PATH "${guardRoot}/Project" physicalOwner)
set(guard "${engineSource}/cmake/StageProjectShaders.cmake")
set(check
    "${CMAKE_COMMAND}"
    "-Downer=${guardRoot}/Project"
    "-DphysicalOwner=${physicalOwner}"
)
execute_process(
    COMMAND
        ${check} "-Ddestination=${guardRoot}/Project/CompiledShaders/backend" -P "${guard}"
    COMMAND_ERROR_IS_FATAL ANY
)
if(CMAKE_HOST_WIN32)
    # Junction 不要求启用开发人员模式。路径只通过环境传递。
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E env "PANGU_TEST_LINK=${guardRoot}/Project/CompiledShaders"
            "PANGU_TEST_EMPTY=${guardRoot}/Empty" powershell.exe -NoProfile -NonInteractive -Command
            "New-Item -ErrorAction Stop -ItemType Junction -Path $env:PANGU_TEST_LINK -Target $env:PANGU_TEST_EMPTY | Out-Null"
        COMMAND_ERROR_IS_FATAL ANY
    )
else()
    file(
        CREATE_LINK
            "${guardRoot}/Empty"
            "${guardRoot}/Project/CompiledShaders"
        SYMBOLIC
    )
endif()
execute_process(
    COMMAND
        ${check} "-Ddestination=${guardRoot}/Project/CompiledShaders/backend" -P "${guard}"
    RESULT_VARIABLE rejected
    ERROR_VARIABLE diagnostic
)
if(rejected EQUAL 0 OR NOT diagnostic MATCHES "Shader deployment owner mismatch")
    message(FATAL_ERROR "Expected changed shader directory owner to be rejected: ${diagnostic}")
endif()
