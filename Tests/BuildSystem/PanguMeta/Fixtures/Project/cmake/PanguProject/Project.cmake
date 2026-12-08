set(fixtureSource "${PANGU_PROJECT_OWNER_SOURCE}")
add_executable(LayoutHost "${fixtureSource}/Main.cpp")
target_link_libraries(
    LayoutHost
    PRIVATE
        PanguBuildOptions
        PanguLayoutValue
        PanguProjectValue
        Pangu::Module
)
if(WIN32 AND PANGU_LAYOUT_CONFIG_HOST_DIR)
    set(configDirectory "${CMAKE_BINARY_DIR}/Bin/$<CONFIG>")
    if(PANGU_LAYOUT_CONFIG_HOST_DIR STREQUAL "Unsupported")
        set(configDirectory "$<TARGET_PROPERTY:LayoutHost,RUNTIME_OUTPUT_DIRECTORY>/Debug")
    endif()
    set_target_properties(
        LayoutHost
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_DEBUG
                "${configDirectory}"
    )
    add_executable(LayoutOtherHost "${fixtureSource}/Main.cpp")
    target_link_libraries(
        LayoutOtherHost
        PRIVATE
            PanguBuildOptions
            PanguLayoutValue
            PanguProjectValue
            Pangu::Module
    )
    set_target_properties(
        LayoutOtherHost
        PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY_DEBUG
                "${CMAKE_BINARY_DIR}/Bin/OtherDebug"
    )
    pangu_stage_host_runtime(TARGET LayoutOtherHost)
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/OtherHost.txt" CONTENT "$<TARGET_FILE:LayoutOtherHost>")
endif()
if(COMMAND pangu_stage_host_runtime)
    pangu_stage_host_runtime(TARGET LayoutHost)
endif()
file(
    GENERATE OUTPUT "${CMAKE_BINARY_DIR}/Layout.txt"
    CONTENT
        "engine_file=$<TARGET_FILE:PanguFoundation>\nengine_export=$<TARGET_PROPERTY:PanguFoundation,INTERFACE_INCLUDE_DIRECTORIES>\nplugin_file=$<TARGET_FILE:PanguLayoutValue>\nproject_binary=$<TARGET_PROPERTY:PanguProjectValue,BINARY_DIR>\nproject_file=$<TARGET_FILE:PanguProjectValue>\nproject_owner=$<TARGET_PROPERTY:PanguProjectValue,PANGU_SOURCE_OWNER>\nhost=$<TARGET_FILE:LayoutHost>\n"
)
