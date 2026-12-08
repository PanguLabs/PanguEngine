cmake_minimum_required(VERSION 4.0)
include("${PANGU_SOURCE_ROOT}/cmake/PanguTestBuildJobs.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../CommandTiming.cmake")
include("${PANGU_SOURCE_ROOT}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
if(CMAKE_HOST_WIN32)
    set(compilerArgs
        "-DCMAKE_C_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang.exe"
        "-DCMAKE_CXX_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang++.exe"
    )
elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    set(compilerArgs "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${PANGU_SOURCE_ROOT}/cmake/Platform/Linux/Toolchain.cmake")
else()
    set(compilerArgs "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${PANGU_SOURCE_ROOT}/cmake/Platform/macOS/Toolchain.cmake")
endif()
function(_pangu_run_link_mode_command expected diagnostic)
    string(TIMESTAMP commandStarted "%s%f" UTC)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    _pangu_record_test_command_time("${commandStarted}" "${result}" ${ARGN})
    file(APPEND "${PANGU_TEST_ROOT}/commands.log" "${ARGN}\nexit=${result}\n${output}\n${error}\n")
    if(expected STREQUAL "PASS" AND NOT result EQUAL 0)
        message(FATAL_ERROR "Command failed: ${ARGN}\n${output}\n${error}")
    elseif(expected STREQUAL "FAIL" AND result EQUAL 0)
        message(FATAL_ERROR "Command unexpectedly passed: ${ARGN}")
    endif()
    if(NOT diagnostic STREQUAL "")
        string(
            FIND "${output}\n${error}"
            "${diagnostic}"
            found
        )
        if(found LESS 0)
            message(FATAL_ERROR "Missing '${diagnostic}':\n${output}\n${error}")
        endif()
    endif()
    set(commandOutput "${output}\n${error}" PARENT_SCOPE)
endfunction()
include("${PANGU_SOURCE_ROOT}/Tests/BuildSystem/Fixtures/SharedHostFixture.cmake")

function(_pangu_prepare_link_mode_fixture)
    file(COPY "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Fixtures" DESTINATION "${PANGU_TEST_ROOT}")
    set(fixtureProject "${PANGU_TEST_ROOT}/Fixtures")
    file(COPY "${PANGU_SOURCE_ROOT}/Projects/X2Game/Source/X2Game" DESTINATION "${fixtureProject}/Source")
    # 固定夹具 checkout 保留外部项目版本锁，运行时源码仍指向只读共享源码。
    set(fixtureEngine "${PANGU_TEST_ROOT}/FixtureEngine")
    set(PANGU_META_HOST_BUILD_ROOT "${PANGU_TEST_ROOT}/Tests")
    _pangu_prepare_native_engine_fixture("${PANGU_SOURCE_ROOT}" "${fixtureEngine}" fixtureToolArgs Shaders)
    file(MAKE_DIRECTORY "${fixtureEngine}/Projects")
    _pangu_commit_fixture_engine("${fixtureEngine}" engineHead)
    set(fixtureEngine "${fixtureEngine}" PARENT_SCOPE)
    set(fixtureToolArgs "${fixtureToolArgs}" PARENT_SCOPE)
    file(WRITE "${fixtureProject}/Engine.commit" "${engineHead}\n")
    set(fixtureProject "${fixtureProject}" PARENT_SCOPE)
endfunction()

function(_pangu_configure_link_mode_fixture name expected diagnostic)
    set(mode Modular)
    foreach(option IN LISTS ARGN)
        if(option MATCHES "^-DEXPECT_MODE=(Modular|Monolithic)$")
            set(mode "${CMAKE_MATCH_1}")
        endif()
    endforeach()
    set(producer "${PANGU_TEST_ROOT}/Engine-${mode}")
    _pangu_run_link_mode_command(
        "${expected}"
        "${diagnostic}"
        "${CMAKE_COMMAND}"
        -S
        "${fixtureProject}"
        -B
        "${PANGU_TEST_ROOT}/${name}"
        -G
        Ninja
        ${compilerArgs}
        -DCMAKE_BUILD_TYPE=Release
        "-DPANGU_SOURCE_ROOT=${PANGU_SOURCE_ROOT}"
        ${fixtureToolArgs} "-DPANGU_ENGINE_SOURCE_DIR=${fixtureEngine}" "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
        -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
        ${ARGN}
    )
    if(expected STREQUAL "PASS")
        file(READ "${producer}/compile_commands.json" compilation)
        string(JSON count LENGTH "${compilation}")
        math(EXPR last "${count} - 1")
        foreach(module IN ITEMS PanguFoundation PanguModule PanguEngineHost)
            set(queryCount 0)
            foreach(index RANGE ${last})
                string(JSON source GET "${compilation}" ${index} file)
                string(JSON object GET "${compilation}" ${index} output)
                if(source MATCHES "/ModuleQuery(\\.gen)?\\.cpp$" AND object MATCHES "/${module}[.]dir/")
                    math(EXPR queryCount "${queryCount} + 1")
                endif()
            endforeach()
            if((mode STREQUAL "Modular" AND NOT queryCount EQUAL 1)
                OR (mode STREQUAL "Monolithic" AND NOT queryCount EQUAL 0))
                message(FATAL_ERROR "Unexpected ${module} native Query compilation count: ${queryCount}")
            endif()
        endforeach()
    endif()
endfunction()
function(_pangu_build_and_run_link_mode_fixture name)
    _pangu_run_link_mode_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        --build
        "${PANGU_TEST_ROOT}/${name}"
        --parallel
        "${PANGU_TEST_BUILD_JOBS}"
        --target
        ModeConsumer
    )
    _pangu_run_link_mode_command(
        PASS
        "100% tests passed"
        "${CMAKE_CTEST_COMMAND}"
        --test-dir
        "${PANGU_TEST_ROOT}/${name}"
        --output-on-failure
        --no-tests=error
    )
    _pangu_run_link_mode_command(
        PASS
        "no work to do"
        "${CMAKE_COMMAND}"
        --build
        "${PANGU_TEST_ROOT}/${name}"
        --parallel
        "${PANGU_TEST_BUILD_JOBS}"
        --target
        ModeConsumer
    )
endfunction()
