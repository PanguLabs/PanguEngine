cmake_minimum_required(VERSION 4.0)

# 从独立工作目录运行已构建的项目宿主；每次观察使用独立的控制文件。
function(
    _pangu_observe_project_scene
    host
    project
    target
    scene
    cwd
    color
    home
)
    file(MAKE_DIRECTORY "${cwd}")
    set(projectArgs)
    if(NOT project STREQUAL "")
        if(CMAKE_HOST_WIN32)
            set(projectArgs -Project "${project}/Project.toml")
        else()
            set(projectArgs --project "${project}/Project.toml")
        endif()
    endif()
    if(CMAKE_HOST_WIN32)
        set(observer
            powershell.exe
            -NoLogo
            -NoProfile
            -NonInteractive
            -ExecutionPolicy
            Bypass
            -File
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ObserveWin32.ps1"
            -Executable
            "${host}"
            ${projectArgs}
            -WorkingDirectory
            "${cwd}"
            -LinkMode
            Modular
            -Target
            "${target}"
        )
        set(sceneOption -Scene)
        set(colorOption -ShaderColor)
    elseif(CMAKE_HOST_LINUX)
        set(observer
            python3
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ObserveWayland.py"
            "${host}"
            "${target}"
            ${projectArgs}
        )
        set(sceneOption --scene)
        set(colorOption --shader-color)
    else()
        message(FATAL_ERROR "Scene pixel sampling requires Win32 or Wayland")
    endif()
    if(NOT scene STREQUAL "default")
        list(
            APPEND observer
            "${sceneOption}"
            "${scene}"
        )
    endif()
    if(color)
        list(
            APPEND observer
            "${colorOption}"
            "${color}"
        )
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E env "HOME=${home}" ${observer} WORKING_DIRECTORY "${cwd}" COMMAND_ERROR_IS_FATAL ANY TIMEOUT 90)
endfunction()

if(NOT CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    return()
endif()

include("${CMAKE_CURRENT_LIST_DIR}/BuildProject.cmake")
set(target FirstFrame)
if(DEFINED PANGU_RENDERER_TEST_TARGET)
    set(target "${PANGU_RENDERER_TEST_TARGET}")
endif()
_pangu_build_renderer_project("${target}")
include("${rendererProjectBuild}/${target}Artifacts.cmake")
set(compileDatabase "${rendererProjectBuild}/compile_commands.json")
include("${CMAKE_CURRENT_LIST_DIR}/CheckGraphicsConsumer.cmake")

cmake_path(GET executable PARENT_PATH runtime)
foreach(file IN ITEMS gpu.data gpu.cfg)
    if(NOT EXISTS "${runtime}/${file}")
        message(FATAL_ERROR "Missing graphics resource next to the executable: ${runtime}/${file}")
    endif()
endforeach()
set(deploy "${rendererProjectRunRoot}/Deploy")
file(COPY "${runtime}/" DESTINATION "${deploy}")
cmake_path(GET executable FILENAME executableName)
if(CMAKE_HOST_LINUX)
    find_program(pythonInterpreter python3 NO_CACHE REQUIRED)
    _pangu_run_relocated_unix(
        PanguRenderer
        --unset=DISPLAY
        "${pythonInterpreter}"
        "${CMAKE_CURRENT_LIST_DIR}/ObserveWayland.py"
        "${deploy}/${executableName}"
        "${target}"
    )
    if(NOT exitCode STREQUAL "0")
        message(
            FATAL_ERROR
            "Wayland Vulkan presentation failed (exit=${exitCode}): see ${rendererProjectRunRoot}/deployment.log"
        )
    endif()
    string(STRIP "${output}" summary)
    message(STATUS "${summary}")
elseif(CMAKE_HOST_APPLE)
    include("${CMAKE_CURRENT_LIST_DIR}/CheckMetalResourcePath.cmake")
    _pangu_run_relocated_unix(
        PanguRenderer
        /bin/sh
        "${CMAKE_CURRENT_LIST_DIR}/ObserveMac.sh"
        "${deploy}/${executableName}"
        "${PANGU_MAC_WINDOW_SAMPLER}"
    )
    if(NOT exitCode STREQUAL "0")
        message(FATAL_ERROR "AppKit deployment failed: ${output}\n${errors}")
    endif()
    string(STRIP "${output}" output)
    string(
        REGEX MATCH "[^\n]+$"
        summary
        "${output}"
    )
    message(STATUS "${summary}")
elseif(target STREQUAL "FirstFrame")
    # 正常部署支持当前 GPU，覆盖后的配置使其低于 Forge 可用档位。
    set(office "${rendererProjectRunRoot}/Office")
    file(COPY "${deploy}/" DESTINATION "${office}")
    file(READ "${office}/gpu.cfg" gpuConfig)
    string(
        REPLACE "BEGIN_GPU_SETTINGS;"
        "BEGIN_GPU_SETTINGS;\ngpupresetlevel; GraphicQueueSupported == 1; office;"
        officeConfig
        "${gpuConfig}"
    )
    if(officeConfig STREQUAL gpuConfig)
        message(FATAL_ERROR "The Forge fixture lacks its GPU settings section")
    endif()
    file(WRITE "${office}/gpu.cfg" "${officeConfig}")
    execute_process(
        COMMAND
            "${office}/${executableName}"
        WORKING_DIRECTORY "${office}"
        RESULT_VARIABLE rejected
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        TIMEOUT 15
    )
    if(
        NOT rejected
            STREQUAL
            "1"
        OR NOT error
            MATCHES
            "Pangu Application: error domain=70672e72656e64 code=261"
        OR NOT output
            MATCHES
            "Preset: office"
        OR "${output}${error}"
            MATCHES
            "first-frame |Adding D3D12 swapchain"
    )
        message(FATAL_ERROR "Office preset must fail during Open (exit=${rejected}):\n${output}${error}")
    endif()
    message(STATUS "Office preset rejected during Open")
endif()
if(CMAKE_HOST_WIN32)
    if(NOT target STREQUAL "FirstFrame" AND PANGU_LINK_MODE STREQUAL "Monolithic")
        execute_process(
            COMMAND
                "$ENV{LLVM_ROOT}/bin/llvm-readobj.exe" --coff-imports "${deploy}/${executableName}"
            OUTPUT_VARIABLE imports
            COMMAND_ERROR_IS_FATAL ANY
        )
        string(TOLOWER "${imports}" imports)
        if(imports MATCHES "[ \t]name: [^\r\n]*pangurenderer[.]dll")
            message(FATAL_ERROR "Monolithic ${target} imports the Renderer DLL")
        endif()
        message(STATUS "Monolithic ${target} has no Renderer DLL import")
    endif()
    execute_process(
        COMMAND
            powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File
            "${CMAKE_CURRENT_LIST_DIR}/ObserveWin32.ps1" -Executable "${deploy}/${executableName}" -LinkMode
            "${PANGU_LINK_MODE}" -Target "${target}"
        WORKING_DIRECTORY "${deploy}"
        COMMAND_ERROR_IS_FATAL ANY
    )
endif()
