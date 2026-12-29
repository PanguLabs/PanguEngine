cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguTaskBenchmarks requires Clang.")
endif()

add_executable(PanguTaskBenchmarks TaskBenchmarks.cpp)
target_link_libraries(PanguTaskBenchmarks PRIVATE
    PanguBuildOptions Pangu::Task ThirdParty::GoogleBenchmarkMain ThirdParty::Taskflow
)
target_compile_definitions(PanguTaskBenchmarks PRIVATE TF_DISABLE_EXCEPTION_HANDLING=1)
set_target_properties(PanguTaskBenchmarks PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
