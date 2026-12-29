cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguInput requires Clang.")
endif()

pangu_module_library_type(moduleType)
add_library(PanguInput ${moduleType}
    Private/InputModule.cpp
    Public/MappingAsset.h
    Private/Content/MappingAssetLoader.cpp
    Private/ActionSet.cpp
    Private/InputSession.cpp
    Private/InputAssets.cpp
    Private/InputSystem.cpp
    Private/InputContext.cpp
    Private/InputLifecycle.cpp
    Private/TouchRouting.cpp
    Private/BindingEvaluation.cpp
    Private/MappingTransaction.cpp
    Private/Content/MappingCodec.cpp
    Private/Content/InputRecipe.cpp
    Private/Content/InputIndex.cpp
    Private/Content/BindingValidation.cpp
)
add_library(Pangu::Input ALIAS PanguInput)
pangu_configure_module(PanguInput EXPORT_MACRO PG_INPUT_API)
target_link_libraries(PanguInput PUBLIC Pangu::Module Pangu::EngineHost Pangu::Asset PRIVATE ThirdParty::NlohmannJson)
target_include_directories(PanguInput PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
pangu_export_module_query(
    TARGET PanguInput
    ID pg::input::kInputModuleId
    ID_HEADER InputModule.h
    QUERY pg::input::QueryInputModule
    HEADER InputModule.h
)
