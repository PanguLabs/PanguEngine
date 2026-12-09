cmake_minimum_required(VERSION 4.0)
if(NOT (CMAKE_HOST_WIN32 OR CMAKE_HOST_LINUX OR CMAKE_HOST_APPLE))
    message(FATAL_ERROR "ModularGameNativeModuleLibrary requires a Windows, Linux or macOS host")
endif()
set(unit ModularGameNativeModuleLibrary)
include("${CMAKE_CURRENT_LIST_DIR}/../BuildSystem/Fixtures/StandaloneBuildTest.cmake")
_pangu_begin_test_run("${PANGU_TEST_ROOT}")
set(binary "${PANGU_TEST_ROOT}/Modular")
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    -S
    "${PANGU_SOURCE_ROOT}"
    -B
    "${binary}"
    -G
    Ninja
    ${projectCompilerArgs}
    -DCMAKE_BUILD_TYPE=Release
    -DPANGU_LINK_MODE=Modular
    -DPANGU_TARGET_KIND=Game
    -DBUILD_TESTING=ON
    -DPANGU_BUILD_ENGINE_TESTS=ON
    "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
)
_pangu_run_project_command(
    PASS
    ""
    "${CMAKE_COMMAND}"
    --build
    "${binary}"
    --parallel
    "${PANGU_TEST_BUILD_JOBS}"
    --target
    PanguNativeModuleLibraryTests
)
_pangu_run_project_command(
    PASS
    "100% tests passed"
    "${CMAKE_CTEST_COMMAND}"
    --test-dir
    "${binary}"
    -R
    "^PanguNativeModuleLibraryTests[.]"
    --output-on-failure
    --no-tests=error
)
