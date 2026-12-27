cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "ForgeAssetPipelineCmd requires the native host Clang toolchain")
endif()
set(common "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/ThirdParty/TheForge/Repo/Common_3")
set(forgeDirectory "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/ThirdParty/TheForge")
include("${forgeDirectory}/../ApplyPatch.cmake")
pangu_apply_third_party_patch(
    SOURCE_DIR "${forgeDirectory}/Repo"
    RELATIVE_PATH Common_3/Application/Config.h
    PATCH_FILE "${forgeDirectory}/Patch/0001-application-config.patch"
    INPUT_SHA256 79309c1a024ea1fb54d056ad5f392fe25ae61adb2e997d801a8f48deb6f9e1a0
    OUTPUT_SHA256 cfc00817f62a03d568edc01eb901ef11fc4103aab7f7fddd638abadbf8ac847d
    OUTPUT_FILE "${CMAKE_CURRENT_BINARY_DIR}/PanguForgeConfig.h"
)
set(patchedPipeline "${CMAKE_CURRENT_BINARY_DIR}/AssetPipeline.cpp")
pangu_apply_third_party_patch(
    SOURCE_DIR "${forgeDirectory}/Repo"
    RELATIVE_PATH Common_3/Tools/AssetPipeline/src/AssetPipeline.cpp
    PATCH_FILE "${forgeDirectory}/Patch/0004-asset-pipeline-deterministic-geometry.patch"
    INPUT_SHA256 6f67c396fa595e8f3b46a0d66d4d48e14fc3845d53f927a208a38e123f546d49
    OUTPUT_SHA256 f602f8b7d8c5a2ce3e53c898cd32efeecfda835f4881f10812be02c039d9efc6
    OUTPUT_FILE "${patchedPipeline}"
)
# 构建树副本中的相对包含仍以原始源码目录为基准。
set_source_files_properties("${patchedPipeline}" PROPERTIES INCLUDE_DIRECTORIES "${common}/Tools/AssetPipeline/src")
set(compressor "${common}/Tools/ThirdParty/OpenSource/ISPCTextureCompressor")
set(ozz "${common}/Resources/AnimationSystem/ThirdParty/OpenSource/ozz-animation")
set(sources
    Tools/BunyArchive/Buny.c
    Resources/AnimationSystem/ThirdParty/OpenSource/TressFX/TressFXAsset.cpp
    Utilities/FileSystem/FileSystem.c
    Utilities/FileSystem/ToolFileSystem.c
    Utilities/Log/Log.c
    Utilities/Math/Algorithms.c
    Utilities/Math/StbDs.c
    Utilities/MemoryTracking/MemoryTracking.c
    Utilities/ThirdParty/OpenSource/bstrlib/bstrlib.c
    Utilities/ThirdParty/OpenSource/lz4/lz4.c
    Utilities/ThirdParty/OpenSource/lz4/lz4hc.c
    Utilities/Timer.c
    Utilities/Threading/ThreadSystem.c
)
set(meshUnits
    allocator
    clusterizer
    indexgenerator
    overdrawoptimizer
    vcacheoptimizer
    vfetchoptimizer
)
if(WIN32 OR APPLE)
    list(
        APPEND meshUnits
        indexcodec
        overdrawanalyzer
        simplifier
        spatialorder
        stripifier
        vcacheanalyzer
        vertexcodec
        vertexfilter
        vfetchanalyzer
    )
endif()
foreach(unit IN LISTS meshUnits)
    list(APPEND sources "Tools/ThirdParty/OpenSource/meshoptimizer/src/${unit}.cpp")
endforeach()
if(WIN32)
    set(ispc "${compressor}/ISPC/win/ispc.exe")
    list(
        APPEND sources
        OS/Windows/WindowsFileSystem.cpp
        OS/Windows/WindowsToolsFileSystem.cpp
        OS/Windows/WindowsLog.c
        OS/Windows/WindowsThread.c
        OS/Windows/WindowsTime.c
    )
    set(libraries winmm)
elseif(APPLE)
    enable_language(OBJCXX)
    if(NOT CMAKE_OBJCXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "ForgeAssetPipelineCmd requires native host Objective-C++ Clang")
    endif()
    set(ispc "${compressor}/ISPC/osx/ispc")
    list(
        APPEND sources
        OS/Darwin/CocoaFileSystem.mm
        OS/Darwin/CocoaToolsFileSystem.mm
        OS/Darwin/DarwinLog.c
        OS/Darwin/DarwinThread.c
        Utilities/FileSystem/UnixFileSystem.c
    )
    set(libraries
        "-framework Foundation"
        "-framework AppKit"
        "-framework Metal"
        "-framework IOKit"
    )
else()
    set(ispc "${compressor}/ISPC/linux/ispc")
    list(
        APPEND sources
        OS/Linux/LinuxFileSystem.c
        OS/Linux/LinuxToolsFileSystem.c
        OS/Linux/LinuxLog.c
        OS/Linux/LinuxThread.c
        OS/Linux/LinuxTime.c
        Utilities/FileSystem/UnixFileSystem.c
    )
    set(libraries
        pthread
        m
        ${CMAKE_DL_LIBS}
    )
endif()
list(TRANSFORM sources PREPEND "${common}/")
list(
    APPEND sources
    "${patchedPipeline}"
    "${common}/Tools/AssetPipeline/src/AssetPipeline_Textures.cpp"
)
set(commandSource "${common}/Tools/AssetPipeline/src/AssetPipelineCmd.cpp")
# 固定子模块中的 Ozz 与 zstd 源目录各自只包含对应库的实现单元。
file(
    GLOB_RECURSE ozzSources
    "${ozz}/src/animation/*.cc"
    "${ozz}/src/base/*.cc"
)
file(
    GLOB compressionSources
    "${common}/Utilities/ThirdParty/OpenSource/zstd/common/*.c"
    "${common}/Utilities/ThirdParty/OpenSource/zstd/compress/*.c"
    "${common}/Utilities/ThirdParty/OpenSource/zstd/decompress/*.c"
)
set(ispcArch x86-64)
set(ispcTarget sse2-i32x4)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
    set(ispcArch aarch64)
    set(ispcTarget neon-i32x4)
endif()
if(UNIX)
    set(ispcOptions --pic)
endif()
foreach(kernel IN ITEMS kernel kernel_astc)
    set(object "${CMAKE_CURRENT_BINARY_DIR}/${kernel}_ispc${CMAKE_C_OUTPUT_EXTENSION}")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/${kernel}_ispc.h")
    add_custom_command(
        OUTPUT
            "${object}"
            "${header}"
        COMMAND
            "${ispc}" -O2 "${compressor}/ispc_texcomp/${kernel}.ispc" -o "${object}" -h "${header}" "--arch=${ispcArch}"
            "--target=${ispcTarget}" --opt=fast-math ${ispcOptions}
        DEPENDS
            "${ispc}"
            "${compressor}/ispc_texcomp/${kernel}.ispc"
        VERBATIM
    )
    list(
        APPEND sources
        "${object}"
        "${header}"
    )
endforeach()
# 两个宿主工具使用同一份上游 cgltf 头文件，共用 Forge 的文件系统与分配器。
add_library(
    ForgeAssetPipeline
    STATIC
    ${sources}
    ${ozzSources}
    ${compressionSources}
    "${compressor}/ispc_texcomp/ispc_texcomp.cpp"
    "${compressor}/ispc_texcomp/ispc_texcomp_astc.cpp"
)
add_executable(ForgeAssetPipelineCmd "${commandSource}")
add_executable(PanguRenderAssetTool Private/Main.cpp Private/GeometryOutput.cpp Private/RenderAssetInputs.cpp Private/RenderAssetUri.cpp)
set_target_properties(
    ForgeAssetPipeline ForgeAssetPipelineCmd
    PROPERTIES
        CXX_STANDARD
            17
        C_STANDARD
            17
        CXX_SCAN_FOR_MODULES
            OFF
)
set_target_properties(ForgeAssetPipelineCmd PanguRenderAssetTool PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(
    ForgeAssetPipeline
    PRIVATE
        "${ozz}/include"
        "${ozz}/src"
)
target_include_directories(ForgeAssetPipeline SYSTEM PUBLIC "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(PanguRenderAssetTool PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../PanguBuildTool/Private"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../Source/Runtime/Foundation/Public")
target_include_directories(
    PanguRenderAssetTool SYSTEM PRIVATE
    "${common}/Graphics/Interfaces"
    "${common}/Resources/ResourceLoader/Interfaces"
    "${common}/Resources/ResourceLoader/ThirdParty/OpenSource/cgltf"
    "${common}/Utilities/Interfaces"
    "${common}/Utilities/ThirdParty/OpenSource/Nothings"
)
target_compile_definitions(
    ForgeAssetPipeline
    PUBLIC
        TOOLS_FILESYSTEM
        EXTERNAL_CONFIG_FILEPATH="PanguForgeConfig.h"
    PRIVATE
        ZSTD_DISABLE_ASM
)
foreach(vendorTarget IN ITEMS ForgeAssetPipeline ForgeAssetPipelineCmd)
    target_compile_options("${vendorTarget}" PRIVATE -w -ffunction-sections -fdata-sections)
    if(ispcArch STREQUAL "x86-64")
        target_compile_options("${vendorTarget}" PRIVATE -mavx2 -mbmi2)
    endif()
endforeach()
target_compile_options(PanguRenderAssetTool PRIVATE -fno-exceptions)
if(WIN32)
    target_compile_definitions(
        ForgeAssetPipeline
        PUBLIC
            UNICODE
            _UNICODE
            _CRT_SECURE_NO_WARNINGS
    )
    target_link_options(
        ForgeAssetPipelineCmd
        PRIVATE
            "LINKER:/manifestinput:${CMAKE_CURRENT_SOURCE_DIR}/Windows.manifest"
    )
    set_property(
        TARGET
            ForgeAssetPipelineCmd
        APPEND
        PROPERTY
            LINK_DEPENDS
                "${CMAKE_CURRENT_SOURCE_DIR}/Windows.manifest"
    )
elseif(APPLE)
    # GeometryOutput 直接包含 Forge 的 Metal 接口，需按 Objective-C++23 解析。
    set_source_files_properties(Private/GeometryOutput.cpp PROPERTIES LANGUAGE OBJCXX)
    set_target_properties(PanguRenderAssetTool PROPERTIES OBJCXX_STANDARD 23 OBJCXX_STANDARD_REQUIRED ON)
    target_sources(ForgeAssetPipeline PRIVATE MacClock.cpp)
    target_include_directories(ForgeAssetPipeline SYSTEM PUBLIC "${common}")
    foreach(source IN LISTS sources ozzSources commandSource)
        if(source MATCHES "[.](cc|cpp)$")
            set_source_files_properties(
                "${source}"
                PROPERTIES
                    LANGUAGE
                        OBJCXX
            )
        endif()
    endforeach()
    foreach(vendorTarget IN ITEMS ForgeAssetPipeline ForgeAssetPipelineCmd)
        target_compile_options("${vendorTarget}" PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    endforeach()
    target_link_options(ForgeAssetPipeline INTERFACE -Wl,-dead_strip)
else()
    target_link_options(ForgeAssetPipeline INTERFACE -Wl,--gc-sections)
endif()
target_link_libraries(ForgeAssetPipeline PRIVATE ${libraries})
target_link_libraries(ForgeAssetPipelineCmd PRIVATE ForgeAssetPipeline)
target_link_libraries(PanguRenderAssetTool PRIVATE ForgeAssetPipeline ThirdParty::NlohmannJson)
