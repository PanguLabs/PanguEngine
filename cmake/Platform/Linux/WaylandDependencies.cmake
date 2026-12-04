find_package(PkgConfig REQUIRED)
pkg_check_modules(PanguWayland REQUIRED IMPORTED_TARGET GLOBAL wayland-client)
pkg_check_modules(PanguLibdecor REQUIRED IMPORTED_TARGET GLOBAL libdecor-0>=0.2.2)
