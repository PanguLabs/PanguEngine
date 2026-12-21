cmake_minimum_required(VERSION 4.0)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/ValidateBuildEnvironment.cmake")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjectConsumer.cmake")
set(PANGU_PROJECT_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/Project.toml")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_EXTENSIONS OFF)
pangu_initialize_project_launcher()
project(WindowProject LANGUAGES C CXX)
if(NOT WIN32 OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "WindowProject requires Windows Clang")
endif()
pangu_configure_project_consumer(MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/Project.toml"
    ENGINE_ROOT "${PANGU_ENGINE_SOURCE_DIR}" ENGINE_BUILD "${PANGU_ENGINE_BUILD_ROOT}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Contract.cpp" [=[
#include <ModuleDescriptor.h>
#include <WindowModule.h>
int main()
{
    const auto* window = pg::window::QueryWindowModule();
    return window != nullptr && window->Descriptor.Id == pg::window::kWindowModuleId ? 0 : 1;
}
]=])
add_executable(WindowContract "${CMAKE_CURRENT_BINARY_DIR}/Contract.cpp")
target_link_libraries(WindowContract PRIVATE PanguBuildOptions Pangu::Window)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Contract.cmake"
    CONTENT "set(contract [==[$<TARGET_FILE:WindowContract>]==])\n")
