# 桌面场景编辑器验收

`SceneGraph.InteractiveEditor` 在 Windows Full 测试图注册。运行环境需要可交互的 Windows 桌面、D3D12 设备、Windows PowerShell 和 Windows 英语（美国）OCR 识别组件。观察器用客户区截图核对 Editor 中显示的文字和场景像素，通过 Win32 消息向自己启动且校验过所有权的窗口发送输入。该用例与其他独占 GPU 实窗测试串行。

实窗观察器向目标客户区发送鼠标移动、按下与释放，并使用 E 的物理扫描码 `0x12`。它对照面板拖拽、Escape、重新聚焦、关闭保存失败与取消、停止并重开后的场景。仅在编辑器项目副本中，当 `exit-pie` 标记存在时，门的交互动作改为提交 `ExitGame`，校验只结束试玩。构建独立 Game 前恢复原始源码。[联合运行命令](../Window/README.md)

```powershell
cmake --preset windows-tests -DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON -DPANGU_ENGINE_ALLOW_LOCAL_OVERRIDE=OFF
cmake --build Build/Windows/Tests/Engine --target PanguProjectSceneTest
ctest --preset windows-full -R '^(SceneGraph[.](InteractiveEditor|ProjectScene)|Renderer[.]ScenePresentation)$' --no-tests=error --output-on-failure
ctest --preset windows-full -R '^SceneGraph[.]OriginGameDoor$' --no-tests=error --output-on-failure
ctest --preset windows-full -R '^SceneGraph[.]InteractiveEditorProcessOwnership$' --no-tests=error --output-on-failure
```

严格版本锁需要已提交且干净的工作区。驱动在 `Build/Windows/Tests/IE` 准备可写的完整 OriginGame 副本，通过 `Engine.commit` 固定当前提交。工作目录内独立的 `IE/E` 和 `IE/G` 分别保存 Modular Editor 与 Monolithic Game 生产构建。截图、私有 `layout.ini` 和进程输出保存在 `IE/Observe`，显式构建结束时间保存在 `IE/build-times.log`。下次运行前复制要保留的证据。

实窗 PIE 和独立 Game 都执行 E 开门、途中反向、回到闭门和再次开门，观察器比较两者的画面位置。`SceneGraph.OriginGameDoor` 在项目消费图将同一正式场景分别经 GameEntry 载入 Cook Recipe、经 ScenePlaySession 启动 Play World。两个 World 执行相同的固定步长和 E 输入，逐步比较完整变换、检查反向与端点，并验证左侧参照不动。

`SceneGraph.InteractiveEditorProcessOwnership` 覆盖窗口出现前已退出的子进程和证据写盘失败。观察器在恢复产品线程前绑定私有 Win32 Job，关闭 Job 后才保存证据。该专项使用受控的无窗口进程。
