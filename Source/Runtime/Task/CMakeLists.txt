cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguTask requires Clang.")
endif()

pangu_module_library_type(moduleType)
add_library(PanguTask ${moduleType}
    Private/ReadyQueue.cpp
    Private/TaskGraph.cpp
    Private/TaskModule.cpp
    Private/TaskScheduler.cpp
    Private/TaskflowExecutor.cpp
)
add_library(Pangu::Task ALIAS PanguTask)
pangu_configure_module(PanguTask EXPORT_MACRO PG_TASK_API)
# Taskflow 仅包含头文件，静态库消费者也不需要该目标。
target_link_libraries(PanguTask PUBLIC Pangu::Foundation Pangu::Module PRIVATE
    "$<BUILD_LOCAL_INTERFACE:ThirdParty::Taskflow>"
)
target_include_directories(PanguTask PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
set_property(SOURCE Private/TaskflowExecutor.cpp APPEND PROPERTY COMPILE_DEFINITIONS TF_DISABLE_EXCEPTION_HANDLING=1)
pangu_export_module_query(
    TARGET PanguTask
    ID pg::task::kTaskModuleId
    ID_HEADER TaskModule.h
    QUERY pg::task::QueryTaskModule
    HEADER TaskModule.h
)
