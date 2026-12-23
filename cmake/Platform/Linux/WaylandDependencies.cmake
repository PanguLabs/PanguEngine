include_guard(GLOBAL)

find_package(PkgConfig REQUIRED)
pkg_check_modules(PanguWayland REQUIRED IMPORTED_TARGET GLOBAL wayland-client)
pkg_check_modules(PanguLibdecor REQUIRED IMPORTED_TARGET GLOBAL libdecor-0>=0.2.2)

function(_pangu_require_wayland_cursor)
    if(NOT TARGET PkgConfig::PanguWaylandCursor)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(PanguWaylandCursor REQUIRED IMPORTED_TARGET GLOBAL wayland-cursor)
    endif()
endfunction()

function(_pangu_require_linux_desktop_keyboard)
    if(NOT TARGET PkgConfig::PanguXkbCommon)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(PanguXkbCommon REQUIRED IMPORTED_TARGET GLOBAL xkbcommon)
    endif()
endfunction()

function(_pangu_require_linux_gamepad)
    if(NOT TARGET PkgConfig::PanguLinuxGamepad)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(PanguLinuxGamepad REQUIRED IMPORTED_TARGET GLOBAL libudev libevdev)
    endif()
endfunction()

function(_pangu_add_wayland_protocol targetName protocol)
    find_program(waylandScanner NAMES wayland-scanner REQUIRED NO_CACHE)
    pkg_get_variable(protocolRoot wayland-protocols pkgdatadir)
    set(xml "${protocolRoot}/${protocol}.xml")
    if(NOT protocolRoot OR NOT EXISTS "${xml}")
        message(FATAL_ERROR "Missing Wayland protocol XML: ${protocol}.xml (wayland-protocols)")
    endif()

    cmake_path(GET protocol FILENAME protocolName)
    set(outputDir "${CMAKE_CURRENT_BINARY_DIR}/Generated/Wayland")
    set(header "${outputDir}/${protocolName}-client-protocol.h")
    set(code "${outputDir}/${protocolName}-protocol.c")
    add_custom_command(
        OUTPUT "${header}" "${code}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${outputDir}"
        COMMAND "${waylandScanner}" client-header "${xml}" "${header}"
        COMMAND "${waylandScanner}" private-code "${xml}" "${code}"
        DEPENDS "${xml}" "${waylandScanner}"
        VERBATIM
    )
    target_sources("${targetName}" PRIVATE "${header}" "${code}")
    target_include_directories("${targetName}" SYSTEM PRIVATE "${outputDir}")
endfunction()
