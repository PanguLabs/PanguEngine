include_guard(GLOBAL)

function(_pangu_prepare_test_directory out root name)
    string(
        REGEX REPLACE "[^A-Za-z0-9_.-]"
        "_"
        unit
        "${name}"
    )
    # 避免深层嵌套项目的 Windows 对象路径超长，仍使用完整测试名登记所有者。
    if(name STREQUAL "Window.GameAcceptance")
        set(unit WA)
    elseif(name STREQUAL "SceneGraph.InteractiveEditor")
        set(unit IE)
    endif()
    if(NOT unit OR unit MATCHES "^[.]+$" OR unit MATCHES "[.]$")
        message(FATAL_ERROR "Invalid test directory name: ${name}")
    endif()
    set(work "${root}/${unit}")
    if(work STREQUAL CMAKE_BINARY_DIR)
        message(FATAL_ERROR "Test directory would overlap the CMake graph: ${work}")
    endif()
    file(MAKE_DIRECTORY "${root}")
    file(LOCK "${work}.lock" GUARD FUNCTION TIMEOUT 30)
    set(marker "${work}.owner")
    if(EXISTS "${marker}")
        file(READ "${marker}" owner)
        if(NOT owner STREQUAL name)
            message(FATAL_ERROR "Test work directory collision at ${work}: '${owner}' and '${name}'")
        endif()
    else()
        file(WRITE "${marker}" "${name}")
    endif()
    file(MAKE_DIRECTORY "${work}")
    set("${out}" "${work}" PARENT_SCOPE)
endfunction()

function(_pangu_begin_test_run directory)
    if(CMAKE_HOST_WIN32)
        file(TO_CMAKE_PATH "${directory}" directory)
    endif()
    cmake_path(NORMAL_PATH directory OUTPUT_VARIABLE requested)
    if(NOT IS_ABSOLUTE "${requested}" OR NOT requested MATCHES "/Tests/.+")
        message(FATAL_ERROR "Test reset requires an absolute directory below Tests: ${directory}")
    endif()
    file(MAKE_DIRECTORY "${requested}")
    file(REAL_PATH "${requested}" work)
    if(CMAKE_HOST_WIN32)
        string(TOLOWER "${requested}" requested)
        string(TOLOWER "${work}" physical)
    else()
        set(physical "${work}")
    endif()
    if(NOT physical STREQUAL requested)
        message(FATAL_ERROR "Test reset directory resolves elsewhere: ${directory} -> ${work}")
    endif()
    set(ancestor "${work}")
    while(NOT ancestor STREQUAL "")
        cmake_path(GET ancestor FILENAME component)
        cmake_path(GET ancestor PARENT_PATH parent)
        if(component STREQUAL "Tests" AND (EXISTS "${parent}/CMakeLists.txt" OR EXISTS "${parent}/Project.toml"))
            message(FATAL_ERROR "Test reset would enter a source Tests directory: ${work}")
        endif()
        if(parent STREQUAL ancestor)
            break()
        endif()
        set(ancestor "${parent}")
    endwhile()
    file(LOCK "${work}.run.lock" GUARD PROCESS TIMEOUT 900)
    if(EXISTS "${work}/EngineBuildIdentity.cmake" OR EXISTS "${work}/ProjectBuildIdentity.cmake")
        message(FATAL_ERROR "Test reset would enter an existing Pangu build graph: ${work}")
    endif()
    file(GLOB contents LIST_DIRECTORIES TRUE "${work}/*")
    set(marker "${work}/.pangu-test-run")
    set(identity "PanguTestRun 1\n${physical}\n")
    if(IS_SYMLINK "${marker}" OR IS_DIRECTORY "${marker}")
        message(FATAL_ERROR "Invalid test result directory owner at '${work}'")
    endif()
    if(EXISTS "${marker}")
        file(READ "${marker}" owner)
        if(NOT owner STREQUAL identity)
            message(FATAL_ERROR "Test result directory owner mismatch at '${work}'")
        endif()
    elseif(contents)
        message(FATAL_ERROR "Test reset requires an owned or empty result directory: '${work}'")
    else()
        file(WRITE "${marker}" "${identity}")
    endif()
    foreach(entry IN LISTS contents)
        if(entry STREQUAL marker)
            continue()
        endif()
        cmake_path(GET entry FILENAME name)
        string(LENGTH "${name}" length)
        # 保留旧版按轮归档的目录，固定位置只覆盖本轮的生成产物。
        if(
            IS_DIRECTORY
                "${entry}"
            AND (
                name
                    MATCHES
                    "^[0-9]+-[0-9]+-[0-9a-f]+$"
                OR (
                    length
                        EQUAL
                        12
                    AND name
                        MATCHES
                        "^[0-9a-f]+$"
                )
            )
        )
            continue()
        endif()
        file(REMOVE_RECURSE "${entry}")
    endforeach()
endfunction()
