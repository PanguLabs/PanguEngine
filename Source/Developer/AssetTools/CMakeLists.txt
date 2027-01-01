cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguAssetTools requires host Clang.")
endif()

add_library(PanguAssetTools STATIC
    Private/AssetFileSystem.cpp Private/AssetIdentity.cpp Private/AssetPath.cpp Private/AssetScan.cpp
    Private/NativeAssets.cpp Private/ExternalAssets.cpp Private/AssetRegistry.cpp Private/AssetDomains.cpp
    Private/AssetGraphs.cpp Private/AssetDatabase.cpp Private/AssetCookPlan.cpp Private/AssetBuildTask.cpp Private/AssetCookSession.cpp
    Private/PublishedState.cpp Private/AuthorProject.cpp
)
target_include_directories(
    PanguAssetTools
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/Public"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/ECS/Public"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/Input/Public"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/Foundation/Public"
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/ECS/Private/Content"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/Input/Private/Content"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/ProjectHost/Deployment"
)
target_compile_features(PanguAssetTools PUBLIC cxx_std_23)
# 独立工具和桌面消费图沿用同一 C++ 方言，避免依赖父工程的扩展默认值。
set_target_properties(PanguAssetTools PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_compile_options(PanguAssetTools PRIVATE -fno-exceptions)
target_link_libraries(PanguAssetTools PRIVATE ThirdParty::NlohmannJson ThirdParty::TomlPlusPlus)
if(TARGET PanguSceneCookCore AND TARGET PanguInputCookCore)
    target_link_libraries(PanguAssetTools PRIVATE PanguSceneCookCore PanguInputCookCore)
elseif(PANGU_LINK_MODE STREQUAL "Monolithic")
    # 同一最终链接可直接消费 Runtime 静态库中的私有编解码实现。
    target_link_libraries(PanguAssetTools PRIVATE Pangu::ECS Pangu::Input PanguBuildOptions)
else()
    # Modular Runtime 不导出内部编解码符号。桌面编辑器在自己的链接单元编译这部分纯逻辑。
    set(runtimeSource "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime")
    target_sources(PanguAssetTools PRIVATE
        "${runtimeSource}/ECS/Private/Content/PrefabComposition.cpp"
        "${runtimeSource}/ECS/Private/Content/SceneDocumentCodec.cpp"
        "${runtimeSource}/Input/Private/Content/BindingValidation.cpp"
        "${runtimeSource}/Input/Private/Content/MappingCodec.cpp"
    )
    target_link_libraries(PanguAssetTools PRIVATE PanguBuildOptions)
    set_target_properties(PanguAssetTools PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )
endif()
if(WIN32)
    target_link_libraries(PanguAssetTools PRIVATE ntdll)
endif()
