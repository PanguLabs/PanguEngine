function(_pangu_configure_meta_fixture_host target)
    target_link_libraries(
        ${target}
        PRIVATE
            PanguBuildOptions
            PanguEngineHost
            PanguHostTestSupport
    )
    target_include_directories(
        ${target}
        PRIVATE
            "${CMAKE_CURRENT_FUNCTION_LIST_DIR}"
            "$<TARGET_PROPERTY:PanguMetaFixture,BINARY_DIR>"
    )
    pangu_meta_consume(TARGET ${target} MODULE PanguMetaFixture HEADERS MetaActor.h EMIT both)
    pangu_meta_consume(TARGET ${target} MODULE PanguMetaServiceFixture HEADERS MetaService.h EMIT both)
    pangu_meta_host_catalog(
        TARGET ${target}
        MODULES
            PanguMetaFixture
            PanguMetaServiceFixture
    )
    set_target_properties(
        ${target}
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY
                "${CMAKE_BINARY_DIR}/Bin"
    )
    if(PANGU_LINK_MODE STREQUAL "Modular")
        target_compile_definitions(${target} PRIVATE PG_TEST_MODULAR=1)
        add_dependencies(
            ${target}
            PanguMetaFixture
            PanguMetaServiceFixture
        )
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set_target_properties(
                ${target}
                PROPERTIES
                    ENABLE_EXPORTS
                        ON
            )
        endif()
    else()
        target_link_libraries(
            ${target}
            PRIVATE
                PanguMetaFixture
                PanguMetaServiceFixture
        )
    endif()
endfunction()
