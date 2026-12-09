include_guard(GLOBAL)

function(_pangu_check_project_consumer_graph binary producer)
    cmake_parse_arguments(PARSE_ARGV 2 arg "" "WIN32_AGILITY_TARGET" "")
    load_cache("${binary}" READ_WITH_PREFIX consumer_ PANGU_ENGINE_BUILD_ROOT PANGU_ENGINE_SOURCE_DIR)
    file(REAL_PATH "${producer}" expectedProducer)
    if(NOT consumer_PANGU_ENGINE_BUILD_ROOT STREQUAL expectedProducer)
        message(FATAL_ERROR "Consumer ${binary} uses the wrong Engine producer: ${consumer_PANGU_ENGINE_BUILD_ROOT}")
    endif()
    file(REAL_PATH "${consumer_PANGU_ENGINE_SOURCE_DIR}/Source/Runtime" runtimeRoot)
    file(READ "${binary}/compile_commands.json" commands)
    string(JSON count LENGTH "${commands}")
    if(count EQUAL 0)
        message(FATAL_ERROR "Missing project compile commands in ${binary}")
    endif()
    math(EXPR last "${count} - 1")
    foreach(index RANGE ${last})
        string(JSON source GET "${commands}" ${index} file)
        if(NOT IS_ABSOLUTE "${source}")
            string(JSON directory GET "${commands}" ${index} directory)
            cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${directory}" NORMALIZE)
        endif()
        if(EXISTS "${source}")
            file(REAL_PATH "${source}" source)
        endif()
        # LinkedGame 等生成源码可以位于消费根的 Targets/Source/Runtime 下。
        cmake_path(IS_PREFIX runtimeRoot "${source}" NORMALIZE engineSource)
        if(engineSource)
            # Agility SDK 导出属于宿主 EXE。仅允许指定应用目标编译这一个入口。
            if(
                CMAKE_HOST_WIN32
                AND arg_WIN32_AGILITY_TARGET
                AND source
                    STREQUAL
                    "${runtimeRoot}/Application/Private/Platform/Win32Agility.cpp"
            )
                string(
                    JSON object
                    GET "${commands}"
                    ${index}
                    output
                )
                string(
                    FIND "${object}"
                    "/CMakeFiles/${arg_WIN32_AGILITY_TARGET}.dir/"
                    targetPosition
                )
                if(NOT targetPosition EQUAL -1)
                    continue()
                endif()
            endif()
            message(FATAL_ERROR "Engine Runtime source entered the ${binary} consumer graph: ${source}")
        endif()
    endforeach()
endfunction()
