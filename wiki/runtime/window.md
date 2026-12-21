# 桌面窗口与宿主

**状态**　Partially Frozen。Windows 已接入独立 Game 和单窗口 SceneEditor。下面描述当前实现，实测边界见[窗口测试](../../Tests/Window/README.md)与[阶段记录](../../docs/superpowers/plans/2026-12-19-windows-window-input-d3d12.md)。Wayland、macOS 和移动端的原生输入交付仍待后续阶段。

## 启动与依赖

Windows Modular 运行部署目录的 `PanguGame.exe`，Monolithic 运行项目同名程序。独立 Game 可传 `--scene Scenes/origin.scene.json`。项目清单可选的 `[window]` 段提供 `title`、`width`、`height`、`mode`、`resizable`，缺省为 Pangu Application、720 × 480、Windowed、可调整。命令行逐项覆盖项目值，`--fullscreen` 使用当前显示器无边框模式，`--windowed` 返回窗口化。编辑器使用 `PanguEditor.exe --project <Project.toml> --edit-scene [场景键]`，不借用项目窗口配置。

一个图形宿主在主线程持有一个 Window 消息泵。Window 管理 HWND，桌面适配层把样本翻译成 [Input](input.md) 事件，在内部借用原生句柄以连接 Renderer。Window 和 Input 互不依赖，Renderer 不持有 Window，ECS 不持有输入设备。应用层通过 `ReadSimulationInput` 暴露步内借用和可复制的请求端点。后台任务只持有端点或票据，不保留步视图。

## 请求与恢复

`WindowRequests::Submit` 立即返回票据或提交错误。未绑定、编号耗尽可直接失败。票据从 Pending 进入 Succeeded、Rejected、Unsupported、Failed 或 Canceled，失败原因由票据保有。新设置可替代尚未取走的同类设置。主线程执行前重新核对会话、表面与焦点，过期回执不能改写当前指针所有权。详见 [ADR-0028](../decisions/0028-desktop-window-routing.md)。

独立 Game 可请求标题、客户区逻辑尺寸、无边框切换、捕获、相对移动及退出。调整尺寸要求已确认窗口化且窗口可调整，切换期间也会拒绝。返回窗口化恢复原位置和逻辑客户区，实际物理像素以系统回报为准。指针位置按当前 DPI 转为左上原点的逻辑坐标，相对移动不再缩放。失焦或最小化会撤销指针授权，重获焦点需重新申请。原生窗口失焦时，`InputSystem::LoseWindowFocus` 取消持续动作并清除可能在窗口外释放的键鼠状态，不伪造原始释放。恢复后自动重复不激活动作，新的按下正常交付。宿主内部焦点切换仍用 `SetFocus`。

编辑器与 PIE 共用原生窗口和 Renderer，会话与预览 World 分离。PIE 禁止改标题、尺寸与显示模式，退出请求只停止试玩。面板点击或未被输入法消费的 Escape 归还编辑器焦点，首次场景聚焦点击及配对释放不触发游戏。关闭确认暂停推进，取消或保存失败保留文档。编辑器拖拽持有捕获期间，游戏释放请求按已释放完成，迟到回执和 Stop 均不解除编辑器捕获。最小化时暂停绘制和模拟，主线程仍在路由后处理旧捕获和退出请求。关闭确认期间暂缓处理试玩请求。恢复时按实际表面重新同步。设备或表面异常时先回收渲染绑定再重建，失败须交付诊断。获准退出后先结束绘制并回收在途工作，最后销毁窗口。
