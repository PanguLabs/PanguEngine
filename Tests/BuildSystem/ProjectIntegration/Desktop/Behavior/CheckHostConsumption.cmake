file(
    APPEND "${source}/cmake/PanguProject/Project.cmake"
    [=[
if(PANGU_FIXTURE_BUILD_HOSTS AND PANGU_LINK_MODE STREQUAL "Modular")
    get_target_property(hostLinks MyGame LINK_LIBRARIES)
    if("MyGameGameplay" IN_LIST hostLinks)
        message(FATAL_ERROR "Modular Host must not import Gameplay")
    endif()
endif()
]=]
)
foreach(mode IN ITEMS Modular Monolithic)
    foreach(host IN ITEMS MyGame MyEditor)
        if(host STREQUAL "MyEditor" AND mode STREQUAL "Monolithic")
            continue()
        endif()
        if(host STREQUAL MyEditor)
            set(kind Editor)
        else()
            set(kind Game)
        endif()
        set(enabled "fixture.physics;mygame.gameplay;mygame.editor-extras")
        set(testArgs)
        if(host STREQUAL "MyGame" AND mode STREQUAL "Modular")
            list(APPEND enabled mygame.shared-probe)
        elseif(mode STREQUAL "Monolithic")
            set(testArgs -DBUILD_TESTING=ON -DPANGU_BUILD_ENGINE_TESTS=OFF)
        endif()
        _pangu_configure_behavior_fixture(
            "${host}-${mode}"
            "${enabled}"
            PASS
            ""
            -DPANGU_FIXTURE_BUILD_HOSTS=ON
            "-DPANGU_LINK_MODE=${mode}"
            "-DPANGU_TARGET_KIND=${kind}"
            ${testArgs}
        )
        _pangu_build_project_fixture("${host}")
        if(host STREQUAL "MyGame")
            set(unused EditorExtras)
            set(dependent Gameplay)
            set(catalog GameCatalog.cpp)
        else()
            set(unused Gameplay)
            set(dependent EditorExtras)
            set(catalog EditorCatalog.cpp)
        endif()
        file(
            GLOB unusedFiles
            "${binary}/Lib/*${unused}*"
            "${binary}/Bin/*${unused}*"
            "${producer}/Lib/*${unused}*"
            "${producer}/Bin/*${unused}*"
        )
        if(unusedFiles)
            message(FATAL_ERROR "${host} built unrelated ${unused}: ${unusedFiles}")
        endif()
        _pangu_run_project_command(
            PASS
            ""
            ninja
            -C
            "${binary}"
            -t
            commands
            "${host}"
        )
        _pangu_reject_test_text("${commandOutput}" "${unused}.cpp")
        _pangu_reject_test_text("${commandOutput}" "Physics.cpp")
        _pangu_reject_test_text("${commandOutput}" "EngineHost.cpp")
        file(READ "${producer}/.ninja_log" engineActions)
        _pangu_require_test_text("${engineActions}" "Physics.cpp")
        if(mode STREQUAL "Monolithic")
            _pangu_require_test_text("${commandOutput}" "Private/StaticModuleCatalog.gen.cpp")
            file(READ "${binary}/Generated/PanguMeta/Release/${host}/Meta.request.json" request)
            string(JSON catalogLength LENGTH "${request}" catalog)
            if(NOT catalogLength EQUAL 2)
                message(FATAL_ERROR "Host catalog must contain exactly its explicit pair")
            endif()
            string(
                JSON first
                GET "${request}"
                catalog
                0
                target
            )
            string(
                JSON second
                GET "${request}"
                catalog
                1
                target
            )
            if(NOT first STREQUAL "MyGame${dependent}" OR NOT second STREQUAL "FixtureEnginePhysics")
                message(FATAL_ERROR "Host explicit catalog order/set changed")
            endif()
        else()
            _pangu_reject_test_text("${commandOutput}" "Source/${catalog}")
            _pangu_reject_test_text("${commandOutput}" "Private/StaticModuleCatalog.gen.cpp")
        endif()
        if(CMAKE_HOST_WIN32)
            set(suffix .exe)
        else()
            set(suffix "")
        endif()
        _pangu_check_project_consumer("${host}" "${mode}" "${dependent}" "${unused}")
        _pangu_build_project_fixture("${host}")
        _pangu_reject_test_text("${commandOutput}" "Building CXX object")
        # 在切换清单前复用当前 Game 图，保留各自的真实运行断言。
        if(host STREQUAL "MyGame")
            block()
                if(mode STREQUAL "Modular")
                    include("${CMAKE_CURRENT_LIST_DIR}/ModuleDeployment.cmake")
                else()
                    include("${CMAKE_CURRENT_LIST_DIR}/PluginCollaboration.cmake")
                endif()
            endblock()
        endif()
    endforeach()
endforeach()

_pangu_configure_behavior_fixture(
    Assets
    "fixture.physics;mygame.gameplay;mygame.assets-only"
    PASS
    ""
    -DPANGU_FIXTURE_BUILD_HOSTS=OFF
)
_pangu_build_project_fixture(MyGameProbe)
file(
    GLOB pluginLibraries
    "${producer}/Lib/*Physics*"
    "${producer}/Bin/*Physics*"
    "${binary}/Lib/*Gameplay*"
    "${binary}/Bin/*Gameplay*"
    "${binary}/Lib/*Assets*"
)
if(pluginLibraries)
    message(FATAL_ERROR "Assets/enabled-only plugins must not build without consumers")
endif()
_pangu_run_project_command(
    PASS
    ""
    ninja
    -C
    "${binary}"
    -t
    targets
    all
)
_pangu_reject_test_text("${commandOutput}" "MyGameEditorExtras")
_pangu_reject_test_text("${commandOutput}" "PanguAssets")
file(REMOVE "${source}/Plugins/AssetsOnly/Plugin.toml")
_pangu_run_project_command(
    FAIL
    "both Plugin.toml and CMakeLists.txt"
    "${CMAKE_COMMAND}"
    --build
    "${binary}"
    --target MyGameProbe
)
message(STATUS "Independent Game/Editor catalogs, registration order and assets-only plugins passed")
