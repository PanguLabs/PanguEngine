cmake_minimum_required(VERSION 4.0)
get_filename_component(engine "${CMAKE_CURRENT_LIST_DIR}/.." REALPATH)
if(NOT config MATCHES "^(Debug|Release)$" OR NOT kind MATCHES "^(Editor|Game)$")
    message(FATAL_ERROR "Desktop project builds require Editor or Game, and Debug or Release")
endif()
if(NOT linkMode MATCHES "^(Modular|Monolithic)$" OR (kind STREQUAL "Editor" AND NOT linkMode STREQUAL "Modular"))
    message(FATAL_ERROR "Desktop project builds support Editor Modular, Game Modular and Game Monolithic")
endif()
if(CMAKE_HOST_WIN32)
    set(preset windows)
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
    string(TOLOWER "${platform}" preset)
    set(platformRoot "$ENV{HOME}/PanguEngineBuild/${platform}")
    set(toolchainArgs "-DCMAKE_TOOLCHAIN_FILE=${engine}/cmake/Platform/${platform}/Toolchain.cmake")
endif()
string(TOLOWER "${kind}" kindKey)
string(TOUPPER "${kind}" kindUpper)
if(kind STREQUAL "Game")
    string(TOLOWER "${linkMode}" modeKey)
    string(APPEND preset "-game-${modeKey}")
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
if(parent STREQUAL nativeProjects)
    set(nativeProject ON)
else()
    set(nativeProject OFF)
    include("${CMAKE_CURRENT_LIST_DIR}/PanguEngineRevision.cmake")
    set(PANGU_ENGINE_ALLOW_LOCAL_OVERRIDE OFF)
    pangu_validate_project_lock("${engine}" "${manifest}")
endif()
set(engineBuild "${platformRoot}/${kind}/${linkMode}/${config}/Native")
set(externalMonolithic OFF)
set(toolBuild "${engineBuild}")
set(buildLock "${engineBuild}/.${kindKey}-build.lock")
if(NOT nativeProject AND linkMode STREQUAL "Monolithic")
    set(externalMonolithic ON)
    if(NOT EXISTS "${projectRoot}/CMakeLists.txt")
        message(FATAL_ERROR "External Game Monolithic project requires a top-level CMakeLists.txt: ${projectRoot}")
    endif()
    # 外部单体图只从平台工具缓存取项目名称，随后用自己的构建图。
    set(toolBuild "${platformRoot}")
    set(buildLock "${platformRoot}/.project-build-tool.lock")
endif()
file(MAKE_DIRECTORY "${toolBuild}")
file(LOCK "${buildLock}" GUARD PROCESS)
if(NOT externalMonolithic AND EXISTS "${engineBuild}/CMakeCache.txt")
    load_cache(
        "${engineBuild}"
        READ_WITH_PREFIX prior_
        CMAKE_HOME_DIRECTORY
        CMAKE_BUILD_TYPE
        CMAKE_GENERATOR
        PANGU_LINK_MODE
        PANGU_TARGET_KIND
        PANGU_CONFIGURED_ENGINE_GRAPH
        PANGU_ENGINE_BUILD_ROOT
        CMAKE_C_COMPILER
        CMAKE_CXX_COMPILER
        CMAKE_CACHE_MAJOR_VERSION
        CMAKE_CACHE_MINOR_VERSION
        CMAKE_CACHE_PATCH_VERSION
        PANGU_LIBCXX_ROOT
    )
    if(NOT CMAKE_HOST_WIN32 AND (NOT prior_CMAKE_C_COMPILER OR NOT prior_CMAKE_CXX_COMPILER))
        # Linux 和 macOS 的 toolchain 以普通变量指定编译器。
        set(compilerMetadata
            "${engineBuild}/CMakeFiles/${prior_CMAKE_CACHE_MAJOR_VERSION}.${prior_CMAKE_CACHE_MINOR_VERSION}.${prior_CMAKE_CACHE_PATCH_VERSION}"
        )
        include("${compilerMetadata}/CMakeCCompiler.cmake" OPTIONAL)
        include("${compilerMetadata}/CMakeCXXCompiler.cmake" OPTIONAL)
        set(prior_CMAKE_C_COMPILER "${CMAKE_C_COMPILER}")
        set(prior_CMAKE_CXX_COMPILER "${CMAKE_CXX_COMPILER}")
    endif()
    if(prior_PANGU_LIBCXX_ROOT)
        set(PANGU_LIBCXX_ROOT "${prior_PANGU_LIBCXX_ROOT}")
        list(APPEND toolchainArgs "-DPANGU_LIBCXX_ROOT=${PANGU_LIBCXX_ROOT}")
    endif()
    file(REAL_PATH "$ENV{LLVM_ROOT}/bin/clang${compilerSuffix}" cCompiler)
    file(REAL_PATH "${prior_CMAKE_C_COMPILER}" priorCCompiler)
    file(REAL_PATH "$ENV{LLVM_ROOT}/bin/clang++${compilerSuffix}" compiler)
    file(REAL_PATH "${prior_CMAKE_CXX_COMPILER}" priorCompiler)
    if(
        NOT prior_CMAKE_HOME_DIRECTORY
            STREQUAL
            engine
        OR NOT prior_CMAKE_BUILD_TYPE
            STREQUAL
            config
        OR NOT prior_PANGU_TARGET_KIND
            STREQUAL
            kind
        OR NOT prior_PANGU_LINK_MODE
            STREQUAL
            linkMode
        OR NOT prior_CMAKE_GENERATOR
            STREQUAL
            "Ninja"
        OR NOT prior_PANGU_CONFIGURED_ENGINE_GRAPH
            STREQUAL
            "Native"
        OR NOT prior_PANGU_ENGINE_BUILD_ROOT
            STREQUAL
            engineBuild
        OR NOT priorCompiler
            STREQUAL
            compiler
        OR NOT priorCCompiler
            STREQUAL
            cCompiler
    )
        message(FATAL_ERROR "Incompatible shared ${kind} build tree: ${engineBuild}")
    endif()
endif()
function(_pangu_run_project_build)
    execute_process(COMMAND ${ARGV} WORKING_DIRECTORY "${engine}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

function(_pangu_check_plugin_inputs name artifacts)
    foreach(path IN LISTS artifacts)
        cmake_path(NORMAL_PATH path)
        if(CMAKE_HOST_WIN32)
            string(TOLOWER "${path}" path)
        endif()
        if(path IN_LIST projectInputs)
            list(APPEND neededPlugins "${name}")
            set(neededPlugins "${neededPlugins}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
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
pangu_prepare_build_tool(tool "${toolBuild}")
execute_process(
    COMMAND
        "${tool}" projects --engine-root "${engine}" --project "${manifest}"
    OUTPUT_VARIABLE projects
    COMMAND_ERROR_IS_FATAL ANY
)
if(externalMonolithic)
    file(LOCK "${buildLock}" RELEASE)
endif()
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

if(NOT nativeProject)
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
endif()

if(linkMode STREQUAL "Monolithic")
    if(nativeProject)
        set(buildDir "${engineBuild}")
        _pangu_run_project_build(
            "${CMAKE_COMMAND}"
            --preset
            "${preset}"
            -B
            "${buildDir}"
            "-DCMAKE_BUILD_TYPE=${config}"
            ${reconfigure}
        )
    else()
        set(buildDir "${projectPlatformRoot}/Game/Monolithic/${config}")
        file(MAKE_DIRECTORY "${buildDir}")
        file(LOCK "${buildDir}/.game-build.lock" GUARD PROCESS)
        _pangu_run_project_build(
            "${CMAKE_COMMAND}"
            -S
            "${projectRoot}"
            -B
            "${buildDir}"
            ${projectConfigureArgs}
            -DBUILD_TESTING=OFF
        )
    endif()
    _pangu_run_project_build(
        "${CMAKE_COMMAND}"
        --build
        "${buildDir}"
        --target
        "${target}"
        ${parallel}
    )
    return()
endif()

# 只有所选项目请求的引擎插件由生产图编译。项目插件留给项目图。
execute_process(
    COMMAND
        "${tool}" discover --engine-root "${engine}"
    OUTPUT_VARIABLE catalog
    COMMAND_ERROR_IS_FATAL ANY
)
string(JSON count LENGTH "${catalog}" plugins)
set(engineIds)
while(count GREATER 0)
    math(EXPR count "${count}-1")
    string(
        JSON id
        GET "${catalog}"
        plugins
        ${count}
        id
    )
    list(APPEND engineIds "${id}")
endwhile()
string(
    JSON count
    LENGTH "${projects}"
    0
    plugins
    ${kindKey}
)
set(requested)
set(requestedModules)
while(count GREATER 0)
    math(EXPR count "${count}-1")
    string(
        JSON id
        GET "${projects}"
        0
        plugins
        ${kindKey}
        ${count}
        id
    )
    if(id IN_LIST engineIds)
        list(APPEND requested "${id}")
        string(
            JSON moduleCount
            LENGTH "${projects}"
            0
            plugins
            ${kindKey}
            ${count}
            modules
        )
        while(moduleCount GREATER 0)
            math(EXPR moduleCount "${moduleCount}-1")
            string(
                JSON module
                GET "${projects}"
                0
                plugins
                ${kindKey}
                ${count}
                modules
                ${moduleCount}
            )
            list(APPEND requestedModules "${id}/${module}")
        endwhile()
    endif()
endwhile()
execute_process(
    COMMAND
        "${CMAKE_COMMAND}" --preset "${preset}" -B "${engineBuild}" "-DCMAKE_BUILD_TYPE=${config}"
        "-DPANGU_EXPORT_SHARED_${kindUpper}=ON" "-DPANGU_SHARED_${kindUpper}_PLUGINS=${requested}"
        "-DPANGU_SHARED_${kindUpper}_MODULES=${requestedModules}" ${reconfigure}
    WORKING_DIRECTORY "${engine}"
    COMMAND_ERROR_IS_FATAL ANY
)
if(nativeProject)
    _pangu_run_project_build(
        "${CMAKE_COMMAND}"
        --build
        "${engineBuild}"
        --target
        "PanguShared${kind}"
        "${target}"
        ${parallel}
    )
else()
    _pangu_run_project_build(
        "${CMAKE_COMMAND}"
        --build
        "${engineBuild}"
        --target
        "PanguShared${kind}"
        ${parallel}
    )
    set(projectBuild "${projectPlatformRoot}/${kind}/Modular/${config}/Native")
    file(MAKE_DIRECTORY "${projectBuild}")
    file(LOCK "${projectBuild}/.${kindKey}-build.lock" GUARD PROCESS)
    _pangu_run_project_build(
        "${CMAKE_COMMAND}"
        -S
        "${CMAKE_CURRENT_LIST_DIR}/Shared${kind}Project"
        -B
        "${projectBuild}"
        ${projectConfigureArgs}
        "-DPANGU_ENGINE_BUILD_ROOT=${engineBuild}"
        "-DPANGU_PROJECT_MANIFEST=${manifest}"
    )
    # 通过项目实际目标的 Ninja 输入识别直接或间接链接的引擎插件辅助库。
    # 普通库可以由 modules=[] 的接口插件提供，仍由引擎图负责刷新。
    set(pluginMap "${engineBuild}/Generated/Shared${kind}/PluginInputs.cmake")
    file(SIZE "${pluginMap}" pluginMapSize)
    if(pluginMapSize GREATER 0)
        load_cache("${projectBuild}" READ_WITH_PREFIX project_ CMAKE_MAKE_PROGRAM)
        execute_process(
            COMMAND
                "${project_CMAKE_MAKE_PROGRAM}" -t inputs -E "${target}"
            WORKING_DIRECTORY "${projectBuild}"
            OUTPUT_VARIABLE inputs
            COMMAND_ERROR_IS_FATAL ANY
        )
        string(STRIP "${inputs}" inputs)
        string(
            REPLACE "\n"
            ";"
            inputs
            "${inputs}"
        )
        set(projectInputs)
        foreach(path IN LISTS inputs)
            string(STRIP "${path}" path)
            cmake_path(ABSOLUTE_PATH path BASE_DIRECTORY "${projectBuild}" NORMALIZE)
            if(CMAKE_HOST_WIN32)
                string(TOLOWER "${path}" path)
            endif()
            list(APPEND projectInputs "${path}")
        endforeach()
        set(neededPlugins)
        include("${pluginMap}")
        if(neededPlugins)
            _pangu_run_project_build(
                "${CMAKE_COMMAND}"
                --build
                "${engineBuild}"
                --target
                ${neededPlugins}
                ${parallel}
            )
        endif()
    endif()
    _pangu_run_project_build(
        "${CMAKE_COMMAND}"
        --build
        "${projectBuild}"
        --target
        "${target}"
        ${parallel}
    )
endif()
