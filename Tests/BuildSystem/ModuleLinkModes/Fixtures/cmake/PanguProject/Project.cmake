set(fixtureSource "${PANGU_PROJECT_OWNER_SOURCE}")
if(EXPECT_MODE STREQUAL "Modular")
    set(expectedType SHARED_LIBRARY)
else()
    set(expectedType STATIC_LIBRARY)
endif()
foreach(module IN ITEMS Foundation Module EngineHost)
    get_target_property(actualType "Pangu::${module}" TYPE)
    if(NOT actualType STREQUAL expectedType)
        message(FATAL_ERROR "Expected ${EXPECT_MODE} ${module} ${expectedType}, got ${actualType}")
    endif()
endforeach()
if(FIXTURE_CHANGE_MODE)
    set(PANGU_LINK_MODE Monolithic)
    pangu_initialize_link_mode()
endif()
if(FIXTURE_WRONG_TYPE)
    add_library(
        WrongModule
        ${FIXTURE_WRONG_TYPE}
        "${fixtureSource}/ThirdParty.cpp"
    )
    pangu_configure_module(WrongModule EXPORT_MACRO PG_WRONG_API)
endif()
add_library(ThirdParty STATIC "${fixtureSource}/ThirdParty.cpp")
get_target_property(thirdPartyType ThirdParty TYPE)
if(NOT thirdPartyType STREQUAL "STATIC_LIBRARY")
    message(FATAL_ERROR "ThirdParty changed type")
endif()
foreach(name IN ITEMS First Second)
    pangu_module_library_type(moduleType)
    add_library(
        PanguCatalog${name}
        ${moduleType}
        "${PANGU_SOURCE_ROOT}/Tests/Module/Fixtures/${name}.cpp"
    )
    string(TOUPPER "${name}" upperName)
    pangu_configure_module(PanguCatalog${name} EXPORT_MACRO "PG_CATALOG_${upperName}_API")
    target_link_libraries(PanguCatalog${name} PUBLIC PanguModule)
    target_include_directories(PanguCatalog${name} PRIVATE "${PANGU_SOURCE_ROOT}/Tests/Module/Fixtures")
    pangu_export_module_query(
        TARGET PanguCatalog${name}
        ID "pg::module::fixture::k${name}Id"
        ID_HEADER FixtureModules.h
        QUERY "pg::module::fixture::Query${name}"
        HEADER FixtureModules.h
    )
    get_target_property(moduleSources PanguCatalog${name} SOURCES)
    if(EXPECT_MODE STREQUAL "Monolithic" AND moduleSources MATCHES "ModuleQuery.cpp")
        message(FATAL_ERROR "STATIC Module must not compile the fixed native Query wrapper")
    endif()
    get_target_property(actualType PanguCatalog${name} TYPE)
    if(NOT actualType STREQUAL expectedType)
        message(FATAL_ERROR "Expected ${EXPECT_MODE} PanguCatalog${name} ${expectedType}, got ${actualType}")
    endif()
    if(EXPECT_MODE STREQUAL "Modular")
        configure_file("${fixtureSource}/QueryConsumer.cpp.in" "${CMAKE_CURRENT_BINARY_DIR}/Query${name}Consumer.cpp" @ONLY)
        add_executable(Query${name}Consumer "${CMAKE_CURRENT_BINARY_DIR}/Query${name}Consumer.cpp")
        target_include_directories(Query${name}Consumer PRIVATE "${PANGU_SOURCE_ROOT}/Tests/Module/Fixtures")
        target_link_libraries(
            Query${name}Consumer
            PRIVATE
                PanguBuildOptions
                PanguCatalog${name}
        )
        set_target_properties(
            Query${name}Consumer
            PROPERTIES
                RUNTIME_OUTPUT_DIRECTORY
                    "${CMAKE_BINARY_DIR}/Bin"
        )
        pangu_stage_host_runtime(TARGET Query${name}Consumer)
    endif()
endforeach()
target_link_libraries(PanguCatalogFirst PRIVATE PanguCatalogSecond)
add_executable(ModeConsumer "${fixtureSource}/Consumer.cpp")
target_include_directories(
    ModeConsumer
    PRIVATE
        "${PANGU_SOURCE_ROOT}/Tests/Module/Fixtures"
)
target_link_libraries(
    ModeConsumer
    PRIVATE
        PanguBuildOptions
        PanguEngineHost
        PanguModule
        PanguCatalogFirst
        PanguCatalogSecond
        ThirdParty
)
set_target_properties(
    ModeConsumer
    PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY
            "${CMAKE_BINARY_DIR}/Bin"
)
if(FIXTURE_STAGE_RUNTIME)
    set_target_properties(
        ModeConsumer
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/Deploy"
    )
    if(WIN32 AND EXPECT_MODE STREQUAL "Modular")
        if(NOT TARGET TheForge)
            add_library(TheForge INTERFACE)
        endif()
        file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/FixtureCompiler.dll" CONTENT "compiler fixture\n")
        file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/FixtureCore.dll" CONTENT "core fixture\n")
        file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/FixtureLayers.dll" CONTENT "layers fixture\n")
        set_target_properties(
            TheForge
            PROPERTIES
                PANGU_D3D12_AGILITY_SDK_VERSION
                    614
                PANGU_D3D12_RUNTIME_FILES
                    "${CMAKE_BINARY_DIR}/FixtureCompiler.dll"
                PANGU_D3D12_AGILITY_FILES
                    "${CMAKE_BINARY_DIR}/FixtureCore.dll;${CMAKE_BINARY_DIR}/FixtureLayers.dll"
        )
        _pangu_stage_win32_graphics_runtime(ModeConsumer)
    endif()
    pangu_stage_host_runtime(TARGET ModeConsumer APPLICATION)
    if(EXPECT_MODE STREQUAL "Modular")
        file(
            GENERATE OUTPUT "${CMAKE_BINARY_DIR}/DeploymentArtifacts.cmake"
            CONTENT
                [=[
set(deploy [==[$<TARGET_FILE_DIR:ModeConsumer>]==])
set(firstName [==[$<TARGET_FILE_NAME:PanguCatalogFirst>]==])
set(secondName [==[$<TARGET_FILE_NAME:PanguCatalogSecond>]==])
set(librarySuffix [==[$<TARGET_FILE_SUFFIX:PanguCatalogFirst>]==])
]=]
        )
    endif()
else()
    pangu_stage_host_runtime(TARGET ModeConsumer)
endif()
if(EXPECT_MODE STREQUAL "Modular")
    add_executable(QueryEngineHostConsumer "${fixtureSource}/QueryEngineHostConsumer.cpp")
    target_link_libraries(
        QueryEngineHostConsumer
        PRIVATE
            PanguBuildOptions
            PanguEngineHost
    )
    set_target_properties(
        QueryEngineHostConsumer
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/Bin"
    )
    pangu_stage_host_runtime(TARGET QueryEngineHostConsumer)
    add_dependencies(
        ModeConsumer
        QueryFirstConsumer
        QuerySecondConsumer
        QueryEngineHostConsumer
    )
endif()
enable_testing()
add_test(NAME ModeConsumerSmoke COMMAND ModeConsumer)
if(EXPECT_MODE STREQUAL "Modular")
    add_test(NAME QueryFirstSmoke COMMAND QueryFirstConsumer)
    add_test(NAME QuerySecondSmoke COMMAND QuerySecondConsumer)
    add_test(NAME QueryEngineHostSmoke COMMAND QueryEngineHostConsumer)
endif()

# Meta 在根目录 DEFER 后接入源文件；必须在同一队列末尾检查最终目标。
function(_pangu_check_final_query_sources)
    foreach(
        target
        IN
        ITEMS
            PanguCatalogFirst
            PanguCatalogSecond
    )
        get_target_property(sources "${target}" SOURCES)
        list(FILTER sources INCLUDE REGEX "ModuleQuery(\\.gen)?\\.cpp$")
        list(LENGTH sources count)
        if(EXPECT_MODE STREQUAL "Monolithic" AND NOT count EQUAL 0)
            message(FATAL_ERROR "Monolithic ${target} contains a native Query wrapper")
        elseif(EXPECT_MODE STREQUAL "Modular" AND NOT count EQUAL 1)
            message(FATAL_ERROR "Modular ${target} must contain exactly one native Query wrapper")
        endif()
    endforeach()
endfunction()
cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL _pangu_check_final_query_sources)
