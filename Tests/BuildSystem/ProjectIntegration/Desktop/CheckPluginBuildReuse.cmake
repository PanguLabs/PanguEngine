set(enabled "fixture.physics;mygame.gameplay;mygame.editor-extras")
_pangu_configure_behavior_fixture(
    ModeSwitch
    "${enabled}"
    PASS
    ""
    -DPANGU_FIXTURE_BUILD_HOSTS=ON
    -DPANGU_LINK_MODE=Modular
)
_pangu_check_plugin_build_reuse()

# 同一 Project 构建树往返；旧部署可以保留，但当前 Mono 消费命令不能引用它。
foreach(mode IN ITEMS Monolithic Modular)
    _pangu_configure_behavior_fixture(
        ModeSwitch
        "${enabled}"
        PASS
        ""
        -DPANGU_FIXTURE_BUILD_HOSTS=ON
        "-DPANGU_LINK_MODE=${mode}"
    )
    _pangu_build_project_fixture(MyGame)
    _pangu_check_project_consumer(MyGame "${mode}" Gameplay EditorExtras)
    _pangu_run_project_command(
        PASS
        ""
        ninja
        -C
        "${binary}"
        -t
        commands
        MyGame
    )
    if(mode STREQUAL "Monolithic")
        _pangu_reject_test_text("${commandOutput}" "Deploy/Modular")
        _pangu_reject_test_text("${commandOutput}" "ModuleQuery.cpp")
        _pangu_reject_test_text("${commandOutput}" "ModuleQuery.gen.cpp")
    endif()
    _pangu_build_project_fixture(MyGame)
    _pangu_require_test_text("${commandOutput}" "no work to do")
endforeach()
