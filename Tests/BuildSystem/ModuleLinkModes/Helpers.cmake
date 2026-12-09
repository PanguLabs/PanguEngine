if(NOT (CMAKE_HOST_WIN32 OR CMAKE_HOST_LINUX OR CMAKE_HOST_APPLE))
    message(FATAL_ERROR "${unit} requires a Windows, Linux or macOS host")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../Fixtures/StandaloneBuildTest.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Fixtures/CheckProjectConsumerGraph.cmake")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguBuildLauncher.cmake")

function(_pangu_validate_link_mode_producer parameter mode)
    if("${${parameter}}" STREQUAL "")
        message(FATAL_ERROR "${parameter} is required for ${unit}")
    endif()
    _pangu_config_real_path("${${parameter}}" root)
    file(REAL_PATH "${PANGU_TEST_ROOT}" work)
    set(compareRoot "${root}")
    if(CMAKE_HOST_WIN32 OR CMAKE_HOST_APPLE)
        string(TOLOWER "${compareRoot}" compareRoot)
        string(TOLOWER "${work}" work)
    endif()
    cmake_path(
        IS_PREFIX
        work
        "${compareRoot}"
        NORMALIZE
        insideWork
    )
    cmake_path(
        IS_PREFIX
        compareRoot
        "${work}"
        NORMALIZE
        containsWork
    )
    if(insideWork OR containsWork)
        message(FATAL_ERROR "${parameter} overlaps the test work directory: ${root}")
    endif()
    if(NOT EXISTS "${root}/CMakeCache.txt")
        message(FATAL_ERROR "${parameter} is not a configured Engine build root: ${root}")
    endif()
    load_cache(
        "${root}"
        READ_WITH_PREFIX producer_
        CMAKE_HOME_DIRECTORY
        CMAKE_CACHEFILE_DIR
        CMAKE_GENERATOR
        CMAKE_BUILD_TYPE
        CMAKE_CACHE_MAJOR_VERSION
        CMAKE_CACHE_MINOR_VERSION
        CMAKE_CACHE_PATCH_VERSION
        PANGU_ENGINE_PRODUCER
        PANGU_TARGET_KIND
        PANGU_LINK_MODE
    )
    _pangu_config_real_path("${PANGU_ENGINE_SOURCE_DIR}" engineSource)
    if(NOT IS_ABSOLUTE "${producer_CMAKE_HOME_DIRECTORY}")
        message(FATAL_ERROR "${parameter} has no absolute Engine checkout in CMakeCache.txt: ${root}")
    endif()
    _pangu_config_real_path("${producer_CMAKE_HOME_DIRECTORY}" cachedSource)
    if(NOT cachedSource STREQUAL engineSource)
        message(
            FATAL_ERROR
            "${parameter} belongs to a different Engine checkout: ${cachedSource}; expected ${engineSource}"
        )
    endif()
    _pangu_config_real_path("${producer_CMAKE_CACHEFILE_DIR}" cachedRoot)
    if(NOT IS_ABSOLUTE "${producer_CMAKE_CACHEFILE_DIR}" OR NOT cachedRoot STREQUAL root)
        message(FATAL_ERROR "${parameter} is not at its configured build root: ${root}; cache records ${cachedRoot}")
    endif()
    if(
        NOT producer_PANGU_TARGET_KIND
            STREQUAL
            "Game"
        OR NOT producer_CMAKE_BUILD_TYPE
            STREQUAL
            "Release"
        OR NOT producer_PANGU_LINK_MODE
            STREQUAL
            mode
    )
        message(
            FATAL_ERROR
            "${parameter} expected Game/${mode}/Release at ${root}, found "
            "${producer_PANGU_TARGET_KIND}/${producer_PANGU_LINK_MODE}/${producer_CMAKE_BUILD_TYPE}"
        )
    endif()
    if(
        NOT producer_PANGU_ENGINE_PRODUCER
        OR NOT producer_CMAKE_GENERATOR
            STREQUAL
            "Ninja"
        OR NOT EXISTS
            "${root}/.pangu-config-root"
        OR NOT EXISTS
            "${root}/EngineBuildIdentity.cmake"
        OR NOT EXISTS
            "${root}/build.ninja"
        OR NOT EXISTS
            "${root}/compile_commands.json"
        OR NOT EXISTS
            "${root}/.ninja_log"
    )
        message(FATAL_ERROR "${parameter} must reference a prebuilt Engine producer: ${root}")
    endif()
    file(STRINGS "${root}/.pangu-config-root" owner)
    if(CMAKE_HOST_WIN32 AND "${owner}" MATCHES "^PanguConfigRoot 1;Engine;(.+)$")
        set(ownerSource "${CMAKE_MATCH_1}")
        if(IS_ABSOLUTE "${ownerSource}" AND IS_DIRECTORY "${ownerSource}")
            _pangu_config_path_disk_case("${ownerSource}" ownerSource)
            set(owner "PanguConfigRoot 1;Engine;${ownerSource}")
        endif()
    endif()
    if(NOT "${owner}" STREQUAL "PanguConfigRoot 1;Engine;${engineSource}")
        message(FATAL_ERROR "${parameter} has an invalid Engine producer owner: ${root}")
    endif()
    set(cmakeVersion
        "${producer_CMAKE_CACHE_MAJOR_VERSION}.${producer_CMAKE_CACHE_MINOR_VERSION}.${producer_CMAKE_CACHE_PATCH_VERSION}"
    )
    set(systemFile "${root}/CMakeFiles/${cmakeVersion}/CMakeSystem.cmake")
    if(EXISTS "${systemFile}")
        file(STRINGS "${systemFile}" systems REGEX "^set\\(CMAKE_(HOST_)?SYSTEM_NAME ")
    endif()
    if(
        NOT "set(CMAKE_HOST_SYSTEM_NAME \"${CMAKE_HOST_SYSTEM_NAME}\")"
            IN_LIST
            systems
        OR NOT "set(CMAKE_SYSTEM_NAME \"${CMAKE_HOST_SYSTEM_NAME}\")"
            IN_LIST
            systems
    )
        message(FATAL_ERROR "${parameter} is not a native ${CMAKE_HOST_SYSTEM_NAME} Engine producer: ${root}")
    endif()
    _pangu_read_engine_ninja("${root}" nativeNinja)
    set("${parameter}" "${root}" PARENT_SCOPE)
endfunction()

_pangu_validate_link_mode_producer(PANGU_MODULAR_ENGINE_BUILD_ROOT Modular)
_pangu_validate_link_mode_producer(PANGU_MONOLITHIC_ENGINE_BUILD_ROOT Monolithic)
_pangu_begin_test_run("${PANGU_TEST_ROOT}")

function(_pangu_prepare_link_mode_fixture)
    file(COPY "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Fixtures" DESTINATION "${PANGU_TEST_ROOT}")
    set(fixtureProject "${PANGU_TEST_ROOT}/Fixtures")
    file(COPY "${PANGU_SOURCE_ROOT}/Projects/X2Game/Source/X2Game" DESTINATION "${fixtureProject}/Source")
    _pangu_read_fixture_engine_head(engineHead)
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
    string(TOUPPER "${mode}" producerMode)
    set(producer "${PANGU_${producerMode}_ENGINE_BUILD_ROOT}")
    set(binary "${PANGU_TEST_ROOT}/${name}")
    _pangu_run_project_command(
        "${expected}"
        "${diagnostic}"
        "${CMAKE_COMMAND}"
        -S
        "${fixtureProject}"
        -B
        "${binary}"
        -G
        Ninja
        ${projectCompilerArgs}
        -DCMAKE_BUILD_TYPE=Release
        "-DPANGU_SOURCE_ROOT=${PANGU_SOURCE_ROOT}"
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
        "-DPANGU_ENGINE_BUILD_ROOT=${producer}"
        "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
        ${ARGN}
    )
    if(expected STREQUAL "PASS")
        set(graphCheckArgs)
        if(CMAKE_HOST_WIN32 AND mode STREQUAL "Modular" AND "-DFIXTURE_STAGE_RUNTIME=ON" IN_LIST ARGN)
            set(graphCheckArgs
                WIN32_AGILITY_TARGET
                ModeConsumer
            )
        endif()
        _pangu_check_project_consumer_graph("${binary}" "${producer}" ${graphCheckArgs})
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
    _pangu_run_project_command(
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
    _pangu_run_project_command(
        PASS
        "100% tests passed"
        "${CMAKE_CTEST_COMMAND}"
        --test-dir
        "${PANGU_TEST_ROOT}/${name}"
        --output-on-failure
        --no-tests=error
    )
    _pangu_run_project_command(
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
