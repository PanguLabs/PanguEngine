# Ninja 的命令行不会列出编译器默认 SDK 中的头。按目标对象读取实际编译生成的依赖记录。
function(pangu_check_headless_headers graph target)
    execute_process(COMMAND ninja -t inputs -E -- "${target}" WORKING_DIRECTORY "${graph}"
        OUTPUT_VARIABLE inputs OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    string(REPLACE "\n" ";" objects "${inputs}")
    list(FILTER objects INCLUDE REGEX "[.](o|obj)$")
    if(NOT objects)
        message(FATAL_ERROR "No compiled objects in the dependency graph of ${target}")
    endif()

    set(headerPatterns
        "/(source/runtime/(renderer|window|application)|source/thirdparty/(theforge|waylandwindow))/"
        "/(d3d[0-9a-z_]*|dxgi[0-9a-z_]*|dxcore|dxcapi)[.]h"
        "/(directx|vulkan|vk_video|gl|egl|gles[0-9]*|glfw|moltenvk|x11|xcb)/"
        "/wayland-(client|cursor|egl|util|protocol)[a-z0-9_-]*[.]h"
        "/(metal|metalkit|opengl|opengles|quartzcore|appkit|uikit|coregraphics)([.]framework)?/"
    )
    list(JOIN headerPatterns "|" forbidden)
    foreach(object IN LISTS objects)
        execute_process(COMMAND ninja -t deps "${object}" WORKING_DIRECTORY "${graph}"
            OUTPUT_VARIABLE deps COMMAND_ERROR_IS_FATAL ANY)
        if(NOT deps MATCHES ": #deps [1-9][0-9]*,[^\n]*[(]VALID[)]")
            message(FATAL_ERROR "Missing or stale header dependency record for ${target}: ${object}")
        endif()
        string(REPLACE "\\" "/" deps "${deps}")
        string(TOLOWER "${deps}" deps)
        if(deps MATCHES "${forbidden}")
            message(FATAL_ERROR "Unexpected headless header for ${target}: ${object} includes ${CMAKE_MATCH_0}")
        endif()
    endforeach()
endfunction()
