cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguTaskTests requires Clang.")
endif()

include("${PROJECT_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
pangu_require_googletest(RTTI ON)
add_executable(PanguTaskTests TaskBackendTests.cpp TaskGraphTests.cpp)
target_link_libraries(PanguTaskTests PRIVATE PanguBuildOptions Pangu::Task ThirdParty::GoogleTestMain)
pangu_stage_host_runtime(TARGET PanguTaskTests)
pangu_register_gtest(TARGET PanguTaskTests AREA task BOUNDARY unit TIER fast REQUIRES threads)

pangu_module_library_type(providerType)
add_library(PanguTaskProvider ${providerType} Fixtures/TaskProvider.cpp)
pangu_configure_module(PanguTaskProvider)
target_include_directories(PanguTaskProvider PRIVATE Fixtures)
target_link_libraries(PanguTaskProvider PRIVATE Pangu::Task)
pangu_export_module_query(
    TARGET PanguTaskProvider
    ID pg::task::test::kProviderId
    ID_HEADER TaskProvider.h
    QUERY pg::task::test::QueryTaskProvider
    HEADER TaskProvider.h
)

add_executable(PanguTaskLifetimeTests TaskLifetimeTests.cpp)
target_link_libraries(PanguTaskLifetimeTests PRIVATE PanguBuildOptions Pangu::Task ThirdParty::GoogleTestMain)
if(PANGU_LINK_MODE STREQUAL "Modular")
    target_link_libraries(PanguTaskProvider PRIVATE PanguScopeTestSupport)
    target_compile_definitions(PanguTaskProvider PRIVATE PG_TEST_MODULAR=1)
    target_link_libraries(PanguTaskLifetimeTests PRIVATE PanguScopeTestSupport)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # ELF 可执行文件与动态夹具通过同一份公开 RTTI 精确匹配借用类型。
        set_target_properties(PanguTaskLifetimeTests PROPERTIES ENABLE_EXPORTS ON)
    endif()
    add_dependencies(PanguTaskLifetimeTests PanguTaskProvider)
    target_compile_definitions(PanguTaskLifetimeTests PRIVATE PG_TASK_PROVIDER_PATH="$<TARGET_FILE:PanguTaskProvider>")
    set(providerRequires threads subprocess)
else()
    target_link_libraries(PanguTaskLifetimeTests PRIVATE PanguTaskProvider)
    set(providerRequires threads)
endif()
pangu_stage_host_runtime(TARGET PanguTaskLifetimeTests)
pangu_register_gtest(TARGET PanguTaskLifetimeTests AREA task BOUNDARY integration TIER fast REQUIRES ${providerRequires})
