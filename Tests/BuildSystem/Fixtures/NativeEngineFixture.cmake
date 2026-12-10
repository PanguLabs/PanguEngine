# 复用正式顶层配置与只读源码；独立 Native 图只能发现夹具自己的 Projects。
function(_pangu_prepare_native_engine_fixture engine fixture outToolArgs)
    # 同一宿主缓存始终识别真实工具源码；独立运行时把缓存留在本夹具的测试目录。
    set(hostRoot "${PANGU_META_HOST_BUILD_ROOT}")
    if(NOT hostRoot)
        cmake_path(GET fixture PARENT_PATH workRoot)
        set(hostRoot "${workRoot}/Tests/MetaHost")
    endif()
    set("${outToolArgs}"
        "-DPANGU_META_TOOL_SOURCE_DIR=${engine}/BuildTools/PanguMetaTool"
        "-DPANGU_META_HOST_BUILD_ROOT=${hostRoot}"
        PARENT_SCOPE
    )
    file(MAKE_DIRECTORY "${fixture}")
    file(
        COPY
            "${engine}/CMakeLists.txt"
            "${engine}/CMakePresets.json"
        DESTINATION "${fixture}"
    )
    foreach(directory IN ITEMS cmake Source BuildTools ${ARGN})
        set(link "${fixture}/${directory}")
        set(target "${engine}/${directory}")
        if(EXISTS "${link}")
            file(REAL_PATH "${link}" actual)
            file(REAL_PATH "${target}" expected)
            if(NOT actual STREQUAL expected)
                message(FATAL_ERROR "Unexpected native fixture source: ${link} -> ${actual}, expected ${expected}")
            endif()
        elseif(CMAKE_HOST_WIN32)
            set(ENV{PANGU_FIXTURE_LINK} "${link}")
            set(ENV{PANGU_FIXTURE_TARGET} "${target}")
            execute_process(
                COMMAND
                    powershell.exe -NoProfile -NonInteractive -Command
                    [=[New-Item -ItemType Junction -Path $env:PANGU_FIXTURE_LINK -Target $env:PANGU_FIXTURE_TARGET -ErrorAction Stop | Out-Null]=]
                COMMAND_ERROR_IS_FATAL ANY
            )
        else()
            file(
                CREATE_LINK
                    "${target}"
                    "${link}"
                SYMBOLIC
            )
        endif()
    endforeach()
endfunction()
