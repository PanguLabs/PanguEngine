cmake_minimum_required(VERSION 4.0)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/ValidateBuildEnvironment.cmake")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjectConsumer.cmake")
set(PANGU_PROJECT_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/Project.toml")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_CXX_EXTENSIONS OFF)
pangu_initialize_project_launcher()
project(WindowProject LANGUAGES C CXX)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguPlatform.cmake")
if(NOT (WIN32 OR LINUX OR (APPLE AND NOT IOS)) OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "WindowProject requires Clang on Windows, Linux or macOS")
endif()
pangu_configure_project_consumer(MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/Project.toml"
    ENGINE_ROOT "${PANGU_ENGINE_SOURCE_DIR}" ENGINE_BUILD "${PANGU_ENGINE_BUILD_ROOT}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/Contract.cpp" [=[
#include <InputModule.h>
#include <ModuleDescriptor.h>
#include <WindowModule.h>

int main()
{
    const auto* window = pg::window::QueryWindowModule();
    const auto* input = pg::input::QueryInputModule();
    const bool windowValid = window != nullptr && window->Descriptor.Id == pg::window::kWindowModuleId;
    const bool inputValid = input != nullptr && input->Descriptor.Id == pg::input::kInputModuleId;
    return windowValid && inputValid ? 0 : 1;
}
]=])
add_executable(WindowContract "${CMAKE_CURRENT_BINARY_DIR}/Contract.cpp")
target_link_libraries(WindowContract PRIVATE PanguBuildOptions Pangu::Window Pangu::Input)
if(LINUX OR (APPLE AND NOT IOS))
    pangu_stage_host_runtime(TARGET WindowContract APPLICATION)
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Contract.cmake"
    CONTENT "set(contract [==[$<TARGET_FILE:WindowContract>]==])\n")
