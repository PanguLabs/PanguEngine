include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/Testing/TestWorkDirectory.cmake")
if(NOT "$ENV{PANGU_AFFECTED_RUN_ID}" STREQUAL "")
    include("${CMAKE_CURRENT_LIST_DIR}/Testing/AffectedGraph.cmake")
endif()

function(_pangu_test_artifact_root output graph)
    if(CMAKE_CROSSCOMPILING)
        set(root "${graph}/Tests")
    elseif(graph MATCHES "^(.*)/(Editor|Game)/(Modular|Monolithic)/[^/]+$")
        set(root "${CMAKE_MATCH_1}/Tests")
    elseif(graph MATCHES "^(.*[/]Tests)/[^/]+$")
        set(root "${CMAKE_MATCH_1}")
    else()
        set(root "${graph}/Tests")
    endif()
    set("${output}" "${root}" PARENT_SCOPE)
endfunction()

function(pangu_test_context)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "OWNER;ENABLED;PLUGIN_ID" "")
    string(TOUPPER "${arg_ENABLED}" enabled)
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT arg_OWNER
            MATCHES
            "^(engine|project)$"
        OR NOT DEFINED
            arg_ENABLED
        OR NOT enabled
            MATCHES
            "^(ON|OFF|TRUE|FALSE|YES|NO|Y|N|1|0)$"
    )
        message(FATAL_ERROR "pangu_test_context requires OWNER engine|project and ENABLED <bool>")
    endif()
    if(DEFINED arg_PLUGIN_ID AND NOT arg_PLUGIN_ID MATCHES "^[a-z0-9][a-z0-9_.-]*$")
        message(FATAL_ERROR "Invalid PLUGIN_ID: ${arg_PLUGIN_ID}")
    endif()
    if(enabled)
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PanguTestBuildJobs.cmake")
    endif()
    set(testGraph "${CMAKE_BINARY_DIR}")
    if(arg_OWNER STREQUAL "engine" AND PANGU_ENGINE_BUILD_ROOT)
        set(testGraph "${PANGU_ENGINE_BUILD_ROOT}")
    elseif(arg_OWNER STREQUAL "project" AND PANGU_PROJECT_OWNER_BUILD)
        set(testGraph "${PANGU_PROJECT_OWNER_BUILD}")
    endif()
    _pangu_test_artifact_root(testRoot "${testGraph}")
    set(PANGU_TEST_ARTIFACT_ROOT "${testRoot}" PARENT_SCOPE)
    set(PANGU_TEST_OWNER "${arg_OWNER}" PARENT_SCOPE)
    set(PANGU_TEST_ENABLED "${enabled}" PARENT_SCOPE)
    set(PANGU_TEST_PLUGIN_ID "${arg_PLUGIN_ID}" PARENT_SCOPE)
endfunction()

function(pangu_tests_enabled output)
    if(NOT ARGC EQUAL 1 OR output STREQUAL "")
        message(FATAL_ERROR "pangu_tests_enabled requires one output variable")
    endif()
    if(BUILD_TESTING AND PANGU_TEST_ENABLED AND NOT CMAKE_CROSSCOMPILING)
        set(${output} ON PARENT_SCOPE)
    else()
        set(${output} OFF PARENT_SCOPE)
    endif()
endfunction()

function(_pangu_test_metadata prefix)
    if(NOT PANGU_TEST_OWNER MATCHES "^(engine|project)$")
        message(FATAL_ERROR "Test OWNER context missing or invalid; call pangu_test_context first")
    endif()
    pangu_tests_enabled(enabled)
    if(NOT enabled)
        message(FATAL_ERROR "Test registration requires an enabled native testing context")
    endif()
    if(NOT ${prefix}_BOUNDARY MATCHES "^(unit|integration|system)$")
        message(FATAL_ERROR "Test BOUNDARY must be unit|integration|system")
    endif()
    if(NOT ${prefix}_AREA MATCHES "^[a-z0-9][a-z0-9-]*$")
        message(FATAL_ERROR "Test AREA must be a lowercase slug")
    endif()
    if(NOT ${prefix}_TIER MATCHES "^(fast|precommit|full)$")
        message(FATAL_ERROR "Test TIER must be fast|precommit|full")
    endif()
    set(labels
        "boundary.${${prefix}_BOUNDARY}"
        "area.${${prefix}_AREA}"
        "owner.${PANGU_TEST_OWNER}"
    )
    set(tiers
        fast
        precommit
        full
    )
    list(FIND tiers "${${prefix}_TIER}" start)
    list(SUBLIST tiers ${start} -1 tiers)
    foreach(tier IN LISTS tiers)
        list(APPEND labels "run.${tier}")
    endforeach()
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        set(platform macos)
    else()
        string(TOLOWER "${CMAKE_SYSTEM_NAME}" platform)
    endif()
    list(APPEND labels "platform.${platform}")
    foreach(type IN LISTS ${prefix}_TYPES)
        if(NOT type MATCHES "^(contract|regression)$")
            message(FATAL_ERROR "Invalid test TYPES: ${type}")
        endif()
        list(APPEND labels "type.${type}")
    endforeach()
    foreach(requirement IN LISTS ${prefix}_REQUIRES)
        if(NOT requirement MATCHES "^(threads|subprocess|nested-build|gpu|window)$")
            message(FATAL_ERROR "Invalid test REQUIRES: ${requirement}")
        endif()
        list(APPEND labels "requires.${requirement}")
    endforeach()
    if(PANGU_TEST_PLUGIN_ID)
        if(NOT PANGU_TEST_PLUGIN_ID MATCHES "^[a-z0-9][a-z0-9_.-]*$")
            message(FATAL_ERROR "Invalid test PLUGIN_ID context")
        endif()
        list(APPEND labels "plugin.${PANGU_TEST_PLUGIN_ID}")
    endif()
    list(REMOVE_DUPLICATES labels)
    if(DEFINED ${prefix}_TIMEOUT)
        set(timeout "${${prefix}_TIMEOUT}")
        if(NOT timeout MATCHES "^[0-9]+([.][0-9]+)?$" OR NOT timeout GREATER 0)
            message(FATAL_ERROR "Test TIMEOUT must be positive seconds")
        endif()
    elseif(${prefix}_BOUNDARY STREQUAL "unit")
        set(timeout 30)
    elseif(${prefix}_BOUNDARY STREQUAL "integration")
        set(timeout 60)
    else()
        set(timeout 300)
    endif()
    set(testLabels "${labels}" PARENT_SCOPE)
    set(testTimeout "${timeout}" PARENT_SCOPE)
endfunction()

function(pangu_test_build_dependencies)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TIER;AREA" "TARGETS")
    if(
        arg_UNPARSED_ARGUMENTS
        OR arg_KEYWORDS_MISSING_VALUES
        OR NOT arg_TIER
            MATCHES
            "^(fast|precommit|full)$"
        OR NOT arg_TARGETS
    )
        message(FATAL_ERROR "pangu_test_build_dependencies requires TIER fast|precommit|full and TARGETS")
    endif()
    _pangu_test_targets("${arg_TIER}" "${arg_AREA}" FALSE ${arg_TARGETS})
    if(COMMAND _pangu_affected_add_row)
        _pangu_affected_target_array(buildTargets arg_TARGETS)
        _pangu_affected_add_row(PANGU_AFFECTED_BUILD_DEPENDENCIES
            "{\"area\":\"${arg_AREA}\",\"tier\":\"${arg_TIER}\",\"buildTargets\":${buildTargets}}")
    endif()
endfunction()

function(_pangu_write_test_areas)
    get_property(entries GLOBAL PROPERTY PANGU_TEST_AREA_ENTRIES)
    list(REMOVE_DUPLICATES entries)
    list(SORT entries)
    list(JOIN entries "\n" content)
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/PanguTestAreas.txt" CONTENT "@content@\n" @ONLY)
    if(COMMAND _pangu_write_affected_registrations)
        _pangu_write_affected_registrations()
    endif()
endfunction()

function(_pangu_test_target_suffix slug output)
    string(REPLACE "-" ";" words "${slug}")
    set(suffix "")
    foreach(word IN LISTS words)
        if(NOT word STREQUAL "")
            string(SUBSTRING "${word}" 0 1 first)
            string(TOUPPER "${first}" first)
            string(SUBSTRING "${word}" 1 -1 rest)
            string(APPEND suffix "${first}${rest}")
        endif()
    endforeach()
    set("${output}" "${suffix}" PARENT_SCOPE)
endfunction()

# 仅真实注册的测试进入清单。单独声明的工具和观察器只补充构建依赖。
function(_pangu_test_targets minimum area registered)
    foreach(dependency IN LISTS ARGN)
        if(NOT TARGET "${dependency}")
            message(FATAL_ERROR "Test build dependency target missing: ${dependency}")
        endif()
    endforeach()
    if(NOT "${area}" STREQUAL "" AND NOT area MATCHES "^[a-z0-9][a-z0-9-]*$")
        message(FATAL_ERROR "Test AREA must be a lowercase slug")
    endif()
    _pangu_test_target_suffix("${area}" areaSuffix)
    set(tiers fast precommit full)
    list(FIND tiers "${minimum}" start)
    list(SUBLIST tiers ${start} -1 tiers)
    foreach(tier IN LISTS tiers)
        _pangu_test_target_suffix("${tier}" tierSuffix)
        set(target "PanguTests${tierSuffix}")
        if(NOT TARGET "${target}")
            add_custom_target("${target}")
        endif()
        if(NOT "${area}" STREQUAL "")
            set(areaTarget "${target}Area${areaSuffix}")
            if(NOT TARGET "${areaTarget}")
                add_custom_target("${areaTarget}")
                set_property(TARGET "${areaTarget}" PROPERTY PANGU_TEST_AREA "${area}")
                add_dependencies("${target}" "${areaTarget}")
                if(tier STREQUAL "full" AND TARGET PanguValidateEngineFullTesting)
                    add_dependencies("${areaTarget}" PanguValidateEngineFullTesting)
                endif()
            endif()
            get_target_property(owner "${areaTarget}" PANGU_TEST_AREA)
            if(NOT owner STREQUAL area)
                message(FATAL_ERROR "Conflicting test areas: ${owner}, ${area}")
            endif()
            if(registered)
                get_property(started GLOBAL PROPERTY PANGU_TEST_AREA_ENTRIES SET)
                if(NOT started)
                    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _pangu_write_test_areas)
                    set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY TEST_INCLUDE_FILES
                        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Testing/TestSelection.cmake")
                endif()
                set_property(GLOBAL APPEND PROPERTY PANGU_TEST_AREA_ENTRIES "${area} ${tier} ${areaTarget}")
            endif()
            set(target "${areaTarget}")
        endif()
        if(ARGC GREATER 3)
            add_dependencies("${target}" ${ARGN})
        endif()
    endforeach()
endfunction()

function(_pangu_claim_test kind name)
    string(SHA256 key "${kind}:${name}")
    string(TOUPPER "${key}" key)
    get_property(registered GLOBAL PROPERTY "PANGU_TEST_REGISTERED_${key}")
    if(registered)
        message(FATAL_ERROR "Test ${kind} '${name}' already registered")
    endif()
    set_property(
        GLOBAL
        PROPERTY
            "PANGU_TEST_REGISTERED_${key}"
                ON
    )
endfunction()

function(pangu_register_gtest)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "TARGET;BOUNDARY;AREA;TIER;TIMEOUT;DISCOVERY_TIMEOUT" "TYPES;REQUIRES")
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES OR NOT arg_TARGET OR NOT TARGET "${arg_TARGET}")
        message(FATAL_ERROR "pangu_register_gtest requires an existing TARGET and valid arguments")
    endif()
    get_target_property(kind "${arg_TARGET}" TYPE)
    if(NOT kind STREQUAL "EXECUTABLE")
        message(FATAL_ERROR "GoogleTest TARGET must be an executable")
    endif()
    _pangu_test_metadata(arg)
    _pangu_claim_test(target "${arg_TARGET}")
    _pangu_test_targets("${arg_TIER}" "${arg_AREA}" TRUE "${arg_TARGET}")
    if(COMMAND _pangu_record_affected_test)
        _pangu_record_affected_test(target "${arg_TARGET}")
    endif()
    if(NOT TARGET PanguTestDiscovery)
        add_custom_target(PanguTestDiscovery)
    endif()
    add_dependencies(PanguTestDiscovery "${arg_TARGET}")
    include(GoogleTest)
    string(SHA256 key "${arg_TARGET}")
    set(testList "panguDiscovered${key}")
    set(testRoot "${PANGU_TEST_ARTIFACT_ROOT}")
    set(testTarget "${arg_TARGET}")
    set(discoveryArgs)
    if(DEFINED arg_DISCOVERY_TIMEOUT)
        list(
            APPEND discoveryArgs
            DISCOVERY_TIMEOUT
            "${arg_DISCOVERY_TIMEOUT}"
        )
    endif()
    gtest_discover_tests(
        "${arg_TARGET}"
        TEST_PREFIX "${arg_TARGET}."
        NO_PRETTY_TYPES
        NO_PRETTY_VALUES
        DISCOVERY_MODE PRE_TEST
        ${discoveryArgs}
        TEST_LIST "${testList}"
        PROPERTIES
            LABELS
                "${testLabels}"
            TIMEOUT
                "${testTimeout}"
    )
    # PRE_TEST 在 CTest 筛选前运行。把本次追加的发现脚本移到领域判断之后。
    get_property(includes DIRECTORY PROPERTY TEST_INCLUDE_FILES)
    list(POP_BACK includes discoveryScript)
    set_property(DIRECTORY PROPERTY TEST_INCLUDE_FILES "${includes}")
    set(configured "${CMAKE_CURRENT_BINARY_DIR}/${testTarget}_work.cmake")
    configure_file("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Testing/ConfigureDiscoveredTests.cmake.in" "${configured}" @ONLY)
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            TEST_INCLUDE_FILES
                "${configured}"
    )
endfunction()

function(pangu_register_test)
    # 非空 INPUTS 配合 INPUTS_COMPLETE 声明 COMMAND 中无法静态还原的输入已全部列出。
    cmake_parse_arguments(
        PARSE_ARGV 0
        arg
        "INPUTS_COMPLETE"
        "NAME;BOUNDARY;AREA;TIER;PROCESSORS;TIMEOUT"
        "COMMAND;BUILD_TARGETS;INPUTS;TYPES;REQUIRES"
    )
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES OR NOT arg_NAME OR NOT arg_COMMAND)
        message(FATAL_ERROR "pangu_register_test requires NAME, COMMAND and valid arguments")
    endif()
    if(DEFINED arg_PROCESSORS AND (NOT arg_PROCESSORS MATCHES "^[1-9][0-9]*$"))
        message(FATAL_ERROR "Test PROCESSORS must be a positive integer")
    endif()
    _pangu_test_metadata(arg)
    _pangu_claim_test(name "${arg_NAME}")
    _pangu_test_targets("${arg_TIER}" "${arg_AREA}" TRUE ${arg_BUILD_TARGETS})
    if(COMMAND _pangu_record_affected_test)
        _pangu_record_affected_test(name "${arg_NAME}")
    endif()
    _pangu_prepare_test_directory(work "${PANGU_TEST_ARTIFACT_ROOT}" "${arg_NAME}")
    add_test(NAME "${arg_NAME}" COMMAND ${arg_COMMAND})
    set_tests_properties(
        "${arg_NAME}"
        PROPERTIES
            LABELS
                "${testLabels}"
            TIMEOUT
                "${testTimeout}"
            WORKING_DIRECTORY
                "${work}"
    )
    if(DEFINED arg_PROCESSORS)
        set_tests_properties(
            "${arg_NAME}"
            PROPERTIES
                PROCESSORS
                    "${arg_PROCESSORS}"
        )
    endif()
    if("nested-build" IN_LIST arg_REQUIRES)
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PanguTestBuildJobs.cmake")
        set_property(
            TEST
                "${arg_NAME}"
            APPEND
            PROPERTY
                ENVIRONMENT
                    "PANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
                    "CMAKE_BUILD_PARALLEL_LEVEL=${PANGU_TEST_BUILD_JOBS}"
        )
    endif()
endfunction()

function(pangu_require_full_testing)
    cmake_parse_arguments(PARSE_ARGV 0 arg "" "OWNER" "")
    if(arg_UNPARSED_ARGUMENTS OR arg_KEYWORDS_MISSING_VALUES OR NOT arg_OWNER MATCHES "^(engine|project)$")
        message(FATAL_ERROR "pangu_require_full_testing requires OWNER engine|project")
    endif()
    if(arg_OWNER STREQUAL "project")
        return()
    endif()
    if(NOT TARGET PanguTestsFull)
        add_custom_target(PanguTestsFull)
    endif()
    if(NOT TARGET PanguValidateEngineFullTesting)
        set(parameters "${CMAKE_CURRENT_BINARY_DIR}/PanguFullTestingParameters.cmake")
        file(
            WRITE "${parameters}"
            "set(BUILD_TESTING [==[${BUILD_TESTING}]==])\nset(PANGU_BUILD_ENGINE_TESTS [==[${PANGU_BUILD_ENGINE_TESTS}]==])\n"
        )
        add_custom_target(
            PanguValidateEngineFullTesting
            COMMAND
                "${CMAKE_COMMAND}" "-DPANGU_FULL_PARAMETERS=${parameters}" -P
                "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Testing/ValidateFullTesting.cmake"
            VERBATIM
        )
    endif()
    add_dependencies(PanguTestsFull PanguValidateEngineFullTesting)
endfunction()
