cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguWindow requires Clang.")
endif()

pangu_module_library_type(moduleType)
add_library(PanguWindow ${moduleType}
    Private/WindowModule.cpp
)
add_library(Pangu::Window ALIAS PanguWindow)
if(WIN32)
    target_sources(PanguWindow PRIVATE Private/Win32/Window.cpp Private/Win32/Metrics.cpp Private/Win32/MessagePump.cpp)
    target_sources(PanguWindow PRIVATE Private/Win32/TextInput.cpp Private/Win32/WindowCommands.cpp
        Private/Win32/PointerControl.cpp Private/Win32/Clipboard.cpp)
    target_link_libraries(PanguWindow PRIVATE user32 imm32)
endif()
pangu_configure_module(PanguWindow EXPORT_MACRO PG_WINDOW_API)
target_link_libraries(PanguWindow PUBLIC Pangu::Module)
target_include_directories(PanguWindow PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
pangu_export_module_query(
    TARGET PanguWindow
    ID pg::window::kWindowModuleId
    ID_HEADER WindowModule.h
    QUERY pg::window::QueryWindowModule
    HEADER WindowModule.h
)
