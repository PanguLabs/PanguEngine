cmake_minimum_required(VERSION 4.0)
if(NOT TARGET PanguScopeTestSupport)
    add_subdirectory("${PROJECT_SOURCE_DIR}/Tests/Module/Support" "${CMAKE_CURRENT_BINARY_DIR}/Support")
endif()
add_executable(
    PanguModuleBenchmarks
    ModuleIdentityBenchmarks.cpp
    ScopeAccessBenchmarks.cpp
    StaticModuleHostBenchmarks.cpp
)
target_include_directories(
    PanguModuleBenchmarks PRIVATE "${PROJECT_SOURCE_DIR}/Source/Runtime/Module/Private" "${PROJECT_SOURCE_DIR}/Tests/Module/Fixtures"
)
target_link_libraries(
    PanguModuleBenchmarks
    PRIVATE
        PanguModule
        PanguBuildOptions
        PanguScopeTestSupport
        ThirdParty::GoogleBenchmarkMain
)
set_target_properties(
    PanguModuleBenchmarks
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
