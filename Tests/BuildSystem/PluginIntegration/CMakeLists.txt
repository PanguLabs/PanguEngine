cmake_minimum_required(VERSION 4.0)

function(_pangu_register_source_plugin_test name script)
    _pangu_prepare_test_directory(testRoot "${PANGU_TEST_ARTIFACT_ROOT}" "${name}")
    pangu_register_test(
        NAME "${name}"
        COMMAND
            "${CMAKE_COMMAND}"
            -E
            env
            "CMAKE_BUILD_PARALLEL_LEVEL=${PANGU_TEST_BUILD_JOBS}"
            "${CMAKE_COMMAND}"
            "-DPANGU_ENGINE_SOURCE_DIR=${PROJECT_SOURCE_DIR}"
            "-DPANGU_SOURCE_ROOT=${PROJECT_SOURCE_DIR}"
            "-DPANGU_TEST_ROOT=${testRoot}"
            "-DPANGU_TEST_BUILD_JOBS=${PANGU_TEST_BUILD_JOBS}"
            "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=${PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE}"
            "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_TEST_ARTIFACT_ROOT}"
            ${ARGN}
            -P
            "${script}"
        BOUNDARY system
        AREA plugins
        TIER full
        TYPES
            regression
        REQUIRES
            subprocess
            nested-build
        PROCESSORS "${PANGU_TEST_BUILD_JOBS}"
        TIMEOUT 900
    )
    set_tests_properties(
        "${name}"
        PROPERTIES
            RESOURCE_LOCK
                PanguMetaHostBuild
    )
endfunction()

_pangu_register_source_plugin_test(
    PluginIntegration.BuildToolConfigure
    "${CMAKE_CURRENT_SOURCE_DIR}/BuildToolConfigureTests.cmake"
)
foreach(scenario IN ITEMS FileLinks DirectoryLinks)
    _pangu_register_source_plugin_test(
        "PluginIntegration.Discovery${scenario}"
        "${CMAKE_CURRENT_SOURCE_DIR}/PluginDiscoveryInvalidationTests.cmake"
        "-DPANGU_INVALIDATION_SCENARIO=${scenario}"
    )
endforeach()
