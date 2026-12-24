cmake_minimum_required(VERSION 4.0)

# 用完整加载命令区分 dylib 的自身 ID、实际依赖及 LC_RPATH。
function(_pangu_macho_load_commands binary imports rpaths)
    execute_process(
        COMMAND
            /usr/bin/otool -L "${binary}"
        OUTPUT_VARIABLE dependencies
        COMMAND_ERROR_IS_FATAL ANY
    )
    execute_process(
        COMMAND
            /usr/bin/otool -l "${binary}"
        OUTPUT_VARIABLE commands
        COMMAND_ERROR_IS_FATAL ANY
    )
    string(
        REGEX MATCHALL "[\n][ \t]+[^\n]+ [(]compatibility version"
        dependencies
        "${dependencies}"
    )
    list(
        TRANSFORM dependencies
        REPLACE
            "^[\n][ \t]+| [(]compatibility version$"
            ""
    )
    if(binary MATCHES "[.]dylib$")
        list(POP_FRONT dependencies)
    endif()
    string(
        REGEX MATCHALL "cmd LC_RPATH[^\n]*\n[^\n]*\n[ \t]*path [^\n]+ [(]offset"
        paths
        "${commands}"
    )
    list(
        TRANSFORM paths
        REPLACE
            "^.*[ \t]path | [(]offset$"
            ""
    )
    set("${imports}" "${dependencies}" PARENT_SCOPE)
    set("${rpaths}" "${paths}" PARENT_SCOPE)
endfunction()

function(pangu_check_macho_package directory executable kind mode)
    if(mode STREQUAL "Modular")
        foreach(required IN ITEMS PanguWindow PanguInput Pangu${kind}-WindowGame)
            if(NOT EXISTS "${directory}/lib${required}.dylib")
                message(FATAL_ERROR "Missing package library: lib${required}.dylib")
            endif()
        endforeach()
    endif()
    file(GLOB libraries "${directory}/*.dylib")
    if(mode STREQUAL "Monolithic" AND libraries)
        message(FATAL_ERROR "Monolithic package contains dynamic libraries: ${libraries}")
    endif()
    if(kind STREQUAL "Game")
        file(
            GLOB foreign
            "${directory}/*PanguEditor*"
            "${directory}/*SceneEditor*"
            "${directory}/*ImGui*"
        )
        if(foreign)
            message(FATAL_ERROR "Editor binaries in Game package: ${foreign}")
        endif()
    endif()
    foreach(binary IN ITEMS "${directory}/${executable}" ${libraries})
        _pangu_macho_load_commands("${binary}" imports rpaths)
        foreach(dependency IN LISTS imports)
            if(dependency MATCHES "^@(rpath|loader_path|executable_path)/([^/]+)$")
                set(member "${CMAKE_MATCH_2}")
                if(NOT EXISTS "${directory}/${member}")
                    message(FATAL_ERROR "Missing dependency ${member} for ${binary}")
                endif()
            elseif(NOT dependency MATCHES "^(/usr/lib/|/System/Library/)")
                message(FATAL_ERROR "Non-system absolute dependency in ${binary}: ${dependency}")
            endif()
            if(kind STREQUAL "Game" AND dependency MATCHES "SceneEditor|ImGui")
                message(FATAL_ERROR "Editor dependency in Game: ${dependency}")
            endif()
        endforeach()
        if(imports MATCHES "@rpath/" AND NOT rpaths MATCHES "(^|;)@(loader_path|executable_path)(;|$)")
            message(FATAL_ERROR "Missing local LC_RPATH in ${binary}: ${rpaths}")
        endif()
        if(
            binary
                STREQUAL
                "${directory}/${executable}"
            AND mode
                STREQUAL
                "Modular"
            AND NOT imports
                MATCHES
                "libPanguWindow[.]dylib"
        )
            message(FATAL_ERROR "Missing executable Window dependency: ${binary}")
        endif()
    endforeach()
    if(mode STREQUAL "Modular")
        set(symbolOwner "${directory}/libPanguWindow.dylib")
    else()
        set(symbolOwner "${directory}/${executable}")
    endif()
    execute_process(
        COMMAND
            /usr/bin/nm -U "${symbolOwner}"
        OUTPUT_VARIABLE symbols
        COMMAND_ERROR_IS_FATAL ANY
    )
    if(NOT symbols MATCHES "QueryWindowModule")
        message(FATAL_ERROR "Missing defined Window query symbol: ${symbolOwner}")
    endif()
    execute_process(
        COMMAND
            /usr/bin/nm -U -j "${directory}/${executable}"
        OUTPUT_VARIABLE executableSymbols
        COMMAND_ERROR_IS_FATAL ANY
    )
    string(
        REPLACE "\n"
        ";"
        entries
        "${executableSymbols}"
    )
    list(FILTER entries INCLUDE REGEX "^_main$")
    list(LENGTH entries count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "Expected one defined _main in ${directory}/${executable}, got ${count}")
    endif()
endfunction()

function(pangu_check_macos_shaders manifest directory kind compilerAvailable)
    file(READ "${manifest}" run)
    string(JSON root GET "${run}" shaderRoot)
    if(NOT root STREQUAL "CompiledShaders")
        message(FATAL_ERROR "Unexpected shaderRoot: ${root}")
    endif()
    set(expected)
    if(compilerAvailable)
        set(expected
            MACOS/Graph.frag.metal
            MACOS/Graph.vert.metal
        )
        if(kind STREQUAL "Editor")
            list(
                APPEND expected
                MACOS/Overlay.frag.metal
                MACOS/Overlay.vert.metal
            )
        endif()
    endif()
    file(GLOB_RECURSE deployed RELATIVE "${directory}/${root}" "${directory}/${root}/*")
    string(JSON count LENGTH "${run}" shaders)
    set(listed)
    if(count GREATER 0)
        math(EXPR last "${count} - 1")
        foreach(index RANGE "${last}")
            string(
                JSON member
                GET "${run}"
                shaders
                "${index}"
            )
            list(APPEND listed "${member}")
        endforeach()
    endif()
    list(SORT listed)
    if(kind STREQUAL "Game")
        file(GLOB_RECURSE overlays RELATIVE "${directory}" "${directory}/*Overlay.*")
        if("${listed}" MATCHES "Overlay" OR overlays)
            message(FATAL_ERROR "Unexpected Overlay in Game: ${listed};${overlays}")
        endif()
    endif()
    if(NOT "${listed}" STREQUAL "${expected}" OR NOT "${deployed}" STREQUAL "${expected}")
        message(FATAL_ERROR "Unexpected ${kind} shaders: manifest=${listed}; files=${deployed}; expected=${expected}")
    endif()
    foreach(member IN LISTS deployed)
        file(READ "${directory}/${root}/${member}" magic LIMIT 4 HEX)
        file(SIZE "${directory}/${root}/${member}" size)
        if(NOT magic STREQUAL "4046534c" OR size LESS_EQUAL 60)
            message(FATAL_ERROR "Invalid FSL container: ${member}")
        endif()
    endforeach()
endfunction()

function(_pangu_macho_reject_graphics kind evidence)
    string(TOLOWER "${evidence}" evidence)
    set(libraries "libpangu(window|renderer|application|sceneeditor)[.](a|dylib)")
    set(frameworks
        "appkit|cocoa|coregraphics|coretext|gamecontroller|metal|metalkit|metalperformanceshaders|opengl|quartzcore"
    )
    if(evidence MATCHES "${libraries}|/(${frameworks})[.]framework/|-framework[ \t]+(${frameworks})([ \t\r\n]|$)")
        message(FATAL_ERROR "Unexpected headless ${kind}: ${CMAKE_MATCH_0}")
    endif()
endfunction()

function(pangu_check_headless_macho_links graph target)
    execute_process(
        COMMAND
            ninja -t commands "${target}"
        WORKING_DIRECTORY "${graph}"
        OUTPUT_VARIABLE commands
        COMMAND_ERROR_IS_FATAL ANY
    )
    string(
        REGEX MATCHALL "[^\r\n]*[ \t]-o[ \t][^\r\n]*"
        links
        "${commands}"
    )
    list(FILTER links EXCLUDE REGEX "[ \t]-c[ \t]")
    if(NOT links)
        message(FATAL_ERROR "Missing Mach-O link commands for ${target}")
    endif()
    list(JOIN links "\n" evidence)
    _pangu_macho_reject_graphics(Link "${evidence}")
endfunction()

function(pangu_check_headless_macho_imports)
    foreach(binary IN LISTS ARGN)
        _pangu_macho_load_commands("${binary}" imports rpaths)
        _pangu_macho_reject_graphics(Import "${imports}")
    endforeach()
endfunction()

function(pangu_run_macho work)
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -E env --unset=DISPLAY --unset=WAYLAND_DISPLAY --unset=DYLD_LIBRARY_PATH
            --unset=DYLD_FALLBACK_LIBRARY_PATH --unset=DYLD_FRAMEWORK_PATH --unset=DYLD_FALLBACK_FRAMEWORK_PATH
            --unset=DYLD_INSERT_LIBRARIES DYLD_PRINT_LIBRARIES=1 ${ARGN}
        WORKING_DIRECTORY "${work}"
        TIMEOUT 75
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors
    )
    set(result "${result}" PARENT_SCOPE)
    set(output "${output}" PARENT_SCOPE)
    set(errors "${errors}" PARENT_SCOPE)
endfunction()

function(_pangu_macho_check_core_text_load trace systemPath)
    string(TOLOWER "${trace}" calls)
    set(openCall "dyld\\[[0-9]+\\]:[ \t]+dlopen(_from)?\\(")
    if(calls MATCHES "${openCall}\"([^\"\r\n]*/coretext[.]framework/[^\"\r\n]*|coretext)\"")
        message(FATAL_ERROR "Unexpected headless Loaded: explicit CoreText load")
    endif()
    # 检查已加载的业务镜像，包含运行期加载的中间库。
    foreach(load IN LISTS ARGN)
        string(
            REGEX REPLACE "^\n?dyld\\[[0-9]+\\]: <[^>]+> "
            ""
            image
            "${load}"
        )
        if(NOT image MATCHES "^${systemPath}")
            _pangu_macho_load_commands("${image}" imports rpaths)
            if(imports MATCHES "/CoreText[.]framework/")
                message(FATAL_ERROR "Unexpected headless Loaded: ${image} imports CoreText")
            endif()
        endif()
    endforeach()
    # 只接受启用 API 观测后，在首次 dlopen 之前已出现的系统镜像。
    set(startup "${trace}")
    string(
        REGEX MATCH "(^|\n)${openCall}"
        firstOpen
        "${trace}"
    )
    if(firstOpen)
        string(
            FIND "${trace}"
            "${firstOpen}"
            position
        )
        string(SUBSTRING "${trace}" 0 "${position}" startup)
    endif()
    if(
        NOT trace
            MATCHES
            "dyld\\[[0-9]+\\]:[ \t]+_dyld_[A-Za-z0-9_]+\\("
        OR NOT startup
            MATCHES
            "dyld\\[[0-9]+\\]: <[^>]+> ${systemPath}[^\r\n]*/CoreText[.]framework/"
    )
        message(FATAL_ERROR "Unexpected headless Loaded: CoreText outside the observed system startup")
    endif()
endfunction()

function(pangu_check_headless_macho_loaded trace)
    string(
        REGEX MATCHALL "(^|\n)dyld\\[[0-9]+\\]: <[^>]+> /[^\r\n]+"
        loads
        "${trace}"
    )
    if(NOT loads)
        message(FATAL_ERROR "Missing dyld image trace")
    endif()
    if(loads MATCHES "/CoreText[.]framework/")
        set(systemPath "(/System/Volumes/Preboot/Cryptexes/OS)?/(System/Library|usr/lib)/")
        _pangu_macho_check_core_text_load("${trace}" "${systemPath}" ${loads})
        list(FILTER loads EXCLUDE REGEX "dyld\\[[0-9]+\\]: <[^>]+> ${systemPath}[^\r\n]*/CoreText[.]framework/")
    endif()
    list(JOIN loads "\n" evidence)
    _pangu_macho_reject_graphics(Loaded "${evidence}")
endfunction()

if(DEFINED machoControl)
    include("${engineSource}/Tests/Input/HeadlessDependencies.cmake")
    if(machoControl STREQUAL "MissingWindow")
        pangu_check_macho_package("${package}" PanguGame Game Modular)
    elseif(machoControl MATCHES "^(OldShaderRoot|Overlay|UnlistedOverlay)$")
        pangu_check_macos_shaders("${package}/Project.run.json" "${package}" Game OFF)
    elseif(machoControl STREQUAL "Header")
        pangu_check_headless_headers("${controlGraph}" HeadlessHeaderFixture)
    elseif(machoControl STREQUAL "StaticLink")
        pangu_check_headless_macho_links("${controlGraph}" HeadlessStaticFixture)
    elseif(machoControl STREQUAL "Import")
        pangu_check_headless_macho_imports("${headlessLinkFixture}")
    elseif(machoControl MATCHES "^(Loaded|CoreTextLoaded|LinkedCoreTextLoaded|TransitiveCoreTextLoaded)$")
        file(READ "${trace}" evidence)
        pangu_check_headless_macho_loaded("${evidence}")
    elseif(machoControl MATCHES "^(CoreText|GameController)Header$")
        pangu_check_headless_headers("${controlGraph}" "Headless${CMAKE_MATCH_1}Fixture")
    elseif(machoControl STREQUAL "CoreTextLink")
        pangu_check_headless_macho_links("${controlGraph}" HeadlessCoreTextFixture)
    elseif(machoControl STREQUAL "CoreTextImport")
        pangu_check_headless_macho_imports("${headlessCoreTextFixture}")
    endif()
endif()
