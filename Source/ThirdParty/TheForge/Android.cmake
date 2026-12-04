list(
    APPEND forgeSources
    ${forgeCompressionSources}
    Graphics/Vulkan/Vulkan_Cxx.cpp
    Graphics/Vulkan/VulkanRaytracing.c
    OS/Android/AndroidFileSystem.cpp
    OS/Android/AndroidLog.c
    OS/Android/AndroidThread.c
    OS/Android/AndroidTime.c
    Utilities/FileSystem/UnixFileSystem.c
)

option(PANGU_FORGE_USE_PREFAB_SWAPPY "Use the external AndroidX Swappy Prefab package" OFF)
set(forgeAgdk "${forgeCommon}/OS/ThirdParty/OpenSource/agdk")
if(PANGU_ENGINE_PRODUCER)
    include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/PanguAndroidSwappy.cmake")
    # 从真正的 Android Vulkan 翻译单元取得供应方头闭包，未参与编译的 GL 头和包元数据可不同。
    function(_pangu_swappy_vulkan_inputs headers output)
        _pangu_trace_android_swappy("${headers}" "${CMAKE_CURRENT_BINARY_DIR}" trace status)
        if(NOT status EQUAL 0)
            if(headers STREQUAL "${forgeAgdk}/include")
                message(FATAL_ERROR "Cannot trace bundled Vulkan Swappy dependencies: ${trace}")
            endif()
            set("${output}" "" PARENT_SCOPE)
            return()
        endif()
        string(REPLACE "\r" "" trace "${trace}")
        string(REPLACE "\n" ";" lines "${trace}")
        set(files)
        foreach(line IN LISTS lines)
            if(line MATCHES "^[.]+ (.+)$")
                file(TO_CMAKE_PATH "${CMAKE_MATCH_1}" path)
                cmake_path(NORMAL_PATH path)
                cmake_path(IS_PREFIX headers "${path}" NORMALIZE supplied)
                cmake_path(IS_PREFIX forgeCommon "${path}" NORMALIZE forgeHeader)
                if(forgeHeader OR supplied)
                    list(APPEND dependencies "${path}")
                endif()
                if(supplied)
                    cmake_path(RELATIVE_PATH path BASE_DIRECTORY "${headers}" OUTPUT_VARIABLE relative)
                    list(APPEND files "${relative}")
                endif()
            endif()
        endforeach()
        list(REMOVE_DUPLICATES dependencies)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${dependencies}
            "${forgeCommon}/Graphics/Vulkan/Vulkan.c" "${CMAKE_CURRENT_BINARY_DIR}/PanguForgeConfig.h"
            "${forgeVulkanConfig}")
        list(REMOVE_DUPLICATES files)
        list(SORT files)
        set(signature "")
        foreach(name IN LISTS files)
            file(SHA256 "${headers}/${name}" hash)
            string(APPEND signature "${name}=${hash}\n")
        endforeach()
        string(SHA256 digest "${signature}")
        if(NOT headers STREQUAL "${forgeAgdk}/include")
            foreach(name IN LISTS files)
                cmake_path(GET name PARENT_PATH directory)
                file(MAKE_DIRECTORY "${store}/Vulkan/${digest}/${directory}")
                file(COPY_FILE "${headers}/${name}" "${store}/Vulkan/${digest}/${name}" ONLY_IF_DIFFERENT)
            endforeach()
        endif()
        set("${output}" "${digest}" PARENT_SCOPE)
    endfunction()
    # 同一个 Vulkan 编译单元包含 Swappy 版本头。其余 Forge 对象及归档在来源间共享。
    function(_pangu_add_forge_vulkan target headers)
        _pangu_android_vulkan_inputs("${headers}" "${CMAKE_CURRENT_BINARY_DIR}" source includes options)
        add_library("${target}" STATIC EXCLUDE_FROM_ALL "${source}")
        target_include_directories("${target}" SYSTEM PRIVATE ${includes})
        target_compile_options("${target}" PRIVATE ${options})
        set_property(GLOBAL APPEND PROPERTY PANGU_ANDROID_SWAPPY_TARGETS "${target}")
    endfunction()
    _pangu_add_forge_vulkan(PanguForgeVulkan "${forgeAgdk}/include")
    set(store "${CMAKE_BINARY_DIR}/Swappy")
    set(bundledArchive "${forgeAgdk}/libs/arm64-v8a_cpp_static_Release/libswappy_static.a")
    file(SHA256 "${bundledArchive}" bundledArchiveHash)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${bundledArchive}")
    _pangu_swappy_vulkan_inputs("${forgeAgdk}/include" bundledHeaderKey)
    add_library(PanguForgeSwappy INTERFACE)
    target_link_libraries(PanguForgeSwappy INTERFACE PanguForgeVulkan
        "${forgeAgdk}/libs/arm64-v8a_cpp_static_Release/libswappy_static.a")
    set_property(GLOBAL APPEND PROPERTY PANGU_ANDROID_SWAPPY_TARGETS PanguForgeSwappy)
    file(GLOB profiles "${store}/Profiles/*.txt")
    foreach(record IN LISTS profiles)
        cmake_path(GET record STEM profile)
        file(STRINGS "${record}" inputs)
        list(GET inputs 0 headerHash)
        list(GET inputs 1 archiveHash)
        if(NOT DEFINED key_${headerHash})
            _pangu_swappy_vulkan_inputs("${store}/Headers/${headerHash}" key_${headerHash})
        endif()
        set(headerKey "${key_${headerHash}}")
        if(NOT headerKey OR NOT EXISTS "${store}/Archives/${archiveHash}/libswappy_static.a")
            # 早期版本在预处理前登记过候选；只导出仍可使用的来源，不触碰原文件。
            continue()
        endif()
        set(vulkan PanguForgeVulkan)
        if(NOT headerKey STREQUAL bundledHeaderKey)
            set(vulkan "PanguForgeVulkan_${headerKey}")
            if(NOT TARGET "${vulkan}")
                _pangu_add_forge_vulkan("${vulkan}" "${store}/Vulkan/${headerKey}")
            endif()
        endif()
        add_library("PanguForgeSwappy_${profile}" INTERFACE)
        target_link_libraries("PanguForgeSwappy_${profile}" INTERFACE "${vulkan}" "${store}/Archives/${archiveHash}/libswappy_static.a")
        set_property(GLOBAL APPEND PROPERTY PANGU_ANDROID_SWAPPY_TARGETS "PanguForgeSwappy_${profile}")
        if(headerKey STREQUAL bundledHeaderKey AND archiveHash STREQUAL bundledArchiveHash)
            set(renderer PanguRenderer)
        else()
            string(SHA256 linkKey "${headerKey}:${archiveHash}")
            set(renderer "PanguRenderer_${linkKey}")
            set_property(GLOBAL APPEND PROPERTY PANGU_ANDROID_SWAPPY_PROFILES "${linkKey}")
            set_property(GLOBAL PROPERTY "PANGU_ANDROID_SWAPPY_LINK_${linkKey}" "PanguForgeSwappy_${profile}")
        endif()
        set_property(TARGET "PanguForgeSwappy_${profile}" PROPERTY PANGU_ANDROID_RENDERER "${renderer}")
        set_property(TARGET "PanguForgeSwappy_${profile}" APPEND PROPERTY EXPORT_PROPERTIES PANGU_ANDROID_RENDERER)
    endforeach()
    # 普通链接取随附归档，备选 Renderer 用同一批对象并显式选择对应的链接输入。
    set(swappyLibrary "$<IF:$<BOOL:$<TARGET_PROPERTY:PANGU_ANDROID_SWAPPY_TARGET>>,$<TARGET_PROPERTY:PANGU_ANDROID_SWAPPY_TARGET>,PanguForgeSwappy>")
elseif(PANGU_FORGE_USE_PREFAB_SWAPPY)
    find_package(games-frame-pacing REQUIRED CONFIG)
    set(swappyLibrary games-frame-pacing::swappy_static)
else()
    target_include_directories(TheForge SYSTEM PRIVATE "${forgeAgdk}/include")
    set(swappyLibrary "${forgeAgdk}/libs/arm64-v8a_cpp_static_Release/libswappy_static.a")
endif()
if(NOT PANGU_ENGINE_PRODUCER)
    list(APPEND forgeSources Graphics/Vulkan/Vulkan.c)
endif()
target_sources(TheForge PRIVATE "${CMAKE_CURRENT_LIST_DIR}/AndroidSwappy.c")
# Forge 的 IOperatingSystem.h 直接包含 NDK 的 Glue 头。
target_include_directories(
    TheForge
    SYSTEM
    PUBLIC
        "${CMAKE_ANDROID_NDK}/sources/android/native_app_glue"
)
target_link_libraries(
    TheForge
    PRIVATE
        "${swappyLibrary}"
        android
        log
)
# Swappy 是预编译归档，通过最终的 Android 链接隐藏其符号。
target_link_options(TheForge INTERFACE "LINKER:--exclude-libs,libswappy_static.a")
