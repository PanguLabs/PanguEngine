cmake_minimum_required(VERSION 4.0)
get_filename_component(engine "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)
if(NOT config MATCHES "^(Debug|Release)$" OR NOT kind MATCHES "^(Editor|Game)$")
    message(FATAL_ERROR "Desktop project builds require Editor or Game, and Debug or Release")
endif()
if(NOT linkMode MATCHES "^(Modular|Monolithic)$" OR (kind STREQUAL "Editor" AND NOT linkMode STREQUAL "Modular"))
    message(FATAL_ERROR "Desktop project builds support Editor Modular, Game Modular and Game Monolithic")
endif()
if(CMAKE_HOST_WIN32)
    set(platform Windows)
    set(platformRoot "${engine}/Build/Windows")
    set(compilerSuffix .exe)
else()
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        set(platform Linux)
    elseif(CMAKE_HOST_APPLE)
        set(platform macOS)
    else()
        message(FATAL_ERROR "Desktop project builds require Windows, Linux or macOS")
    endif()
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/${platform}")
    set(toolchainArgs "-DCMAKE_TOOLCHAIN_FILE=${engine}/cmake/Platform/${platform}/Toolchain.cmake")
endif()
if(IS_DIRECTORY "${manifest}")
    set(manifest "${manifest}/Project.toml")
endif()
if(NOT EXISTS "${manifest}")
    message(FATAL_ERROR "Missing project manifest: ${manifest}")
endif()
file(REAL_PATH "${manifest}" manifest)
cmake_path(GET manifest FILENAME filename)
string(TOLOWER "${filename}" filename)
if(NOT filename STREQUAL "project.toml")
    message(FATAL_ERROR "Expected a project directory or Project.toml: ${manifest}")
endif()
cmake_path(GET manifest PARENT_PATH projectRoot)
cmake_path(GET projectRoot PARENT_PATH parent)
file(REAL_PATH "${engine}/Projects" nativeProjects)
if(CMAKE_HOST_WIN32)
    string(TOLOWER "${parent}" parent)
    string(TOLOWER "${nativeProjects}" nativeProjects)
endif()
if(NOT parent STREQUAL nativeProjects)
    include("${CMAKE_CURRENT_LIST_DIR}/PanguEngineRevision.cmake")
    set(PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE OFF)
    pangu_validate_project_lock("${engine}" "${manifest}")
endif()
set(engineBuild "${platformRoot}/${kind}/${linkMode}/${config}")
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildLayout.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildLock.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildLauncher.cmake")
_pangu_lock_build_root("${engineBuild}" Engine)
_pangu_check_engine_cache("${engineBuild}")
pangu_claim_config_root(ROOT "${engineBuild}" ROLE Engine SOURCE "${engine}")
if(platform STREQUAL Linux AND EXISTS "${engineBuild}/CMakeCache.txt")
    load_cache("${engineBuild}" READ_WITH_PREFIX producer_ PANGU_LIBCXX_ROOT)
    if(producer_PANGU_LIBCXX_ROOT)
        list(APPEND toolchainArgs "-DPANGU_LIBCXX_ROOT=${producer_PANGU_LIBCXX_ROOT}")
    endif()
endif()
function(_pangu_run_project_build)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${engine}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

if(jobs)
    set(parallel
        --parallel
        "${jobs}"
    )
endif()
if(fresh)
    set(reconfigure --fresh)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/PanguBuildTool.cmake")
pangu_prepare_build_tool(tool "${engineBuild}")
execute_process(
    COMMAND
        "${tool}" projects --engine-root "${engine}" --project "${manifest}"
    OUTPUT_VARIABLE projects
    COMMAND_ERROR_IS_FATAL ANY
)
string(
    JSON name
    GET "${projects}"
    0
    name
)
if(NOT target)
    set(target "${name}For${kind}")
elseif(NOT target STREQUAL "${name}For${kind}" AND NOT (kind STREQUAL "Game" AND target STREQUAL "${name}DeployGame"))
    message(FATAL_ERROR "Invalid ${kind} target for project ${name}: ${target}")
endif()

if(CMAKE_HOST_WIN32)
    set(projectPlatformRoot "${projectRoot}/Build/Windows")
else()
    set(projectPlatformRoot "$ENV{HOME}/PanguProjectBuild/${name}/${platform}")
endif()
set(projectConfigureArgs
    -G
    Ninja
    "-DCMAKE_C_COMPILER=$ENV{LLVM_ROOT}/bin/clang${compilerSuffix}"
    "-DCMAKE_CXX_COMPILER=$ENV{LLVM_ROOT}/bin/clang++${compilerSuffix}"
    ${toolchainArgs}
    "-DCMAKE_BUILD_TYPE=${config}"
    "-DPANGU_TARGET_KIND=${kind}"
    "-DPANGU_LINK_MODE=${linkMode}"
    "-DPANGU_ENGINE_SOURCE_DIR=${engine}"
    "-DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF"
    ${reconfigure}
)

execute_process(COMMAND "${tool}" config-root --platform-root "${projectPlatformRoot}" --kind "${kind}"
    --mode "${linkMode}" --config "${config}" OUTPUT_VARIABLE projectBuild OUTPUT_STRIP_TRAILING_WHITESPACE
    COMMAND_ERROR_IS_FATAL ANY)
_pangu_lock_build_root("${projectBuild}" Project)
pangu_claim_config_root(ROOT "${projectBuild}" ROLE Project SOURCE "${projectRoot}")
set(commonEntry "${CMAKE_CURRENT_LIST_DIR}/ProjectConsumer")
set(entry "${projectRoot}")
if(EXISTS "${projectBuild}/CMakeCache.txt")
    load_cache("${projectBuild}" READ_WITH_PREFIX existing_ CMAKE_HOME_DIRECTORY)
endif()
if(existing_CMAKE_HOME_DIRECTORY STREQUAL commonEntry OR NOT EXISTS "${entry}/CMakeLists.txt")
    set(entry "${commonEntry}")
endif()
_pangu_run_project_build("${CMAKE_COMMAND}" -S "${entry}" -B "${projectBuild}" ${projectConfigureArgs}
    "-DPANGU_ENGINE_BUILD_ROOT=${engineBuild}" "-DPANGU_PROJECT_MANIFEST=${manifest}")
_pangu_run_project_build("${CMAKE_COMMAND}" --build "${projectBuild}" --target "${target}" ${parallel})
