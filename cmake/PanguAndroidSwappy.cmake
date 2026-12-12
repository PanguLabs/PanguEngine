include_guard(GLOBAL)

# 头闭包决定能否复用 Vulkan 对象。预处理和正式编译共用目标私有的包含顺序、宏和语言选项。
function(_pangu_android_vulkan_inputs headers forgeBinary outSource outIncludes outOptions)
    cmake_path(SET integration NORMALIZE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/ThirdParty/TheForge")
    set("${outSource}" "${integration}/Repo/Common_3/Graphics/Vulkan/Vulkan.c" PARENT_SCOPE)
    set("${outIncludes}" "${integration}/Repo" "${forgeBinary}" "${CMAKE_ANDROID_NDK}/sources/android/native_app_glue"
        "${headers}" PARENT_SCOPE)
    set("${outOptions}" -std=gnu17 -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections
        "-DEXTERNAL_CONFIG_FILEPATH=\"PanguForgeConfig.h\""
        -include "${integration}/PanguForgeVulkanConfig.h" PARENT_SCOPE)
endfunction()

function(_pangu_trace_android_swappy headers forgeBinary outTrace outStatus)
    _pangu_android_vulkan_inputs("${headers}" "${forgeBinary}" source includes options)
    set(includeArgs)
    foreach(directory IN LISTS includes)
        list(APPEND includeArgs -isystem "${directory}")
    endforeach()
    string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
    separate_arguments(flags NATIVE_COMMAND "${CMAKE_C_FLAGS} ${CMAKE_C_FLAGS_${config}}")
    execute_process(COMMAND "${CMAKE_C_COMPILER}" "--target=${CMAKE_C_COMPILER_TARGET}" "--sysroot=${CMAKE_SYSROOT}"
        ${includeArgs} ${flags} ${options} -E -H "${source}"
        OUTPUT_QUIET ERROR_VARIABLE trace RESULT_VARIABLE status)
    set("${outTrace}" "${trace}" PARENT_SCOPE)
    set("${outStatus}" "${status}" PARENT_SCOPE)
endfunction()

# 只有消费图解析 Prefab。内容寻址的副本由同一 Engine 锁发布，生产图可以独立再生成。
function(_pangu_import_android_swappy output)
    find_package(games-frame-pacing REQUIRED CONFIG)
    get_target_property(archive games-frame-pacing::swappy_static IMPORTED_LOCATION)
    get_target_property(headers games-frame-pacing::swappy_static INTERFACE_INCLUDE_DIRECTORIES)
    # 未验证的输入不能进入正式根的 Profiles 或内容目录。旧版遗留的坏描述不妨碍其他来源。
    # 消费侧冷配置可早于 producer 生成 Forge。在本图生成独立的 Forge 配置头。
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../Source/ThirdParty/TheForge/PrepareForgeSources.cmake")
    set(traceRoot "${CMAKE_CURRENT_BINARY_DIR}/Generated/SwappyTrace")
    _pangu_prepare_forge_config("${traceRoot}")
    _pangu_trace_android_swappy("${headers}" "${traceRoot}" trace status)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Cannot trace Vulkan Swappy dependencies in ${headers}: ${trace}")
    endif()
    execute_process(COMMAND "${CMAKE_AR}" t "${archive}" OUTPUT_VARIABLE members ERROR_VARIABLE error RESULT_VARIABLE status)
    file(READ "${archive}" archiveMagic LIMIT 8 HEX)
    if(NOT status EQUAL 0 OR members STREQUAL "" OR NOT archiveMagic STREQUAL "213c617263683e0a")
        message(FATAL_ERROR "Invalid Swappy native archive '${archive}': ${error}")
    endif()
    # 可重定位链接接受未定义的外部 API，同时让 NDK 检查每个成员的目标架构。薄归档不能独立复制。
    set(check "${CMAKE_BINARY_DIR}/CMakeFiles/PanguSwappyArchive.o")
    execute_process(COMMAND "${CMAKE_LINKER}" -m aarch64linux -r --fatal-warnings --allow-multiple-definition
        --whole-archive "${archive}" -o "${check}" ERROR_VARIABLE error RESULT_VARIABLE status)
    file(REMOVE "${check}")
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "Invalid arm64 Swappy native archive '${archive}': ${error}")
    endif()
    file(GLOB_RECURSE files CONFIGURE_DEPENDS RELATIVE "${headers}" "${headers}/*")
    set(signature "")
    foreach(name IN LISTS files)
        file(SHA256 "${headers}/${name}" hash)
        string(APPEND signature "${name}=${hash}\n")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${headers}/${name}")
    endforeach()
    file(SHA256 "${archive}" archiveHash)
    string(SHA256 headerHash "${signature}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${archive}")
    set(store "${PANGU_ENGINE_BUILD_ROOT}/Swappy")
    foreach(name IN LISTS files)
        cmake_path(GET name PARENT_PATH directory)
        file(MAKE_DIRECTORY "${store}/Headers/${headerHash}/${directory}")
        file(COPY_FILE "${headers}/${name}" "${store}/Headers/${headerHash}/${name}" ONLY_IF_DIFFERENT)
    endforeach()
    file(MAKE_DIRECTORY "${store}/Archives/${archiveHash}")
    file(COPY_FILE "${archive}" "${store}/Archives/${archiveHash}/libswappy_static.a" ONLY_IF_DIFFERENT)
    string(SHA256 profile "${headerHash}:${archiveHash}")
    file(CONFIGURE OUTPUT "${store}/Profiles/${profile}.txt" CONTENT "@headerHash@\n@archiveHash@\n" @ONLY)
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/Generated/AndroidSwappy.cmake"
        CONTENT "set(swappyPrefabArchive [==[@archive@]==])\nset(swappyPrefabHeaders [==[@headers@]==])\nset(swappyArchiveHash @archiveHash@)\nset(swappyProfile @profile@)\n" @ONLY)
    set("${output}" "${profile}" PARENT_SCOPE)
endfunction()

# AGP 的原生模型可跨 CMake 自重配复用；固定它打包的项目文件，复制边始终依赖实际生产物。
function(_pangu_stage_android_renderer)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
    get_target_property(source PanguRenderer "IMPORTED_LOCATION_${config}")
    set(directory "${CMAKE_BINARY_DIR}/AndroidRuntime")
    set(output "${directory}/libPanguRenderer.so")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${directory}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${source}" "${output}"
        DEPENDS "${source}" VERBATIM)
    add_custom_target(PanguAndroidRendererRuntime DEPENDS "${output}")
    add_dependencies(PanguRenderer PanguAndroidRendererRuntime)
    set_property(TARGET PanguRenderer PROPERTY "IMPORTED_LOCATION_${config}" "${output}")
endfunction()

function(_pangu_select_android_swappy profile)
    if(NOT TARGET "PanguForgeSwappy_${profile}")
        message(FATAL_ERROR "Producer did not publish the requested Swappy inputs: ${profile}")
    endif()
    if(PANGU_LINK_MODE STREQUAL "Monolithic")
        set_property(TARGET PanguForgeSwappy PROPERTY INTERFACE_LINK_LIBRARIES "PanguForgeSwappy_${profile}")
    else()
        string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
        get_target_property(renderer "PanguForgeSwappy_${profile}" PANGU_ANDROID_RENDERER)
        get_target_property(location "${renderer}" "IMPORTED_LOCATION_${config}")
        set_property(TARGET PanguRenderer PROPERTY "IMPORTED_LOCATION_${config}" "${location}")
    endif()
endfunction()
