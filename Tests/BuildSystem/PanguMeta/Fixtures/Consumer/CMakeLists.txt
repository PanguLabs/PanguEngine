cmake_minimum_required(VERSION 4.0)
project(MetaConsumer LANGUAGES CXX)
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    message(FATAL_ERROR "Meta fixture requires Clang")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/Platform/Common/BuildOptions.cmake")
include("${PANGU_ENGINE_SOURCE_DIR}/cmake/Platform/Common/Module.cmake")
set(PANGU_LINK_MODE Modular)
if(NO_TASK OR CATALOG_ONLY)
    set(PANGU_LINK_MODE Monolithic)
    add_library(Owner STATIC Owner.cpp)
else()
    add_library(Owner SHARED Owner.cpp)
endif()
pangu_initialize_link_mode()
add_subdirectory("${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Foundation" Foundation)
target_link_libraries(Owner PRIVATE PanguFoundation)
pangu_configure_module(Owner EXPORT_MACRO PG_META_OWNER_API)
set_property(
    TARGET
        Owner
    PROPERTY
        PANGU_SOURCE_OWNER
            project
)
target_include_directories(
    Owner
    PUBLIC
        Public
    PRIVATE
        "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Foundation/Public"
        "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Module/Public"
)
target_compile_options(
    Owner
    PRIVATE
        -Wall
        -Wextra
        -Werror
)
target_compile_definitions(Owner PRIVATE "FIXTURE_VALUE=${FIXTURE_VALUE}")
pangu_meta_module(TARGET Owner ID fixture::kModuleId ID_HEADER Identity.h QUERY fixture::Query HEADER Identity.h)
add_executable(
    Consumer
    Main.cpp
    Unrelated.cpp
)
add_library(Bridge STATIC Unrelated.cpp)
target_link_libraries(Consumer PRIVATE Bridge)
target_compile_options(
    Consumer
    PRIVATE
        -Wall
        -Wextra
        -Werror
)
target_include_directories(
    Consumer
    PRIVATE
        "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Foundation/Public"
        "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Module/Public"
)
if(NOT NO_INPUT)
    if(DUPLICATE_OWNER)
        pangu_meta_headers(TARGET Consumer ROOT Public VISIBILITY public EMIT check HEADERS Actor.h)
    endif()
    if(INVALID_INTERFACE_SCOPE)
        add_library(InvalidScope INTERFACE)
        pangu_meta_consume(TARGET InvalidScope MODULE Owner HEADERS Public/Actor.h EMIT description SCOPE PRIVATE)
    elseif(PRIVATE_CONSUME)
        pangu_meta_headers(TARGET Owner ROOT Private VISIBILITY private EMIT check HEADERS Hidden.h)
        pangu_meta_consume(TARGET Consumer MODULE Owner HEADERS Private/Hidden.h EMIT typed_access)
    elseif(UNKNOWN_CONSUME)
        pangu_meta_consume(TARGET Consumer MODULE Missing HEADERS Public/Actor.h EMIT typed_access)
    elseif(MISSING_CONSUME)
        pangu_meta_consume(TARGET Consumer MODULE Owner HEADERS Public/Identity.h EMIT typed_access)
    else()
        pangu_meta_consume(TARGET Bridge MODULE Owner HEADERS Public/Actor.h EMIT typed_access SCOPE PUBLIC)
        if(DESCRIPTION)
            pangu_meta_consume(TARGET Consumer MODULE Owner HEADERS Public/Actor.h EMIT description)
        endif()
    endif()
    # 消费在所有者登记前；只在整个图完成后解析与合并需求。
    pangu_meta_headers(TARGET Owner ROOT Public VISIBILITY public EMIT check HEADERS Actor.h)
    if(EXTRA_INPUTS)
        pangu_meta_headers(TARGET Owner ROOT Public VISIBILITY public EMIT description HEADERS "目录/描述.h")
        pangu_meta_headers(TARGET Owner ROOT Private VISIBILITY private EMIT check HEADERS Hidden.h)
    endif()
else()
    target_compile_definitions(Consumer PRIVATE NO_META=1)
endif()
if(IDENTITY_TEST AND DESCRIPTION AND NOT NO_INPUT)
    enable_testing()
    include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
    pangu_require_googletest(RTTI ON)
    add_executable(MetadataDefinitionUsesSharedIdentity IdentityConsumer.cpp)
    set_target_properties(
        MetadataDefinitionUsesSharedIdentity
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/Bin"
    )
    target_link_libraries(
        MetadataDefinitionUsesSharedIdentity
        PRIVATE
            Owner
            PanguFoundation
            ThirdParty::GoogleTestMain
    )
    target_include_directories(
        MetadataDefinitionUsesSharedIdentity
        PRIVATE
            Public
            "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Module/Public"
    )
    add_test(NAME MetadataDefinitionUsesSharedIdentity COMMAND MetadataDefinitionUsesSharedIdentity)
    set_tests_properties(
        MetadataDefinitionUsesSharedIdentity
        PROPERTIES
            TIMEOUT
                30
    )
endif()
if(NOT NO_TASK)
    pangu_meta_host_catalog(TARGET Consumer MODULES Owner)
endif()
file(
    GENERATE OUTPUT "${CMAKE_BINARY_DIR}/Registration.txt"
    CONTENT
        "sources=$<TARGET_PROPERTY:Owner,SOURCES>\ninputs=$<TARGET_PROPERTY:Owner,PANGU_META_INPUTS>\nlinks=$<TARGET_PROPERTY:Consumer,LINK_LIBRARIES>\nbridge_links=$<TARGET_PROPERTY:Bridge,LINK_LIBRARIES>\ndefs=$<TARGET_PROPERTY:Owner,COMPILE_DEFINITIONS>\n"
)
