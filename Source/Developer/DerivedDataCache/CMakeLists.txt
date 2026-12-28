cmake_minimum_required(VERSION 4.0)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "PanguDerivedDataCache requires host Clang.")
endif()

add_library(PanguDerivedDataCache STATIC
    Private/CacheCleanup.cpp
    Private/CacheLocks.cpp
    Private/DerivedDataCache.cpp
    Private/DerivedDataKey.cpp
    Private/RecordStore.cpp
    Private/Sha256.cpp
)
target_include_directories(PanguDerivedDataCache PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Public")
target_include_directories(PanguDerivedDataCache PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../Runtime/Foundation/Public")
target_compile_features(PanguDerivedDataCache PUBLIC cxx_std_23)
set_target_properties(PanguDerivedDataCache PROPERTIES
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)
target_compile_options(PanguDerivedDataCache PRIVATE -fno-exceptions)
