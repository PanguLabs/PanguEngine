cmake_minimum_required(VERSION 4.0)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguPlatform.cmake")
pangu_module_library_type(moduleType)
add_library(
    X1Inspector
    ${moduleType}
    X1InspectorModule.cpp
)
pangu_configure_module(X1Inspector)
target_include_directories(X1Inspector PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(X1Inspector PUBLIC Pangu::Foundation)
pangu_export_module_query(
    TARGET X1Inspector
    ID pg::inspector::kModuleId
    ID_HEADER X1InspectorModule.h
    QUERY pg::inspector::QueryModule
    HEADER X1InspectorModule.h
)
