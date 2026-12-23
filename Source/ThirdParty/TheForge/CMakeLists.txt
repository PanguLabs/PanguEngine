cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "The Forge requires the preset's Clang C and C++ compilers.")
endif()

set(forgeRepo "${CMAKE_CURRENT_SOURCE_DIR}/Repo")
set(forgeCommon "${forgeRepo}/Common_3")
if(NOT EXISTS "${forgeCommon}/Application/Config.h")
    message(FATAL_ERROR "The Forge v1.63 is missing. Run git submodule update --init Source/ThirdParty/TheForge/Repo.")
endif()

include("PrepareForgeSources.cmake")
_pangu_prepare_forge_config("${CMAKE_CURRENT_BINARY_DIR}")

set(forgeSources
    Graphics/GraphicsConfig.cpp
    Resources/ResourceLoader/ResourceLoader.cpp
    Utilities/FileSystem/FileSystem.c
    Utilities/Log/Log.c
    Utilities/Math/StbDs.c
    Utilities/MemoryTracking/MemoryTracking.c
    Utilities/ThirdParty/OpenSource/bstrlib/bstrlib.c
    Utilities/Timer.c
)
set(forgeCompressionSources
    Utilities/ThirdParty/OpenSource/lz4/lz4.c
    Utilities/ThirdParty/OpenSource/zstd/common/entropy_common.c
    Utilities/ThirdParty/OpenSource/zstd/common/error_private.c
    Utilities/ThirdParty/OpenSource/zstd/common/fse_decompress.c
    Utilities/ThirdParty/OpenSource/zstd/common/xxhash.c
    Utilities/ThirdParty/OpenSource/zstd/common/zstd_common.c
    Utilities/ThirdParty/OpenSource/zstd/decompress/huf_decompress.c
    Utilities/ThirdParty/OpenSource/zstd/decompress/zstd_ddict.c
    Utilities/ThirdParty/OpenSource/zstd/decompress/zstd_decompress.c
    Utilities/ThirdParty/OpenSource/zstd/decompress/zstd_decompress_block.c
)

add_library(TheForge STATIC)
add_library(ThirdParty::TheForge ALIAS TheForge)
set_target_properties(
    TheForge
    PROPERTIES
        C_STANDARD
            17
        C_STANDARD_REQUIRED
            ON
        CXX_STANDARD
            17
        CXX_STANDARD_REQUIRED
            ON
        CXX_SCAN_FOR_MODULES
            OFF
        POSITION_INDEPENDENT_CODE
            ON
)
target_include_directories(
    TheForge
    SYSTEM
    PUBLIC
        "${forgeRepo}"
        "${CMAKE_CURRENT_BINARY_DIR}"
)
target_compile_definitions(TheForge PUBLIC EXTERNAL_CONFIG_FILEPATH="PanguForgeConfig.h")
target_compile_options(
    TheForge
    PRIVATE
        -ffunction-sections
        -fdata-sections
)

set(forgeVulkanConfig "${CMAKE_CURRENT_SOURCE_DIR}/PanguForgeVulkanConfig.h")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(forgeVulkanSource "${CMAKE_CURRENT_BINARY_DIR}/Vulkan.c")
    pangu_apply_third_party_patch(
        SOURCE_DIR "${forgeRepo}"
        RELATIVE_PATH Common_3/Graphics/Vulkan/Vulkan.c
        PATCH_FILE "${CMAKE_CURRENT_SOURCE_DIR}/Patch/0003-vulkan-present-result.patch"
        INPUT_SHA256 4e9a33c40b304beec6119f082e25443fd65891c28b0775cca9d61a097b23f5f1
        OUTPUT_SHA256 e80c267c81592a86eb62383e2420e4e84465fcdff6b6f53aecc2b92513a5927a
        OUTPUT_FILE "${forgeVulkanSource}"
    )
    set_source_files_properties(
        "${forgeVulkanSource}"
        PROPERTIES
            INCLUDE_DIRECTORIES
                "${forgeCommon}/Graphics/Vulkan"
    )
elseif(ANDROID AND NOT PANGU_ENGINE_PRODUCER)
    set(forgeVulkanSource "${forgeCommon}/Graphics/Vulkan/Vulkan.c")
endif()
if(forgeVulkanSource)
    set_property(
        SOURCE "${forgeVulkanSource}"
        APPEND PROPERTY COMPILE_OPTIONS -include "${forgeVulkanConfig}"
    )
    target_sources(TheForge PRIVATE "${forgeVulkanSource}")
endif()

if(WIN32)
    include(Windows.cmake)
elseif(APPLE)
    include(Apple.cmake)
elseif(ANDROID)
    include(Android.cmake)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include(Linux.cmake)
else()
    message(FATAL_ERROR "The Forge is unsupported for ${CMAKE_SYSTEM_NAME}.")
endif()

if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Renderer 私有链接此归档，避免 Forge 的原生入口进入 ELF 动态符号表。
    set_target_properties(
        TheForge
        PROPERTIES
            C_VISIBILITY_PRESET
                hidden
            CXX_VISIBILITY_PRESET
                hidden
            VISIBILITY_INLINES_HIDDEN
                ON
    )
endif()

list(TRANSFORM forgeSources PREPEND "${forgeCommon}/")
target_sources(TheForge PRIVATE ${forgeSources})
