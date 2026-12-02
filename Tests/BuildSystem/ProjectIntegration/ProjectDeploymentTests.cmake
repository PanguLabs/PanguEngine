cmake_minimum_required(VERSION 4.0)
if(CMAKE_HOST_WIN32)
    set(suffix .exe)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/ProjectTestHelpers.cmake")
set(fixture "${PANGU_TEST_ROOT}/F")
set(name X1Game)
set(project "${fixture}/Projects/${name}")
file(
    COPY
        "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame/Source/OriginGame"
        "${PANGU_ENGINE_SOURCE_DIR}/Projects/X1Game/Source/X1Game"
    DESTINATION "${project}/Source"
)
set(header "${project}/Source/OriginGame/OriginGameModule.h")
file(READ "${header}" identity)
string(
    REPLACE "OriginGame_OriginGameExport"
    "X1Game_OriginGameExport"
    identity
    "${identity}"
)
string(
    REPLACE "ORIGINGAME_ORIGINGAME_API"
    "X1GAME_ORIGINGAME_API"
    identity
    "${identity}"
)
file(WRITE "${header}" "${identity}")
file(
    MAKE_DIRECTORY
        "${project}/Config"
        "${project}/Assets/Ordinary.framework"
)
file(WRITE "${project}/Config/test.txt" "config")
file(WRITE "${project}/Assets/Ordinary.framework/data" "resource")
file(WRITE "${project}/Assets/scene.txt" "scene")
# macOS 验收机无 Metal 编译器时仍执行 dyld 与业务入口验收。
set(hasShaderTools TRUE)
if(CMAKE_HOST_APPLE)
    execute_process(
        COMMAND
            xcrun -sdk macosx metal --version
        RESULT_VARIABLE metal
        OUTPUT_QUIET
        ERROR_QUIET
    )
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        --build
        "${PANGU_SAMPLER_BUILD}"
        --target
        PanguMacWindowSampler
    )
    if(NOT metal EQUAL 0)
        set(hasShaderTools FALSE)
        message(STATUS "Metal shader compiler unavailable; verifying packaged clear scene and native loader")
    endif()
endif()
if(hasShaderTools)
    file(COPY "${PANGU_ENGINE_SOURCE_DIR}/Projects/OriginGame/Shaders" DESTINATION "${project}")
endif()
file(WRITE "${project}/Project.toml" "[project]\nname = 'X1Game'\n[modules]\ngame = 'X1Game'\n")
file(
    WRITE "${fixture}/CMakeLists.txt"
    [=[
cmake_minimum_required(VERSION 4.0)
project(Deployment LANGUAGES C CXX)
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}" Engine EXCLUDE_FROM_ALL)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguProjects.cmake")
set(ENV{HOME} "${CMAKE_CURRENT_SOURCE_DIR}")
pangu_add_projects(ENGINE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
]=]
)
foreach(mode IN ITEMS Modular Monolithic)
    set(binary "${fixture}/${mode}")
    _pangu_run_project_command(
        PASS
        ""
        "${CMAKE_COMMAND}"
        -S
        "${fixture}"
        -B
        "${binary}"
        -G
        Ninja
        ${projectCompilerArgs}
        "-DPANGU_ENGINE_SOURCE_DIR=${PANGU_ENGINE_SOURCE_DIR}"
        "-DPANGU_META_HOST_BUILD_ROOT=${PANGU_META_HOST_BUILD_ROOT}"
        -DBUILD_TESTING=OFF
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
        -DCMAKE_BUILD_TYPE=Release
        "-DPANGU_LINK_MODE=${mode}"
        -DPANGU_TARGET_KIND=Game
    )
    _pangu_build_project_fixture(X1GameDeployGame)
    file(GLOB_RECURSE manifests "${fixture}/Project.run.json")
    list(FILTER manifests INCLUDE REGEX "/${mode}/.*/Deploy/Project.run.json$")
    list(LENGTH manifests count)
    if(NOT count EQUAL 1)
        message(FATAL_ERROR "Missing unique ${mode} deployment: ${manifests}")
    endif()
    cmake_path(GET manifests PARENT_PATH package)
    if(mode STREQUAL Modular)
        file(READ "${manifests}" prior)
        string(
            JSON previous
            GET "${prior}"
            modules
            0
            path
        )
        if(NOT EXISTS "${package}/${previous}")
            message(FATAL_ERROR "Missing initial module ${previous}")
        endif()
        file(WRITE "${package}/user.txt" "preserve")
        file(WRITE "${project}/Project.toml" "[project]\nname = 'X1Game'\n[modules]\ngame = 'OriginGame'\n")
        _pangu_build_project_fixture(X1GameDeployGame)
        if(EXISTS "${package}/${previous}" OR NOT EXISTS "${package}/user.txt")
            message(FATAL_ERROR "Updating the package must retire only the old module")
        endif()
    endif()
    file(READ "${manifests}" metadata)
    _pangu_reject_test_text("${metadata}" "${fixture}")
    foreach(path IN ITEMS Config/test.txt Assets/scene.txt)
        if(NOT EXISTS "${package}/${path}")
            message(FATAL_ERROR "Missing ${mode} resource ${path}")
        endif()
    endforeach()
    file(READ "${package}/Assets/Ordinary.framework/data" ordinaryResource)
    if(NOT ordinaryResource STREQUAL "resource" OR EXISTS "${package}/Ordinary.framework")
        message(FATAL_ERROR "Asset subdirectory must preserve its project-relative location")
    endif()
    if(mode STREQUAL Modular AND CMAKE_HOST_WIN32 AND NOT EXISTS "${package}/PanguGame-OriginGame.dll")
        message(FATAL_ERROR "Missing PanguGame-OriginGame.dll")
    endif()
    file(RENAME "${package}" "${PANGU_TEST_ROOT}/${mode}")
endforeach()
file(RENAME "${fixture}" "${PANGU_TEST_ROOT}/Hidden")
foreach(mode IN ITEMS Modular Monolithic)
    if(mode STREQUAL Modular)
        set(host PanguGame)
    else()
        set(host X1Game)
    endif()
    set(executable "${PANGU_TEST_ROOT}/${mode}/${host}${suffix}")
    set(cwd "${PANGU_TEST_ROOT}/Run-${mode}")
    file(MAKE_DIRECTORY "${cwd}")
    file(WRITE "${cwd}/observe-scenes" "")
    if(CMAKE_HOST_WIN32)
        _pangu_run_project_command(
            PASS
            "Normal exit 0"
            powershell.exe
            -NoLogo
            -NoProfile
            -NonInteractive
            -ExecutionPolicy
            Bypass
            -File
            "${PANGU_ENGINE_SOURCE_DIR}/Tests/Renderer/Acceptance/ObserveWin32.ps1"
            -Executable
            "${executable}"
            -WorkingDirectory
            "${cwd}"
            -LinkMode
            "${mode}"
            -Target
            FirstTriangle
            -Scene
            triangle
            -VerifyPackage
        )
        if(mode STREQUAL Modular)
            _pangu_require_test_text("${commandOutput}" "PanguGame-OriginGame.dll")
        endif()
    else()
        if(CMAKE_HOST_APPLE)
            set(loader
                --unset=DYLD_LIBRARY_PATH
                --unset=DYLD_FALLBACK_LIBRARY_PATH
                DYLD_PRINT_LIBRARIES=1
            )
            set(prefix "dyld\\[[0-9]+\\]:")
        else()
            set(loader
                --unset=LD_LIBRARY_PATH
                LD_DEBUG=libs
            )
            set(prefix "calling init:")
        endif()
        # 非法场景在启动后的业务入口报告；所有平台都能观测真实候选装载。
        _pangu_run_project_command(
            FAIL
            "Unknown OriginGame scene LoaderProbe"
            "${CMAKE_COMMAND}"
            -E
            chdir
            "${cwd}"
            "${CMAKE_COMMAND}"
            -E
            env
            ${loader}
            "${executable}"
            --scene
            LoaderProbe
        )
        if(CMAKE_HOST_APPLE)
            _pangu_run_project_command(
                PASS
                ""
                "${CMAKE_COMMAND}"
                -E
                chdir
                "${cwd}"
                "${CMAKE_COMMAND}"
                -E
                env
                ${loader}
                PANGU_OBSERVE_PROJECT_GAME=1
                /bin/sh
                "${PANGU_ENGINE_SOURCE_DIR}/Tests/Renderer/Acceptance/ObserveMac.sh"
                "${executable}"
                "${PANGU_MAC_WINDOW_SAMPLER}"
                --scene
                clear
            )
            set(graphicsOutput "${commandOutput}")
            string(
                REGEX MATCH
                    "(Metal unavailable;[^\r\n]+|Metal window colors[^\r\n]+|Screen Recording unavailable;[^\r\n]+)"
                observation
                "${graphicsOutput}"
            )
            if(NOT observation)
                message(FATAL_ERROR "Missing Mac graphics result for ${mode}")
            endif()
            message(STATUS "${mode}: ${observation}")
            file(READ "${cwd}/first-frame.stderr" commandOutput)
        elseif(CMAKE_HOST_LINUX)
            set(trace "${cwd}/loader.log")
            _pangu_run_project_command(
                PASS
                "exit 0"
                "${CMAKE_COMMAND}"
                -E
                chdir
                "${cwd}"
                python3
                "${PANGU_ENGINE_SOURCE_DIR}/Tests/Renderer/Acceptance/ObserveWayland.py"
                "${executable}"
                FirstTriangle
                --scene
                triangle
                --loader-trace
                "${trace}"
            )
            file(READ "${trace}" commandOutput)
            file(STRINGS "${PANGU_TEST_ROOT}/Hidden/${mode}/CMakeCache.txt" llvmRoot REGEX "^PANGU_LIBCXX_ROOT:PATH=")
            string(
                REGEX REPLACE "^PANGU_LIBCXX_ROOT:PATH="
                ""
                llvmRoot
                "${llvmRoot}"
            )
        endif()
        file(REAL_PATH "${PANGU_TEST_ROOT}/${mode}" deployed)
        string(
            REGEX MATCHALL "${prefix}[^\r\n]*"
            images
            "${commandOutput}"
        )
        set(foundBusiness FALSE)
        set(foundSystemRuntime FALSE)
        foreach(line IN LISTS images)
            if(NOT line MATCHES " (/[^\r\n]+)$")
                continue()
            endif()
            set(image "${CMAKE_MATCH_1}")
            string(STRIP "${image}" image)
            cmake_path(GET image FILENAME library)
            if(EXISTS "${deployed}/${library}")
                file(REAL_PATH "${image}" loadedImage)
                file(REAL_PATH "${deployed}/${library}" packagedImage)
                if(NOT loadedImage STREQUAL packagedImage)
                    message(FATAL_ERROR "Packaged library resolved elsewhere: ${line}")
                endif()
            endif()
            if(CMAKE_HOST_LINUX AND llvmRoot AND library MATCHES "^lib(c[+][+](abi)?|unwind)[.]so([.][0-9]+)*$")
                cmake_path(
                    IS_PREFIX
                    llvmRoot
                    "${image}"
                    NORMALIZE
                    toolchainLibrary
                )
                if(toolchainLibrary)
                    continue()
                endif()
            endif()
            if(image MATCHES "^(/System/|/usr/lib/|/lib(64)?/)")
                if(
                    (
                        CMAKE_HOST_APPLE
                        AND library
                            STREQUAL
                            "libSystem.B.dylib"
                    )
                    OR (
                        CMAKE_HOST_LINUX
                        AND library
                            STREQUAL
                            "libc.so.6"
                    )
                )
                    set(foundSystemRuntime TRUE)
                endif()
                continue()
            endif()
            file(REAL_PATH "${image}" resolved)
            cmake_path(
                IS_PREFIX
                deployed
                "${resolved}"
                NORMALIZE
                local
            )
            if(NOT local)
                message(FATAL_ERROR "Loaded outside package or system libraries: ${line}")
            endif()
            if(resolved MATCHES "/libPanguGame-OriginGame[.]")
                set(foundBusiness TRUE)
            endif()
        endforeach()
        if(NOT foundSystemRuntime)
            message(FATAL_ERROR "Missing system C runtime in ${mode} loader trace")
        endif()
        if(mode STREQUAL Modular AND NOT foundBusiness)
            message(FATAL_ERROR "Missing deployed business module in loader trace")
        endif()
    endif()
endforeach()
file(RENAME "${PANGU_TEST_ROOT}/Hidden" "${fixture}")
