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
    if(BUILD_TESTING AND PANGU_BUILD_ENGINE_TESTS)
        target_sources(PanguWindow PRIVATE Private/Android/Touch.cpp)
    endif()
    target_sources(PanguWindow PRIVATE Private/Win32/Window.cpp Private/Win32/Metrics.cpp Private/Win32/MessagePump.cpp)
    target_sources(PanguWindow PRIVATE Private/Win32/TextInput.cpp Private/Win32/WindowCommands.cpp
        Private/Win32/PointerControl.cpp Private/Win32/Clipboard.cpp)
    target_link_libraries(PanguWindow PRIVATE user32 imm32)
elseif(ANDROID)
    target_sources(PanguWindow PRIVATE Private/Android/Touch.cpp Private/Android/Native.cpp)
    target_link_libraries(PanguWindow PRIVATE android)
elseif(LINUX)
    _pangu_require_wayland()
    find_package(PkgConfig REQUIRED)
    _pangu_require_wayland_cursor()
    target_sources(PanguWindow PRIVATE Private/Wayland/Window.cpp Private/Wayland/MessagePump.cpp)
    target_sources(PanguWindow PRIVATE Private/Wayland/Metrics.cpp Private/Wayland/WindowCommands.cpp Private/Wayland/Seat.cpp)
    target_sources(PanguWindow PRIVATE Private/Wayland/PointerControl.cpp)
    target_sources(PanguWindow PRIVATE Private/Wayland/TextInput.cpp Private/Wayland/Clipboard.cpp Private/Wayland/Dialogs.cpp)
    target_link_libraries(PanguWindow PRIVATE ThirdParty::WaylandWindow PkgConfig::PanguWaylandCursor)
    _pangu_add_wayland_protocol(PanguWindow stable/xdg-shell/xdg-shell)
    _pangu_add_wayland_protocol(PanguWindow stable/viewporter/viewporter)
    _pangu_add_wayland_protocol(PanguWindow staging/fractional-scale/fractional-scale-v1)
    _pangu_add_wayland_protocol(PanguWindow unstable/pointer-constraints/pointer-constraints-unstable-v1)
    _pangu_add_wayland_protocol(PanguWindow unstable/relative-pointer/relative-pointer-unstable-v1)
    _pangu_add_wayland_protocol(PanguWindow unstable/text-input/text-input-unstable-v3)
elseif(APPLE AND NOT IOS)
    if(NOT CMAKE_OBJCXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "PanguWindow requires Objective-C++ Clang.")
    endif()
    target_sources(PanguWindow PRIVATE Private/Mac/Window.mm Private/Mac/MessagePump.mm Private/Mac/Metrics.cpp)
    target_sources(PanguWindow PRIVATE Private/Mac/WindowCommands.mm Private/Mac/Dialogs.mm)
    target_sources(PanguWindow PRIVATE Private/Mac/Input.mm Private/Mac/PointerControl.mm)
    target_sources(PanguWindow PRIVATE Private/Mac/TextInput.mm Private/Mac/Clipboard.mm)
    target_link_libraries(PanguWindow PRIVATE "-framework AppKit" "-framework QuartzCore" "-framework CoreGraphics")
    target_compile_options(PanguWindow PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    set_target_properties(PanguWindow PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON OBJCXX_EXTENSIONS OFF)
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
