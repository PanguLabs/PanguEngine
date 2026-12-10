cmake_minimum_required(VERSION 4.0)
include("${CMAKE_CURRENT_LIST_DIR}/TestInfrastructureHelpers.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../NativeEngineFixture.cmake")
set(engineFixture "${PANGU_TEST_ROOT}/Engine")
_pangu_prepare_native_engine_fixture(
    "${PANGU_ENGINE_ROOT}"
    "${engineFixture}"
    nativeToolArgs
    Tests
    Benchmarks
    Shaders
    Templates
)
function(_pangu_check_benchmark_targets binary general meta)
    _pangu_run_test_infrastructure_command(EXPECT pass COMMAND "${CMAKE_COMMAND}" --build "${binary}" --target help)
    load_cache("${binary}" READ_WITH_PREFIX fixture_ PANGU_LINK_MODE CMAKE_BUILD_TYPE)
    set(expected)
    if(general OR meta)
        list(APPEND expected PanguBenchmarks)
    endif()
    if(general)
        list(APPEND expected PanguModuleBenchmarks PanguLogBenchmarks)
        if(fixture_PANGU_LINK_MODE STREQUAL "Monolithic" AND fixture_CMAKE_BUILD_TYPE STREQUAL "Release")
            list(APPEND expected PanguFlecsAssertBenchOn PanguFlecsAssertBenchOff)
        endif()
    endif()
    if(meta)
        list(APPEND expected PanguMetaAccessBenchmarks)
    endif()
    foreach(target IN ITEMS PanguBenchmarks PanguModuleBenchmarks PanguLogBenchmarks PanguMetaAccessBenchmarks
            PanguFlecsAssertBenchOn PanguFlecsAssertBenchOff)
        if((target IN_LIST expected AND NOT testingOutput MATCHES "${target}") OR
           (NOT target IN_LIST expected AND testingOutput MATCHES "${target}"))
            message(FATAL_ERROR "${binary}: unexpected target selection for ${target}, expected [${expected}]")
        endif()
    endforeach()
    set(testingOutput "${testingOutput}" PARENT_SCOPE)
endfunction()
_pangu_configure_test_infrastructure_fixture(
    NAME meta-only SOURCE "${engineFixture}" EXPECT pass
    ARGS ${nativeToolArgs} -DBUILD_TESTING=OFF -DPANGU_BUILD_ENGINE_TESTS=OFF -DPANGU_BUILD_META_BENCHMARKS=ON
)
_pangu_check_benchmark_targets("${testingBinary}" OFF ON)
if(NOT testingOutput MATCHES "PanguMetaAccessBenchmarks" OR testingOutput MATCHES "Pangu(Module|Log)Benchmarks|PanguManualMetaFixture|(^|[/ ])g(test|mock)([_ :/]|$)")
    message(FATAL_ERROR "Incorrect meta-only target selection")
endif()
_pangu_list_fixture_tests(BINARY "${testingBinary}" OUTPUT metaTests)
string(JSON metaCount LENGTH "${metaTests}" tests)
if(NOT metaCount EQUAL 0)
    message(FATAL_ERROR "Meta-only graph registered correctness tests")
endif()
_pangu_configure_test_infrastructure_fixture(
    NAME benchmark-graph
    SOURCE "${engineFixture}"
    EXPECT pass
    ARGS
        ${nativeToolArgs}
        -DBUILD_TESTING=OFF
        -DPANGU_BUILD_ENGINE_TESTS=OFF
        -DPANGU_BUILD_BENCHMARKS=ON
)
set(binary "${testingBinary}")
_pangu_check_benchmark_targets("${binary}" ON OFF)
if(
    NOT testingOutput
        MATCHES
        "PanguModuleBenchmarks"
    OR testingOutput
        MATCHES
        "(^|[/ ])g(test|mock)([_ :/]|$)"
    OR testingOutput
        MATCHES
        "PanguMinimal(Host|Services)"
)
    message(FATAL_ERROR "benchmark-only must provide benchmarks without GoogleTest/GoogleMock")
endif()
_pangu_list_fixture_tests(BINARY "${binary}" OUTPUT tests)
string(JSON count LENGTH "${tests}" tests)
if(NOT count EQUAL 0)
    message(FATAL_ERROR "benchmark-only has ${count} correctness tests")
endif()
_pangu_run_test_infrastructure_command(
    EXPECT pass
    COMMAND
        "${CMAKE_COMMAND}"
        --build
        "${binary}"
        --target
        PanguModuleBenchmarks
        --parallel
        "${PANGU_TEST_BUILD_JOBS}"
)
if(CMAKE_HOST_WIN32)
    set(exeSuffix .exe)
endif()
_pangu_run_test_infrastructure_command(
    EXPECT pass
    COMMAND
        "${binary}/Bin/PanguModuleBenchmarks${exeSuffix}"
        --benchmark_dry_run
        "--benchmark_out=${PANGU_TEST_ROOT}/benchmarks.json"
        --benchmark_out_format=json
)
file(READ "${PANGU_TEST_ROOT}/benchmarks.json" json)
foreach(
    name
    IN
    ITEMS
        ModuleIdentityParse
        ModuleIdentityFormat
        ScopeAccessBorrowRelease
        CatalogCreate/1
        CatalogCreate/8
        CatalogCreate/32
)
    if(NOT json MATCHES "\"name\": \"${name}\"")
        message(FATAL_ERROR "Missing benchmark ${name}")
    endif()
endforeach()
if(
    json
        MATCHES
        "\"error_occurred\": true"
    OR NOT json
        MATCHES
        "\"iterations\""
    OR NOT json
        MATCHES
        "\"time_unit\""
    OR NOT json
        MATCHES
        "\"context\""
)
    message(FATAL_ERROR "Invalid benchmark output")
endif()
_pangu_configure_test_infrastructure_fixture(
    NAME benchmark-graph
    SOURCE "${engineFixture}"
    EXPECT pass
    ARGS
        ${nativeToolArgs}
        -DBUILD_TESTING=ON
        -DPANGU_BUILD_ENGINE_TESTS=ON
        -DPANGU_BUILD_BENCHMARKS=OFF
)
_pangu_list_fixture_tests(BINARY "${testingBinary}" OUTPUT correctnessTests)
string(JSON correctnessCount LENGTH "${correctnessTests}" tests)
_pangu_run_test_infrastructure_command(
    EXPECT pass
    COMMAND
        "${CMAKE_COMMAND}"
        --build
        "${testingBinary}"
        --target
        help
)
if(testingOutput MATCHES "PanguModuleBenchmarks")
    message(FATAL_ERROR "Correctness-only must not create benchmark target")
endif()
if(
    NOT testingOutput
        MATCHES
        "PanguMinimalHost"
    OR NOT testingOutput
        MATCHES
        "PanguMinimalServices"
    OR NOT correctnessTests
        MATCHES
        "MinimalHostSmoke"
)
    message(FATAL_ERROR "Engine tests must include MinimalHost targets and smoke without a separate sample option")
endif()
_pangu_configure_test_infrastructure_fixture(
    NAME benchmark-graph
    SOURCE "${engineFixture}"
    EXPECT pass
    ARGS
        ${nativeToolArgs}
        -DBUILD_TESTING=ON
        -DPANGU_BUILD_ENGINE_TESTS=ON
        -DPANGU_BUILD_BENCHMARKS=ON
        -DPANGU_BUILD_META_BENCHMARKS=ON
)
_pangu_check_benchmark_targets("${testingBinary}" ON ON)
_pangu_list_fixture_tests(BINARY "${testingBinary}" OUTPUT combinedTests)
function(_pangu_fixture_test_names json output)
    string(JSON count LENGTH "${json}" tests)
    set(names)
    foreach(index RANGE 1 ${count})
        math(EXPR offset "${index} - 1")
        string(JSON name GET "${json}" tests ${offset} name)
        list(APPEND names "${name}")
    endforeach()
    list(SORT names)
    set(${output} "${names}" PARENT_SCOPE)
endfunction()
_pangu_fixture_test_names("${combinedTests}" combinedNames)
_pangu_fixture_test_names("${correctnessTests}" correctnessNames)
if(NOT combinedNames STREQUAL correctnessNames)
    message(FATAL_ERROR "Enabling benchmarks changed correctness registrations")
endif()
_pangu_configure_test_infrastructure_fixture(
    NAME benchmark-graph
    SOURCE "${engineFixture}"
    EXPECT pass
    ARGS
        ${nativeToolArgs}
        -DBUILD_TESTING=OFF
        -DPANGU_BUILD_ENGINE_TESTS=OFF
        -DPANGU_BUILD_META_BENCHMARKS=OFF
        -DPANGU_BUILD_BENCHMARKS=ON
)
_pangu_run_test_infrastructure_command(
    EXPECT pass
    COMMAND
        "${CMAKE_COMMAND}"
        --build
        "${testingBinary}"
        --target
        help
)
if(
    NOT testingOutput
        MATCHES
        "PanguModuleBenchmarks"
    OR testingOutput
        MATCHES
        "(^|[/ ])g(test|mock)([_ :/]|$)"
    OR testingOutput
        MATCHES
        "PanguMinimal(Host|Services)"
)
    message(FATAL_ERROR "Switching to benchmark-only retained correctness targets")
endif()
_pangu_list_fixture_tests(BINARY "${testingBinary}" OUTPUT disabledTests)
string(JSON disabledCount LENGTH "${disabledTests}" tests)
if(NOT disabledCount EQUAL 0)
    message(FATAL_ERROR "Switching to benchmark-only retained ${disabledCount} tests")
endif()
_pangu_configure_test_infrastructure_fixture(
    NAME benchmark-graph
    SOURCE "${engineFixture}"
    EXPECT pass
    ARGS
        ${nativeToolArgs}
        -DBUILD_TESTING=ON
        -DPANGU_BUILD_ENGINE_TESTS=ON
        -DPANGU_BUILD_BENCHMARKS=OFF
)
_pangu_list_fixture_tests(BINARY "${testingBinary}" OUTPUT restoredTests)
string(JSON restoredCount LENGTH "${restoredTests}" tests)
if(NOT restoredCount EQUAL correctnessCount OR restoredCount EQUAL 0)
    message(FATAL_ERROR "Restoring testing did not restore registrations")
endif()
_pangu_configure_test_infrastructure_fixture(
    NAME benchmark-graph
    SOURCE "${engineFixture}"
    EXPECT pass
    ARGS
        ${nativeToolArgs}
        -DBUILD_TESTING=OFF
        -DPANGU_BUILD_ENGINE_TESTS=OFF
        -DPANGU_BUILD_BENCHMARKS=OFF
)
_pangu_check_benchmark_targets("${testingBinary}" OFF OFF)
_pangu_list_fixture_tests(BINARY "${testingBinary}" OUTPUT tests)
string(JSON count LENGTH "${tests}" tests)
if(NOT count EQUAL 0)
    message(FATAL_ERROR "Disabled testing retained ${count} tests")
endif()
set(missing "${PANGU_TEST_ROOT}/MissingEngine")
file(
    MAKE_DIRECTORY
        "${missing}/cmake"
        "${PANGU_TEST_ROOT}/MissingFixture"
)
file(COPY "${PANGU_ENGINE_ROOT}/cmake/PanguTestDependencies.cmake" DESTINATION "${missing}/cmake")
file(
    WRITE "${PANGU_TEST_ROOT}/MissingFixture/CMakeLists.txt"
    "cmake_minimum_required(VERSION 4.0)\nproject(Missing LANGUAGES CXX)\ninclude(\"${missing}/cmake/PanguTestDependencies.cmake\")\npangu_require_googlebenchmark()\n"
)
_pangu_configure_test_infrastructure_fixture(
    NAME missing
    SOURCE "${PANGU_TEST_ROOT}/MissingFixture"
    EXPECT fail
    DIAGNOSTIC "Google Benchmark source missing"
)
