if((TARGET MyGameGameplay OR TARGET MyGameEditorExtras) AND NOT TARGET FixtureEnginePhysics)
    message(FATAL_ERROR "FixtureEnginePhysics must be enabled for the Gameplay/EditorExtras fixtures")
endif()
set(fixtureSource "${PANGU_PROJECT_OWNER_SOURCE}")
set(fixtureTests "${fixtureSource}/Tests")
add_executable(MyGameProbe ${fixtureSource}/Source/Main.cpp)
target_link_libraries(
    MyGameProbe
    PRIVATE
        PanguBuildOptions
        Pangu::Foundation
        Pangu::Module
)
target_link_libraries(MyGameProbe PRIVATE ${PANGU_FIXTURE_PROBE_DEPENDENCIES})
pangu_stage_host_runtime(TARGET MyGameProbe)
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/MyGameProbe.path" CONTENT "$<TARGET_FILE:MyGameProbe>\n")
pangu_tests_enabled(projectTestsEnabled)
if(projectTestsEnabled AND TARGET FixtureEnginePhysics AND TARGET MyGameGameplay)
    include("${PANGU_ENGINE_SOURCE_DIR}/cmake/PanguTestDependencies.cmake")
    pangu_require_googletest(RTTI ON)
    add_executable(MyGamePluginCollaborationTests EXCLUDE_FROM_ALL ${fixtureTests}/PluginCollaborationTests.cpp)
    target_link_libraries(
        MyGamePluginCollaborationTests
        PRIVATE
            PanguBuildOptions
            MyGameGameplay
            FixtureEnginePhysics
            ThirdParty::GoogleTestMain
    )
    pangu_stage_host_runtime(TARGET MyGamePluginCollaborationTests)
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/MyGamePluginCollaborationTests.path"
        CONTENT "$<TARGET_FILE:MyGamePluginCollaborationTests>\n")
endif()

option(PANGU_FIXTURE_BUILD_HOSTS "Build the independent catalog consumer fixtures" OFF)
if(PANGU_FIXTURE_BUILD_HOSTS)
    function(_pangu_configure_mygame_host host dependent dependentId)
        target_link_libraries(
            ${host}
            PRIVATE
                PanguBuildOptions
                Pangu::EngineHost
        )
        # 宿主读取身份和 Service 类型时不直接链接业务库。
        target_link_libraries(
            ${host}
            PRIVATE
                FixtureEnginePhysicsHeaders
                MyGameGameplayHeaders
                MyGameEditorExtrasHeaders
        )
        target_include_directories(${host} PRIVATE "${fixtureSource}/Source" "${PANGU_ENGINE_SOURCE_DIR}/Tests/Log")
        if(PANGU_LINK_MODE STREQUAL "Monolithic")
            pangu_meta_host_catalog(
                TARGET ${host}
                MODULES
                    MyGame${dependent}
                    FixtureEnginePhysics
            )
            target_link_libraries(
                ${host}
                PRIVATE
                    MyGame${dependent}
                    FixtureEnginePhysics
            )
        else()
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                set_target_properties(
                    ${host}
                    PROPERTIES
                        ENABLE_EXPORTS
                            ON
                )
            endif()
            set(deployDirectory "${CMAKE_BINARY_DIR}/Deploy/${PANGU_LINK_MODE}/${host}")
            set(dependentPath "${deployDirectory}/$<TARGET_FILE_NAME:MyGame${dependent}>")
            set(physicsPath "${deployDirectory}/$<TARGET_FILE_NAME:FixtureEnginePhysics>")
            configure_file("${fixtureSource}/Source/ModuleCandidates.h.in" "${CMAKE_BINARY_DIR}/Generated/${host}/ModuleCandidates.h.in" @ONLY)
            file(
                GENERATE OUTPUT "${CMAKE_BINARY_DIR}/Generated/${host}/ModuleCandidates.h"
                INPUT "${CMAKE_BINARY_DIR}/Generated/${host}/ModuleCandidates.h.in"
            )
            target_include_directories(${host} PRIVATE "${CMAKE_BINARY_DIR}/Generated/${host}")
            target_compile_definitions(${host} PRIVATE PANGU_FIXTURE_MODULAR)
            set(outputs)
            foreach(module IN ITEMS FixtureEnginePhysics MyGame${dependent})
                set(output "${deployDirectory}/${CMAKE_SHARED_LIBRARY_PREFIX}${module}${CMAKE_SHARED_LIBRARY_SUFFIX}")
                add_custom_command(
                    OUTPUT
                        "${output}"
                    COMMAND
                        "${CMAKE_COMMAND}" -E make_directory "${deployDirectory}"
                    COMMAND
                        "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:${module}>" "${output}"
                    DEPENDS
                        ${module}
                    VERBATIM
                )
                list(APPEND outputs "${output}")
            endforeach()
            add_custom_target(${host}DeployModules DEPENDS ${outputs})
            add_dependencies(${host} ${host}DeployModules)
            file(
                GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${host}DeployManifest.txt"
                CONTENT
                    "$<TARGET_FILE:MyGame${dependent}>\n${dependentPath}\n$<TARGET_FILE:FixtureEnginePhysics>\n${physicsPath}\n"
            )
        endif()
        file(
            GENERATE OUTPUT "${CMAKE_BINARY_DIR}/${host}Consumer.txt"
            CONTENT
                "mode=${PANGU_LINK_MODE}\nlinks=$<TARGET_PROPERTY:${host},LINK_LIBRARIES>\nfile=$<TARGET_FILE:${host}>\n"
        )
        pangu_stage_host_runtime(TARGET "${host}")
    endfunction()

    if(ANDROID OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
        if(ANDROID)
            add_library(MobileHost SHARED ${fixtureSource}/Source/MobileHost.cpp)
            set_target_properties(
                MobileHost
                PROPERTIES
                    LIBRARY_OUTPUT_DIRECTORY
                        "${CMAKE_BINARY_DIR}/Bin"
            )
        else()
            add_executable(MobileHost ${fixtureSource}/Source/MobileHost.cpp)
        endif()
        _pangu_configure_mygame_host(MobileHost Gameplay kGameplayId)
        target_link_libraries(MobileHost PRIVATE Pangu::Task Pangu::Asset)
        _pangu_attach_deployment(MobileHost)
        target_sources(MobileHost PRIVATE
            "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/ProjectHost/Deployment/AssetSourceAdapter.cpp")
        target_include_directories(MobileHost PRIVATE
            "${PANGU_ENGINE_SOURCE_DIR}/Source/Runtime/Asset/Private"
            "${PANGU_ENGINE_SOURCE_DIR}/Tests/Asset")
    else()
        add_executable(MyGame ${fixtureSource}/Source/GameMain.cpp)
        _pangu_configure_mygame_host(MyGame Gameplay kGameplayId)
        if(PANGU_LINK_MODE STREQUAL "Modular")
            add_executable(MyEditor ${fixtureSource}/Source/EditorMain.cpp)
            _pangu_configure_mygame_host(MyEditor EditorExtras kEditorExtrasId)
        endif()
    endif()
endif()

if(PANGU_FIXTURE_BUILD_ECS_HOST)
    include("${fixtureSource}/EcsHost.cmake")
endif()

if(TARGET MyGameSharedProbe)
    get_target_property(sharedProbeType MyGameSharedProbe TYPE)
endif()
if(sharedProbeType STREQUAL "SHARED_LIBRARY")
    set(deployDirectory "${CMAKE_BINARY_DIR}/Deploy")
    set(deployFile "${deployDirectory}/${CMAKE_SHARED_LIBRARY_PREFIX}MyGameSharedProbe${CMAKE_SHARED_LIBRARY_SUFFIX}")
    file(
        GENERATE OUTPUT "${CMAKE_BINARY_DIR}/SharedDeployManifest.txt"
        CONTENT "$<TARGET_FILE:MyGameSharedProbe>\n${deployFile}\n"
    )
    add_custom_command(
        OUTPUT
            "${deployFile}"
        COMMAND
            "${CMAKE_COMMAND}" -E make_directory "${deployDirectory}"
        COMMAND
            "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:MyGameSharedProbe>" "${deployFile}"
        DEPENDS
            MyGameSharedProbe
        VERBATIM
    )
    add_custom_target(MyGameDeployShared DEPENDS "${deployFile}")
endif()
