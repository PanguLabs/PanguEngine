pangu_tests_enabled(ownershipTestsEnabled)
if(ownershipTestsEnabled)
    add_executable(TestOwnershipProjectProbe EXCLUDE_FROM_ALL "${CMAKE_CURRENT_LIST_DIR}/Probe.cpp")
    target_link_libraries(TestOwnershipProjectProbe PRIVATE PanguBuildOptions)
    pangu_register_test(NAME TestOwnershipProjectProbe COMMAND TestOwnershipProjectProbe
        BOUNDARY integration AREA build TIER precommit BUILD_TARGETS TestOwnershipProjectProbe)

    if(TARGET MyGameGameplay)
        include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
        pangu_require_googletest(RTTI ON)
        add_executable(TestOwnershipProjectCase EXCLUDE_FROM_ALL "${CMAKE_CURRENT_LIST_DIR}/Case.cpp")
        target_link_libraries(TestOwnershipProjectCase PRIVATE PanguBuildOptions ThirdParty::GoogleTestMain)
        pangu_stage_host_runtime(TARGET TestOwnershipProjectCase)
        pangu_register_gtest(TARGET TestOwnershipProjectCase BOUNDARY integration AREA build TIER fast
            DISCOVERY_TIMEOUT 30)
    endif()
endif()
