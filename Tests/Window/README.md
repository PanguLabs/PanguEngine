# Windows 窗口与输入验收

使用 Windows Clang、Ninja、Windows PowerShell、交互桌面与 D3D12。独立项目锁定当前干净的 Git 提交，不能在该测试期间改动源码。编辑器另需 en-US OCR。先配置 `windows-tests` 并构建 `PanguTestsFull`，再从仓库根执行：

```powershell
ctest --preset windows-full -j 1 -R '^(Window[.]GameAcceptance|SceneGraph[.]InteractiveEditor(ProcessOwnership)?|Renderer[.]ScenePresentation)$' --no-tests=error --output-on-failure
```

- `Window.Settings` 检查项目配置，`Window.IndependentProject` 检查两种部署、链接边界与失败行为。宿主单测以伪驱动覆盖失效会话、迟到回执与模式切换失败。
- `Window.GameAcceptance` 独立构建两种 WindowProject 包。两个 Engine 生产构建分别位于工作目录内的 `EngineModular` 与 `EngineMonolithic`。仅验收工作目录创建 `observe-window` 和各步标记。观察器实测标题、逻辑尺寸对应的物理客户区、系统调整、无边框显示器范围、原位置恢复、最小化与关闭，同时取左上、中心、右下三处像素核对红、绿、蓝三阶段呈现。全屏及返回确认前均须拒绝调整尺寸。前台必须实际取得捕获与裁剪，后台必须明确返回失焦拒绝且未取得指针。后台通过不代表已验证前台成功路径。
- `SceneGraph.InteractiveEditor` 使用 OriginGame 场景核对运动和作者文档，`Renderer.ScenePresentation` 独立检查 D3D12 目标、纹理和重新打开。只有启动进程、Job 与目标 HWND 归属明确时才操作，禁止全局发送输入。系统不允许前台授权时，编辑器可向自己的窗口投递激活消息。

证据位于 `Build/Windows/Tests/WA/Observe` 与 `Build/Windows/Tests/IE/Observe`。下一轮会重建工作目录。手工项目须单独记录有效 DPI、硬件型号、驱动与原始值，见[手工矩阵](../../docs/superpowers/plans/2026-12-19-windows-window-input-d3d12.md)。禁止保存用户剪贴板或桌面截图。
