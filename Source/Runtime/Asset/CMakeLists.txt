cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguAsset requires Clang.")
endif()

pangu_module_library_type(moduleType)
add_library(PanguAsset ${moduleType}
    Public/AssetBudget.h
    Public/AssetHandle.h
    Public/AssetLoadHandle.h
    Public/AssetManager.h
    Public/AssetUpdate.h
    Private/UpdateGroup.h
    Private/UpdateGroup.cpp
    Private/Retirement.h
    Private/Retirement.cpp
    Public/AssetRef.h
    Public/AssetLoader.h
    Public/CpuAssetLoader.h
    Private/AssetManager.cpp
    Private/AssetShutdown.cpp
    Private/SynchronousLoad.cpp
    Private/BatchLoad.cpp
    Private/LoadGraph.h
    Private/LoadGraph.cpp
    Private/LoadAttempt.h
    Private/LoadAttempt.cpp
    Private/RequestTable.h
    Private/RequestTable.cpp
    Private/BudgetLedger.h
    Private/BudgetLedger.cpp
    Private/Residency.h
    Private/Residency.cpp
    Private/Payload.h
    Private/Payload.cpp
    Private/RecordTable.h
    Private/RecordTable.cpp
    Private/LoaderRegistry.h
    Private/LoaderRegistry.cpp
    Private/AssetModule.cpp
    Private/AssetSource.cpp
    Private/BlockRead.h
    Private/BlockRead.cpp
    Private/IoDispatcher.h
    Private/IoDispatcher.cpp
    Private/IoQueue.h
    Private/IoQueue.cpp
)
add_library(Pangu::Asset ALIAS PanguAsset)
pangu_configure_module(PanguAsset EXPORT_MACRO PG_ASSET_API)
target_link_libraries(PanguAsset PUBLIC Pangu::Foundation Pangu::Module Pangu::Task)
target_include_directories(PanguAsset PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
pangu_export_module_query(
    TARGET PanguAsset
    ID pg::asset::kAssetModuleId
    ID_HEADER AssetModule.h
    QUERY pg::asset::QueryAssetModule
    HEADER AssetModule.h
)
