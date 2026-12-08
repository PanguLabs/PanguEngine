set(enabled "fixture.physics;mygame.gameplay;mygame.editor-extras")
_pangu_configure_behavior_fixture(
    ModeSwitch
    "${enabled}"
    PASS
    ""
    -DPANGU_FIXTURE_BUILD_HOSTS=ON
    -DPANGU_LINK_MODE=Modular
)
# 冷根的 Meta 宿主工具会刷新配置输入，先完成准备再开始观察增量。
_pangu_run_project_command(PASS "" "${CMAKE_COMMAND}" -E env PANGU_ENGINE_PROJECT_REQUEST=1
    "${CMAKE_COMMAND}" --build "${producer}" --parallel "${PANGU_TEST_BUILD_JOBS}" --target PanguMetaToolHost)
_pangu_build_project_fixture(MyGame)
_pangu_check_project_consumer(MyGame Modular Gameplay EditorExtras)
_pangu_build_project_fixture(MyGame)
_pangu_require_test_text("${commandOutput}" "no work to do")
file(APPEND "${source}/Plugins/EditorExtras/Private/EditorExtras.cpp" "\n// 已启用但未消费的 Plugin 变化不触发构建\n")
_pangu_build_project_fixture(MyGame)
_pangu_require_test_text("${commandOutput}" "no work to do")

set(unused "${source}/Plugins/SharedProbe")
file(APPEND "${unused}/Private/SharedProbe.cpp" "\n// 未启用的源码变化不触发构建\n")
_pangu_build_project_fixture(MyGame)
_pangu_require_test_text("${commandOutput}" "no work to do")
file(APPEND "${source}/Plugins/Gameplay/Private/Gameplay.cpp" "\n// 只重编被消费的私有 TU\n")
_pangu_build_project_fixture(MyGame)
_pangu_require_test_text("${commandOutput}" "Gameplay.cpp")
_pangu_reject_test_text("${commandStdout}" "Physics.cpp")
_pangu_reject_test_text("${commandStdout}" "PanguFoundation.dir")
_pangu_reject_test_text("${commandStdout}" "EditorExtras.cpp")
_pangu_reject_test_text("${commandOutput}" "Re-running CMake")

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
