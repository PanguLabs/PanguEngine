include_guard(GLOBAL)

# 预览工具只由桌面宿主图提供。和 Stage 使用同一组平台名称及架构规范化规则。
function(pangu_attach_preview_tools frontend)
    get_property(configured TARGET "${frontend}" PROPERTY PANGU_PREVIEW_CONFIGURED)
    if(configured)
        return()
    endif()
    pangu_prepare_build_tool(tool "${CMAKE_BINARY_DIR}" ForgeAssetPipelineCmd)
    get_property(converter GLOBAL PROPERTY PANGU_FORGE_ASSET_PIPELINE_EXECUTABLE)
    get_property(assetTool GLOBAL PROPERTY PANGU_RENDER_ASSET_TOOL_EXECUTABLE)
    get_filename_component(engine "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." REALPATH)
    if(CMAKE_HOST_WIN32)
        set(hostRoot "${engine}/Build/Windows")
    elseif(CMAKE_HOST_APPLE)
        set(hostRoot "$ENV{HOME}/PanguEngineBuild/macOS")
    else()
        set(hostRoot "$ENV{HOME}/PanguEngineBuild/Linux")
    endif()
    set(architecture "${CMAKE_SYSTEM_PROCESSOR}")
    if(APPLE AND CMAKE_OSX_ARCHITECTURES)
        set(architecture "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    string(TOLOWER "${architecture}" architecture)
    if(architecture MATCHES "^(amd64|x86_64|x86-64)$")
        set(architecture x64)
    elseif(architecture MATCHES "^(aarch64|arm64-v8a)$")
        set(architecture arm64)
    endif()
    string(TOLOWER "${PANGU_TARGET_PLATFORM}-${architecture}-${CMAKE_BUILD_TYPE}-${PANGU_LINK_MODE}" target)
    if(NOT target MATCHES "^[a-z0-9_]+-[a-z0-9_]+-[a-z0-9_]+-[a-z0-9_]+$")
        message(FATAL_ERROR "Unsupported preview deployment target: ${target}")
    endif()
    target_compile_definitions("${frontend}" PRIVATE
        PG_PREVIEW_ENGINE="${engine}" PG_PREVIEW_ROOT="${hostRoot}" PG_PREVIEW_TOOL="${tool}"
        PG_PREVIEW_CONVERTER="${converter}" PG_PREVIEW_ASSET_TOOL="${assetTool}"
        PG_PREVIEW_PLATFORM="${PANGU_TARGET_PLATFORM}" PG_PREVIEW_ARCH="${architecture}"
        PG_PREVIEW_CONFIG="${CMAKE_BUILD_TYPE}" PG_PREVIEW_VARIANT="${PANGU_LINK_MODE}"
        PG_PREVIEW_TARGET="${target}")
    set_property(TARGET "${frontend}" PROPERTY PANGU_PREVIEW_CONFIGURED ON)
endfunction()

function(_pangu_build_tool_source_dir output)
    set(source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../BuildTools/PanguBuildTool")
    if(DEFINED PANGU_BUILD_TOOL_SOURCE_DIR)
        set(source "${PANGU_BUILD_TOOL_SOURCE_DIR}")
    endif()
    cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_SOURCE_DIR}" NORMALIZE)
    file(REAL_PATH "${source}" source)
    set("${output}" "${source}" PARENT_SCOPE)
endfunction()

function(_pangu_build_tool_directory graph output)
    get_filename_component(engine "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.." REALPATH)
    # 测试夹具可修改工具输入或重置整座构建树，继续拥有自己的工具缓存。
    if(DEFINED PANGU_BUILD_TOOL_SOURCE_DIR OR graph MATCHES "/Tests(/|$)" OR engine MATCHES "/Tests(/|$)")
        set(hostRoot "${graph}")
    elseif(CMAKE_HOST_WIN32)
        set(hostRoot "${engine}/Build/Windows")
    elseif(CMAKE_HOST_APPLE)
        set(hostRoot "$ENV{HOME}/PanguEngineBuild/macOS")
    else()
        set(hostRoot "$ENV{HOME}/PanguEngineBuild/Linux")
    endif()
    set("${output}" "${hostRoot}/BuildTools/PanguBuildTool" PARENT_SCOPE)
endfunction()

function(pangu_prepare_build_tool outputVariable)
    _pangu_build_tool_source_dir(source)
    if(
        NOT EXISTS
            "${source}/CMakeLists.txt"
        OR NOT EXISTS
            "${source}/Private/Main.cpp"
        OR NOT EXISTS
            "${source}/Private/BuildLayout.cpp"
    )
        message(FATAL_ERROR "PanguBuildTool source directory is not the expected tool project: ${source}")
    endif()
    get_property(existing GLOBAL PROPERTY PANGU_BUILD_TOOL_EXECUTABLE)
    get_property(existingSource GLOBAL PROPERTY PANGU_BUILD_TOOL_SOURCE)
    if(existing AND EXISTS "${existing}")
        if(NOT existingSource STREQUAL source)
            message(FATAL_ERROR "PanguBuildTool source directory must remain fixed within one build graph")
        endif()
        if(ARGC LESS 3)
            set("${outputVariable}" "${existing}" PARENT_SCOPE)
            return()
        endif()
    endif()

    if("$ENV{LLVM_ROOT}" STREQUAL "" OR NOT IS_DIRECTORY "$ENV{LLVM_ROOT}")
        message(FATAL_ERROR "PanguBuildTool host Clang 23 requires LLVM_ROOT on the build host")
    endif()
    if(CMAKE_HOST_WIN32)
        set(suffix ".exe")
    else()
        set(suffix "")
    endif()
    file(
        TO_CMAKE_PATH
        "$ENV{LLVM_ROOT}/bin/clang++${suffix}"
        hostCompiler
    )
    if(NOT EXISTS "${hostCompiler}")
        message(FATAL_ERROR "PanguBuildTool host Clang compiler missing: ${hostCompiler}")
    endif()

    if(ARGC GREATER 1)
        set(graph "${ARGV1}")
    else()
        set(graph "${CMAKE_BINARY_DIR}")
    endif()
    _pangu_build_tool_directory("${graph}" binary)
    file(MAKE_DIRECTORY "${binary}")
    file(LOCK "${binary}/Bootstrap.lock" GUARD FUNCTION TIMEOUT 300)
    # 同一 Unix 宿主上的其他 checkout 可能已认领默认缓存。
    if(EXISTS "${binary}/CMakeCache.txt" AND NOT binary STREQUAL "${graph}/BuildTools/PanguBuildTool")
        load_cache("${binary}" READ_WITH_PREFIX previous_ CMAKE_HOME_DIRECTORY)
        if(previous_CMAKE_HOME_DIRECTORY AND NOT previous_CMAKE_HOME_DIRECTORY STREQUAL source)
            string(SHA256 checkout "${source}")
            cmake_path(GET binary PARENT_PATH toolsRoot)
            set(binary "${toolsRoot}/Checkouts/${checkout}/PanguBuildTool")
            file(MAKE_DIRECTORY "${binary}")
            file(LOCK "${binary}/Bootstrap.lock" GUARD FUNCTION TIMEOUT 300)
        endif()
    endif()
    set(hostToolchainArgs)
    if(ARGV2 STREQUAL "ForgeAssetPipelineCmd")
        list(APPEND hostToolchainArgs -DPANGU_BUILD_FORGE_ASSET_PIPELINE=ON
            "-DCMAKE_C_COMPILER:FILEPATH=$ENV{LLVM_ROOT}/bin/clang${suffix}")
        if(CMAKE_HOST_APPLE)
            list(APPEND hostToolchainArgs "-DCMAKE_OBJCXX_COMPILER:FILEPATH=${hostCompiler}")
        endif()
    else()
        list(APPEND hostToolchainArgs -DPANGU_BUILD_FORGE_ASSET_PIPELINE=OFF)
    endif()
    if(PANGU_ANDROID_GRADLE_LAUNCHER)
        # SDK CMake 自带的 Ninja 1.12 不支持按 NUL 分隔且保留原始路径的 inputs 查询。
        find_program(hostNinja NAMES ninja PATHS ENV PATH NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH REQUIRED)
        list(APPEND hostToolchainArgs "-DCMAKE_MAKE_PROGRAM:FILEPATH=${hostNinja}")
    endif()
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        # 独立工具缓存由本函数拥有；清除旧 libstdc++ 初始化值，重用宿主原生策略。
        list(
            APPEND hostToolchainArgs
            "-DCMAKE_TOOLCHAIN_FILE:FILEPATH=${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Platform/Linux/Toolchain.cmake"
            -U
            CMAKE_CXX_FLAGS
            -U
            CMAKE_EXE_LINKER_FLAGS
        )
        if(DEFINED PANGU_LIBCXX_ROOT)
            list(APPEND hostToolchainArgs "-DPANGU_LIBCXX_ROOT:PATH=${PANGU_LIBCXX_ROOT}")
        endif()
    endif()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" -S "${source}" -B "${binary}" -G Ninja "-DCMAKE_CXX_COMPILER:FILEPATH=${hostCompiler}"
            "-DCMAKE_BUILD_TYPE:STRING=Release" "-DBUILD_TESTING:BOOL=OFF" "-DCMAKE_EXPORT_COMPILE_COMMANDS:BOOL=ON"
            ${hostToolchainArgs}
        RESULT_VARIABLE status
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "PanguBuildTool host configure failed (${status}):\n${output}\n${error}")
    endif()

    set(targets PanguBuildTool)
    if(ARGC GREATER 2)
        list(APPEND targets "${ARGV2}")
    endif()
    if(ARGV2 STREQUAL "ForgeAssetPipelineCmd")
        list(APPEND targets PanguRenderAssetTool)
    endif()
    execute_process(
        COMMAND
            "${CMAKE_COMMAND}" --build "${binary}" --target ${targets}
        RESULT_VARIABLE status
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
    )
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "PanguBuildTool host build failed (${status}):\n${output}\n${error}")
    endif()
    set(executable "${binary}/PanguBuildTool${suffix}")
    if(ARGV2 STREQUAL "ForgeAssetPipelineCmd")
        set(converter "${binary}/${ARGV2}${suffix}")
        set(assetTool "${binary}/PanguRenderAssetTool${suffix}")
        if(NOT EXISTS "${converter}" OR NOT EXISTS "${assetTool}")
            message(FATAL_ERROR "Render asset executables missing after host build: ${converter} / ${assetTool}")
        endif()
        set_property(GLOBAL PROPERTY PANGU_FORGE_ASSET_PIPELINE_EXECUTABLE "${converter}")
        set_property(GLOBAL PROPERTY PANGU_RENDER_ASSET_TOOL_EXECUTABLE "${assetTool}")
    elseif(ARGC GREATER 2)
        # launcher 按消费图发布；在共享缓存锁内取得与该二进制匹配的 Ninja 记录。
        set(localDir "${graph}/BuildTools/PanguBuildTool")
        file(MAKE_DIRECTORY "${localDir}/Launcher")
        if(NOT binary STREQUAL localDir)
            file(COPY_FILE "${binary}/${ARGV2}${suffix}" "${localDir}/${ARGV2}${suffix}" ONLY_IF_DIFFERENT)
        endif()
        load_cache("${binary}" READ_WITH_PREFIX host_ CMAKE_MAKE_PROGRAM)
        file(CONFIGURE OUTPUT "${localDir}/Launcher/NativeNinja.txt" CONTENT "@host_CMAKE_MAKE_PROGRAM@" @ONLY)
    endif()
    if(NOT EXISTS "${executable}")
        message(FATAL_ERROR "PanguBuildTool binary missing after host build: ${executable}")
    endif()
    message(STATUS "PanguBuildTool host ready: ${executable}")
    set_property(
        GLOBAL
        PROPERTY
            PANGU_BUILD_TOOL_EXECUTABLE
                "${executable}"
    )
    set_property(
        GLOBAL
        PROPERTY
            PANGU_BUILD_TOOL_SOURCE
                "${source}"
    )
    set("${outputVariable}" "${executable}" PARENT_SCOPE)
endfunction()
