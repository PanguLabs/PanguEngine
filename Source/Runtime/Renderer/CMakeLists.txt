cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguRenderer requires Clang; found '${CMAKE_CXX_COMPILER_ID}'.")
endif()

if(NOT TARGET ThirdParty::TheForge)
    message(FATAL_ERROR "PanguRenderer requires ThirdParty::TheForge.")
endif()

pangu_module_library_type(moduleType)
add_library(
    PanguRenderer
    ${moduleType}
    Private/RendererAccess.cpp
    Private/RendererModule.cpp
    Private/RendererSession.cpp
    Private/RenderSceneStore.cpp
    Private/SceneReplacement.cpp
    Private/SceneReplacement.h
    Private/SceneDrawData.cpp
    Public/SceneResourceSource.h
    Private/SceneResourceSource.cpp
    Private/SceneTransfers.cpp
    Private/SceneTransfers.h
    Private/Backends/ForgeSceneResources.cpp
    Private/Backends/ForgeVisibilityBuffer2.cpp
    Private/Backends/ForgeBackend.cpp
)
add_library(Pangu::Renderer ALIAS PanguRenderer)
pangu_configure_module(PanguRenderer EXPORT_MACRO PG_RENDERER_API)
target_include_directories(
    PanguRenderer
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/Public"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../Shaders/FSL"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../ThirdParty/TheForge"
)
target_link_libraries(
    PanguRenderer
    PUBLIC
        Pangu::Module
    PRIVATE
        Pangu::EngineHost
        ThirdParty::TheForge
)
if(WIN32)
    target_sources(PanguRenderer PRIVATE Private/Backends/ForgeOverlay.cpp Private/Backends/ForgeOverlayD3D12.cpp)
    target_compile_definitions(
        PanguRenderer
        PRIVATE
            NOMINMAX
            WIN32_LEAN_AND_MEAN
    )
elseif(LINUX)
    target_link_libraries(PanguRenderer PRIVATE ${CMAKE_DL_LIBS})
    target_sources(PanguRenderer PRIVATE Private/Backends/ForgeOverlay.cpp Private/Backends/ForgeOverlayVulkan.cpp)
elseif(APPLE)
    set_source_files_properties(
        Private/Backends/ForgeBackend.cpp
        Private/Backends/ForgeSceneResources.cpp
        Private/Backends/ForgeVisibilityBuffer2.cpp
        PROPERTIES
            LANGUAGE
                OBJCXX
    )
    target_compile_options(PanguRenderer PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
    set_target_properties(
        PanguRenderer
        PROPERTIES
            OBJCXX_STANDARD
                23
            OBJCXX_STANDARD_REQUIRED
                ON
            OBJCXX_EXTENSIONS
                OFF
            OBJCXX_VISIBILITY_PRESET
                hidden
    )
endif()
if(APPLE AND NOT IOS)
    target_sources(
        PanguRenderer
        PRIVATE
            Private/Backends/ForgeOverlay.cpp
            Private/Backends/ForgeOverlayMetal.mm
    )
    set_source_files_properties(
        Private/Backends/ForgeOverlay.cpp
        PROPERTIES
            LANGUAGE
                OBJCXX
    )
endif()
pangu_export_module_query(
    TARGET PanguRenderer
    ID pg::renderer::kRendererModuleId
    ID_HEADER RendererModule.h
    QUERY pg::renderer::QueryRendererModule
    HEADER RendererModule.h
)
if(ANDROID AND PANGU_ENGINE_PRODUCER AND moduleType STREQUAL "SHARED")
    get_property(profiles GLOBAL PROPERTY PANGU_ANDROID_SWAPPY_PROFILES)
    list(REMOVE_DUPLICATES profiles)
    foreach(profile IN LISTS profiles)
        set(renderer "PanguRenderer_${profile}")
        get_property(swappyTarget GLOBAL PROPERTY "PANGU_ANDROID_SWAPPY_LINK_${profile}")
        add_library("${renderer}" SHARED EXCLUDE_FROM_ALL "$<TARGET_OBJECTS:PanguRenderer>")
        set_target_properties("${renderer}" PROPERTIES OUTPUT_NAME PanguRenderer
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}/Swappy/${profile}"
            PANGU_ANDROID_SWAPPY_TARGET "${swappyTarget}")
        target_link_libraries("${renderer}" PRIVATE Pangu::Module Pangu::EngineHost ThirdParty::TheForge)
        set_property(GLOBAL APPEND PROPERTY PANGU_ANDROID_SWAPPY_TARGETS "${renderer}")
    endforeach()
endif()
