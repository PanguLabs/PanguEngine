cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Pangu Module tests require Clang.")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_subdirectory(Support)

add_executable(
    PanguModuleUnitTests
    ModuleIdentityTests.cpp
    ModuleUseTests.cpp
    ScopeAccessTests.cpp
    ScopeBuildTests.cpp
    ScopeTypeTests.cpp
)

target_include_directories(PanguModuleUnitTests PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Module/Private")
target_link_libraries(
    PanguModuleUnitTests
    PRIVATE
        PanguBuildOptions
        PanguModule
        PanguScopeTestSupport
        ThirdParty::GoogleTestMain
)
set_target_properties(
    PanguModuleUnitTests
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
pangu_register_gtest(TARGET PanguModuleUnitTests BOUNDARY unit AREA module TIER fast)

add_executable(PanguModuleConcurrencyTests ScopeAccessConcurrencyTests.cpp)
target_link_libraries(
    PanguModuleConcurrencyTests
    PRIVATE
        PanguBuildOptions
        PanguModule
        PanguScopeTestSupport
        ThirdParty::GoogleTestMain
)
set_target_properties(
    PanguModuleConcurrencyTests
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
pangu_register_gtest(TARGET PanguModuleConcurrencyTests BOUNDARY unit AREA module TIER precommit REQUIRES threads)

add_executable(PanguModuleUnloadTests ModuleCodePinTests.cpp)
target_include_directories(PanguModuleUnloadTests PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Module/Private")
target_link_libraries(
    PanguModuleUnloadTests
    PRIVATE
        PanguBuildOptions
        PanguModule
        PanguScopeTestSupport
        ThirdParty::GoogleTestMain
)
set_target_properties(
    PanguModuleUnloadTests
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PANGU_LINK_MODE STREQUAL "Modular")
    # 常驻 Factory 在 EXE 内参与公共类型 RTTI；ELF 还须将其公开符号放入动态符号表。
    set_target_properties(
        PanguModuleUnloadTests
        PROPERTIES
            ENABLE_EXPORTS
                ON
    )
endif()
pangu_register_gtest(
    TARGET PanguModuleUnloadTests
    BOUNDARY integration
    AREA module
    TIER precommit
    REQUIRES
        threads
        subprocess
)

add_executable(PanguScopeBuildMockTests ScopeBuildMockTests.cpp)
target_link_libraries(
    PanguScopeBuildMockTests
    PRIVATE
        PanguBuildOptions
        PanguModule
        ThirdParty::GoogleMockMain
)
set_target_properties(
    PanguScopeBuildMockTests
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
pangu_register_gtest(TARGET PanguScopeBuildMockTests BOUNDARY unit AREA module TIER fast)

add_executable(
    PanguModuleIntegrationTests
    ModuleDiagnosticsTests.cpp
    ModuleWaitTests.cpp
    ModuleMetadataTests.cpp
    ScopeResourceAccessTests.cpp
    ModuleManagerTests.cpp
    ResidentModuleTests.cpp
    BatchLoadTests.cpp
)
add_subdirectory(Fixtures/ResourceAccess)
target_include_directories(
    PanguModuleUnitTests
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/ResourceAccess"
        "${CMAKE_CURRENT_BINARY_DIR}/Fixtures/ResourceAccess"
)
if(PANGU_LINK_MODE STREQUAL "Monolithic")
    target_link_libraries(PanguModuleUnitTests PRIVATE PanguScopeResourceFixture)
else()
    target_compile_definitions(PanguModuleUnitTests PRIVATE PG_TEST_MODULAR=1)
    add_dependencies(PanguModuleUnitTests PanguScopeResourceFixture)
endif()
target_include_directories(
    PanguModuleIntegrationTests
    PRIVATE
        "${PROJECT_SOURCE_DIR}/Source/Runtime/Module/Private"
        "${PROJECT_SOURCE_DIR}/Source/Runtime/Log/Private"
        "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/ResourceAccess"
        "${CMAKE_CURRENT_BINARY_DIR}/Fixtures/ResourceAccess"
)
if(PANGU_LINK_MODE STREQUAL "Monolithic")
    target_link_libraries(PanguModuleIntegrationTests PRIVATE PanguScopeResourceFixture)
else()
    add_dependencies(PanguModuleIntegrationTests PanguScopeResourceFixture)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND PANGU_LINK_MODE STREQUAL "Modular")
    # EXE 参与跨 DSO 的公开类型 RTTI 值比较。
    set_target_properties(
        PanguModuleIntegrationTests
        PROPERTIES
            ENABLE_EXPORTS
                ON
    )
endif()
if(PANGU_LINK_MODE STREQUAL "Monolithic")
    target_sources(
        PanguModuleIntegrationTests
        PRIVATE
            StaticModuleHostTests.cpp
            RegistrationTests.cpp
            ScopeLifecycleTests.cpp
    )
else()
    target_compile_definitions(PanguModuleIntegrationTests PRIVATE PG_TEST_MODULAR=1)
endif()
target_link_libraries(
    PanguModuleIntegrationTests
    PRIVATE
        PanguBuildOptions
        PanguModule
        PanguScopeTestSupport
        PanguManualMetaFixture
        ThirdParty::GoogleTestMain
)
set_target_properties(
    PanguModuleIntegrationTests
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
pangu_register_gtest(TARGET PanguModuleIntegrationTests BOUNDARY integration AREA module TIER fast)

if(PANGU_LINK_MODE STREQUAL "Modular")
    add_subdirectory(Fixtures/Shared)
    target_include_directories(
        PanguModuleIntegrationTests
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/Shared"
            "${CMAKE_CURRENT_BINARY_DIR}/Fixtures/Shared"
    )
    add_dependencies(
        PanguModuleIntegrationTests
        PanguSharedProvider
        PanguSharedConsumer
        PanguMissingQuery
        PanguNullQuery
    )
    target_sources(PanguModuleIntegrationTests PRIVATE SharedScopeLifecycleTests.cpp)
    add_dependencies(
        PanguModuleIntegrationTests
        PanguScopeProvider
        PanguScopeConsumer
    )
    add_executable(PanguModuleLifetimeFixture ModuleLifetimeFixture.cpp)
    target_include_directories(
        PanguModuleLifetimeFixture
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/Shared"
            "${CMAKE_CURRENT_BINARY_DIR}/Fixtures/Shared"
    )
    target_link_libraries(
        PanguModuleLifetimeFixture
        PRIVATE
            PanguBuildOptions
            PanguModule
            PanguScopeTestSupport
    )
    set_target_properties(
        PanguModuleLifetimeFixture
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/Bin"
    )
    add_dependencies(PanguModuleLifetimeFixture PanguScopeProvider)
    pangu_register_test(
        NAME ModuleLifetime
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPANGU_MODULE_LIFETIME_TEST=$<TARGET_FILE:PanguModuleLifetimeFixture>"
            "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/ModuleLifetime"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/ModuleLifetimeTests.cmake"
        BOUNDARY integration
        AREA module
        TIER precommit
        BUILD_TARGETS
            PanguModuleLifetimeFixture
        REQUIRES
            subprocess
    )
    target_sources(
        PanguModuleUnloadTests
        PRIVATE
            ModuleUnloadTests.cpp
            ModuleUnloadConcurrencyTests.cpp
    )
    add_dependencies(
        PanguModuleUnloadTests
        PanguScopeProvider
        PanguDiagnosticsCleanup
    )
    target_include_directories(
        PanguModuleUnloadTests
        PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/Fixtures/Shared"
            "${CMAKE_CURRENT_BINARY_DIR}/Fixtures/Shared"
    )
    add_dependencies(
        PanguModuleUnloadTests
        PanguSharedProvider
        PanguSharedConsumer
        PanguMissingQuery
        PanguNullQuery
    )
else()
    add_subdirectory(Fixtures)
endif()

if(PANGU_LINK_MODE STREQUAL "Monolithic")
    add_executable(PanguScopeDestructorFixture ScopeDestructorFixture.cpp)
    target_link_libraries(
        PanguScopeDestructorFixture
        PRIVATE
            PanguBuildOptions
            PanguModule
    )
    set_target_properties(
        PanguScopeDestructorFixture
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/Bin"
    )
    pangu_register_test(
        NAME ScopeDestructor
        COMMAND
            "${CMAKE_COMMAND}"
            "-DPANGU_SCOPE_TEST=$<TARGET_FILE:PanguScopeDestructorFixture>"
            "-DPANGU_TEST_ROOT=${PANGU_TEST_ARTIFACT_ROOT}/ScopeDestructor"
            -P
            "${CMAKE_CURRENT_SOURCE_DIR}/ScopeDestructorTests.cmake"
        BOUNDARY integration
        AREA module
        TIER precommit
        BUILD_TARGETS
            PanguScopeDestructorFixture
        REQUIRES
            subprocess
    )
endif()
