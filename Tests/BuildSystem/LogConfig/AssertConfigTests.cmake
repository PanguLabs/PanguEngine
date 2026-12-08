cmake_minimum_required(VERSION 4.0)
include("${PANGU_SOURCE_ROOT}/cmake/PanguTestBuildJobs.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../CommandTiming.cmake")
include("${PANGU_PARENT_CONFIG}")
# 各子图沿用自己的 Ninja 启动器。
list(FILTER parentArgs EXCLUDE REGEX "^-DCMAKE_MAKE_PROGRAM[:=]")
file(SHA256 "${PANGU_PARENT_CONTEXT}" parentContextBefore)
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
endif()
function(_pangu_run_assert_config_command)
    string(TIMESTAMP commandStarted "%s%f" UTC)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error TIMEOUT 120)
    _pangu_record_test_command_time("${commandStarted}" "${result}" ${ARGN})
    file(APPEND "${PANGU_TEST_ROOT}/commands.log" "${ARGN}\nexit=${result}\n${output}\n${error}\n")
    if(NOT result STREQUAL "0")
        message(FATAL_ERROR "Command failed: ${ARGN}\n${result}\n${output}\n${error}")
    endif()
endfunction()
include("${PANGU_SOURCE_ROOT}/cmake/Testing/TestWorkDirectory.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
file(COPY "${CMAKE_CURRENT_LIST_DIR}/Fixture" DESTINATION "${PANGU_TEST_ROOT}")
set(project "${PANGU_TEST_ROOT}/Fixture")
file(COPY "${PANGU_SOURCE_ROOT}/Projects/X2Game/Source/X2Game" DESTINATION "${project}/Source")
# 将版本锁固定到本次测试的 checkout，Runtime 和工具仍使用同一份源码。
include("${PANGU_SOURCE_ROOT}/Tests/BuildSystem/Fixtures/SharedHostFixture.cmake")
set(engine "${PANGU_TEST_ROOT}/Engine")
set(PANGU_META_HOST_BUILD_ROOT "${PANGU_TEST_ROOT}/Tests")
_pangu_prepare_native_engine_fixture("${PANGU_SOURCE_ROOT}" "${engine}" toolArgs Shaders)
file(MAKE_DIRECTORY "${engine}/Projects")
_pangu_commit_fixture_engine("${engine}" engineHead)
file(WRITE "${project}/Engine.commit" "${engineHead}\n")
foreach(config IN ITEMS Release Debug)
    # 每个配置共用宿主启动器，切换 Assert 时重新配置同一对构建图。
    set(root "${PANGU_TEST_ROOT}/${config}")
    set(producer "${root}/EngineArtifacts")
    foreach(asserts IN ITEMS ON OFF)
        set(work "${PANGU_TEST_ROOT}/${config}-${asserts}")
        if(asserts)
            set(expected 1)
        else()
            set(expected 0)
        endif()
        _pangu_run_assert_config_command(
            "${CMAKE_COMMAND}" -S "${engine}" -B "${producer}" -G Ninja ${parentArgs}
            ${toolArgs}
            "-DCMAKE_BUILD_TYPE=${config}" "-DPANGU_ENABLE_ASSERTS=${asserts}" -DPANGU_LOG_COMPILED_MIN_LEVEL=3
            -DPANGU_ENGINE_PRODUCER=ON -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic -DBUILD_TESTING=OFF)
        _pangu_run_assert_config_command(
            "${CMAKE_COMMAND}"
            -S
            "${project}"
            -B
            "${root}"
            -G
            Ninja
            ${parentArgs}
            "-DPANGU_SOURCE_ROOT=${PANGU_SOURCE_ROOT}"
            "-DPANGU_ENGINE_SOURCE_DIR=${engine}" "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
            -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
            -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic -DBUILD_TESTING=OFF
            ${toolArgs}
            "-DCMAKE_BUILD_TYPE=${config}"
            "-DEXPECT_ASSERTS=${expected}"
        )
        _pangu_run_assert_config_command(
            "${CMAKE_COMMAND}"
            --build
            "${root}"
            --target
            AssertConfigFixtures
            --parallel
            "${PANGU_TEST_BUILD_JOBS}"
        )
        _pangu_run_assert_config_command("${root}/Bin/AssertConfigConsumer${suffix}")
        set(iteratorArgs)
        if(CMAKE_HOST_WIN32)
            if(config STREQUAL "Debug")
                set(iteratorLevel 2)
            else()
                set(iteratorLevel 0)
            endif()
            list(APPEND iteratorArgs "-DEXPECT_ITERATOR_DEBUG_LEVEL=${iteratorLevel}")
        endif()
        _pangu_run_assert_config_command(
            "${CMAKE_COMMAND}"
            "-DFIXTURE=${root}/Bin/PanguLogNoAllocationFixture${suffix}"
            ${iteratorArgs}
            -P
            "${PANGU_SOURCE_ROOT}/Tests/Log/RunNoAllocation.cmake"
        )
        file(READ "${producer}/compile_commands.json" database)
        string(JSON commandCount LENGTH "${database}")
        math(EXPR last "${commandCount} - 1")
        foreach(index RANGE 0 ${last})
            string(
                JSON source
                GET "${database}"
                ${index}
                file
            )
            string(
                JSON command
                GET "${database}"
                ${index}
                command
            )
            if(
                source
                    MATCHES
                    "/Source/ThirdParty/"
                AND command
                    MATCHES
                    "PG_ENABLE_ASSERTS|PG_LOG_COMPILED_MIN_LEVEL|[-/]UNDEBUG"
            )
                message(FATAL_ERROR "Engine configuration leaked to third party: ${source}")
            endif()
        endforeach()
        _pangu_run_assert_config_command(
            "${CMAKE_COMMAND}"
            "-DPANGU_FATAL_FIXTURE=${root}/Bin/PanguFoundationFatalFixture${suffix}"
            "-DPANGU_ASSERTS=${asserts}"
            "-DPANGU_TEST_ROOT=${work}/Work"
            -P
            "${PANGU_SOURCE_ROOT}/Tests/Foundation/FatalTests.cmake"
        )
    endforeach()
endforeach()

foreach(level IN ITEMS -1 5 1.5 invalid)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${engine}" -B "${PANGU_TEST_ROOT}/InvalidLevel" -G Ninja
            ${parentArgs} "-DPANGU_SOURCE_ROOT=${PANGU_SOURCE_ROOT}"
            -DPANGU_ENGINE_PRODUCER=ON -DPANGU_TARGET_KIND=Game -DPANGU_LINK_MODE=Monolithic -DBUILD_TESTING=OFF
            "-DPANGU_LOG_COMPILED_MIN_LEVEL=${level}" -DCMAKE_BUILD_TYPE=Release
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        TIMEOUT 30
    )
    file(APPEND "${PANGU_TEST_ROOT}/commands.log" "Invalid level=${level}: exit=${result}\n${output}\n${error}\n")
    if(result STREQUAL "0" OR NOT error MATCHES "PANGU_LOG_COMPILED_MIN_LEVEL must be an integer from 0 to 4")
        message(FATAL_ERROR "Invalid level '${level}' was not rejected correctly: ${result}: ${error}")
    endif()
endforeach()
file(SHA256 "${PANGU_PARENT_CONTEXT}" parentContextAfter)
if(NOT parentContextBefore STREQUAL parentContextAfter)
    message(FATAL_ERROR "Isolated Assert config matrix modified parent CurrentContext")
endif()
