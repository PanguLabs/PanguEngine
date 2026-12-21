cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/TestInfrastructureHelpers.cmake")

# Engine 验证图与 Engine BuildRoot 分别决定用例范围和产物位置。
# 不按已有 owner 标签过滤，否则漏标的 Engine 回归会被静默忽略。
if(NOT DEFINED PANGU_TEST_ENGINE_BINARY_DIR OR NOT IS_DIRECTORY "${PANGU_TEST_ENGINE_BINARY_DIR}")
    message(FATAL_ERROR "Engine classification requires PANGU_TEST_ENGINE_BINARY_DIR")
endif()
if(NOT IS_DIRECTORY "${PANGU_TEST_ENGINE_BUILD_ROOT}")
    message(FATAL_ERROR "Engine classification requires PANGU_TEST_ENGINE_BUILD_ROOT")
endif()
set(graph "${PANGU_TEST_ENGINE_BUILD_ROOT}")
set(testRoot "${graph}/Tests")
if(graph MATCHES "^(.+)/(Editor|Game)/(Modular|Monolithic)/[^/]+$")
    set(testRoot "${CMAKE_MATCH_1}/Tests")
elseif(graph MATCHES "^(.+/Tests)/[^/]+$")
    set(testRoot "${CMAKE_MATCH_1}")
endif()
_pangu_list_fixture_tests(BINARY "${PANGU_TEST_ENGINE_BINARY_DIR}" OUTPUT tests)
string(JSON count LENGTH "${tests}" tests)
if(count EQUAL 0)
    message(FATAL_ERROR "Engine testing graph is empty")
endif()
math(EXPR last "${count} - 1")
set(seen)
set(workDirectories)
foreach(index RANGE 0 ${last})
    string(
        JSON name
        GET "${tests}"
        tests
        ${index}
        name
    )
    if(name MATCHES "^ProjectIntegration[.]")
        message(FATAL_ERROR "Retired ProjectIntegration test registered in Engine Full: ${name}")
    endif()
    string(
        JSON properties
        GET "${tests}"
        tests
        ${index}
        properties
    )
    string(JSON propertyCount LENGTH "${properties}")
    math(EXPR lastProperty "${propertyCount} - 1")
    set(labels)
    set(environment)
    set(work)
    set(processors 1)
    foreach(property RANGE 0 ${lastProperty})
        string(
            JSON key
            GET "${properties}"
            ${property}
            name
        )
        string(
            JSON value
            GET "${properties}"
            ${property}
            value
        )
        if(key STREQUAL "LABELS")
            string(JSON labelCount LENGTH "${value}")
            math(EXPR lastLabel "${labelCount} - 1")
            foreach(label RANGE 0 ${lastLabel})
                string(JSON item GET "${value}" ${label})
                list(APPEND labels "${item}")
            endforeach()
        elseif(key STREQUAL "WORKING_DIRECTORY")
            set(work "${value}")
        elseif(key STREQUAL "PROCESSORS")
            set(processors "${value}")
        elseif(key STREQUAL "ENVIRONMENT")
            string(JSON environmentCount LENGTH "${value}")
            math(EXPR lastEnvironment "${environmentCount} - 1")
            foreach(entry RANGE 0 ${lastEnvironment})
                string(JSON item GET "${value}" ${entry})
                list(APPEND environment "${item}")
            endforeach()
        endif()
    endforeach()
    if(
        NOT "run.full"
            IN_LIST
            labels
        OR NOT "owner.engine"
            IN_LIST
            labels
        OR NOT "${labels}"
            MATCHES
            "boundary[.](unit|integration|system)"
        OR NOT "${labels}"
            MATCHES
            "area[.][a-z0-9-]+"
    )
        message(
            FATAL_ERROR
            "${name}: an existing Engine regression is missing classification/full ownership: ${labels}"
        )
    endif()
    if(
        name
            MATCHES
            "^(BuildEnvironment|ToolchainLibraryLink)$"
        AND (
            NOT "run.precommit"
                IN_LIST
                labels
            OR "run.fast"
                IN_LIST
                labels
        )
    )
        message(FATAL_ERROR "${name} must enter precommit")
    endif()
    if(
        name
            MATCHES
            "^PluginIntegration[.]"
        AND (
            "run.fast"
                IN_LIST
                labels
            OR "run.precommit"
                IN_LIST
                labels
        )
    )
        message(FATAL_ERROR "${name} must remain full")
    endif()
    string(REGEX REPLACE "[^A-Za-z0-9_.-]" "_" unit "${name}")
    # 独立核对两项固定短名，唯一性、所有者及可写目录边界与其他用例相同。
    if(name STREQUAL "Window.GameAcceptance")
        set(unit WA)
    elseif(name STREQUAL "SceneGraph.InteractiveEditor")
        set(unit IE)
    endif()
    if(NOT work STREQUAL "${testRoot}/${unit}" OR work IN_LIST workDirectories OR NOT IS_DIRECTORY "${work}")
        message(FATAL_ERROR "${name}: expected an isolated working directory at ${testRoot}/${unit}, got ${work}")
    endif()
    file(READ "${work}.owner" owner)
    if(NOT owner STREQUAL name)
        message(FATAL_ERROR "${name}: incorrect test directory owner at ${work}")
    endif()
    list(APPEND workDirectories "${work}")
    string(
        JSON command
        GET "${tests}"
        tests
        ${index}
        command
    )
    string(JSON argumentCount LENGTH "${command}")
    math(EXPR lastArgument "${argumentCount} - 1")
    set(arguments)
    foreach(argument RANGE 0 ${lastArgument})
        string(JSON value GET "${command}" ${argument})
        list(APPEND arguments "${value}")
        if(value MATCHES "^-D(PANGU_TEST_ROOT|testRoot)(:[A-Za-z]+)?=(.*)$")
            set(root "${CMAKE_MATCH_3}")
            cmake_path(IS_PREFIX work "${root}" NORMALIZE inWork)
            if(NOT inWork)
                message(FATAL_ERROR "${name}: mutable fixture root must be within ${work}, got ${root}")
            endif()
        elseif(value MATCHES "^--gtest_filter=")
            if(NOT "GTEST_OUTPUT=xml:${work}/result.xml" IN_LIST environment)
                message(FATAL_ERROR "${name}: GoogleTest XML must be written to ${work}/result.xml")
            endif()
        endif()
    endforeach()
    if(name STREQUAL "TestInfrastructure.BenchmarkOutput")
        foreach(label IN ITEMS run.fast run.precommit run.full type.regression requires.subprocess)
            if(NOT label IN_LIST labels)
                message(FATAL_ERROR "${name} is missing ${label}")
            endif()
        endforeach()
        if(NOT processors EQUAL 1 OR "requires.nested-build" IN_LIST labels)
            message(FATAL_ERROR "${name} requires one processor for script subprocesses")
        endif()
    elseif(name MATCHES "^(PluginIntegration|BuildTools|TestInfrastructure)[.]")
        if(NOT processors EQUAL PANGU_TEST_BUILD_JOBS)
            message(FATAL_ERROR "${name} PROCESSORS=${processors} differs from nested-build budget ${PANGU_TEST_BUILD_JOBS}")
        endif()
        if(NOT "CMAKE_BUILD_PARALLEL_LEVEL=${PANGU_TEST_BUILD_JOBS}" IN_LIST arguments)
            message(FATAL_ERROR "${name} does not propagate the nested-build environment budget")
        endif()
    endif()
    if(
        "requires.nested-build"
            IN_LIST
            labels
        AND (
            NOT processors
                EQUAL
                PANGU_TEST_BUILD_JOBS
            OR NOT "PANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
                IN_LIST
                environment
            OR NOT "CMAKE_BUILD_PARALLEL_LEVEL=${PANGU_TEST_BUILD_JOBS}"
                IN_LIST
                environment
        )
    )
        message(FATAL_ERROR "${name} reserved processors and inherited nested-build budget differ")
    endif()
    list(APPEND seen "${name}")
endforeach()
foreach(
    standalone
    IN
    ITEMS
        RuntimeDeployment
        ModuleSharedProject
        ModuleRegression
        ModularGameNativeModuleLibrary
        MonolithicModuleAndEngineHost
        ModuleLinkModeMatrix
        ModuleLinkModeSwitch
)
    if(standalone IN_LIST seen)
        message(FATAL_ERROR "Standalone build test registered in Engine: ${standalone}")
    endif()
endforeach()
set(moduleLifecycleRegression)
if(PANGU_TEST_LINK_MODE STREQUAL "Monolithic")
    set(moduleLifecycleRegression ScopeDestructor)
endif()
foreach(
    required
    IN
    ITEMS
        BuildEnvironment
        ToolchainLibraryLink
        MinimalHostSmoke
        PluginIntegration.BuildToolConfigure
        PluginIntegration.DiscoveryFileLinks
        PluginIntegration.DiscoveryDirectoryLinks
        TestInfrastructure.Registration
        TestInfrastructure.BenchmarkOutput
        TestInfrastructure.DependencyIsolation
        TestInfrastructure.BuildToolsTestIntegration
        TestInfrastructure.BuildToolsFailurePropagation
        TestInfrastructure.TestClassification
        ${moduleLifecycleRegression}
)
    if(NOT required IN_LIST seen)
        message(FATAL_ERROR "Missing original regression or explicit capability scenario: ${required}")
    endif()
endforeach()

# 首轮生成错误输入并失败，同一工作根重跑必须重建输入，不能依赖上次残留。
set(retryRoot "${PANGU_TEST_ROOT}/retry")
set(script "${PANGU_ENGINE_ROOT}/Tests/BuildSystem/PluginIntegration/BuildToolConfigureTests.cmake")
_pangu_run_test_infrastructure_command(
    EXPECT fail
    DIAGNOSTIC "Empty-root configure failed"
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPANGU_ENGINE_SOURCE_DIR=${retryRoot}/missing-engine"
        "-DPANGU_TEST_ROOT=${retryRoot}"
        "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
        -P
        "${script}"
)
_pangu_run_test_infrastructure_command(
    EXPECT pass
    COMMAND
        "${CMAKE_COMMAND}"
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_ROOT}"
        "-DPANGU_TEST_ROOT=${retryRoot}"
        "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
        -P
        "${script}"
)
