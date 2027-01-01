# 桌面窗口与宿主

**状态**　Partially Frozen。Windows 已接入独立 Game 和单窗口 SceneEditor。下面描述当前实现，实测边界见[窗口测试](../../Tests/Window/README.md)与[阶段记录](../../docs/superpowers/plans/2026-12-19-windows-window-input-d3d12.md)。Ubuntu 已接入原生 Wayland 独立 Game 和单窗口 SceneEditor。原生 GNOME 已确认可用 Vulkan 呈现设备，并运行临时 Modular 探针。正式实窗 CTest 在嵌套 Sway 中验证了尺寸调整、全屏恢复、焦点和指针约束。[原生 GNOME 专项](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#原生-gnome-桌面与生命周期专项)已验证窗口切换、编辑和试玩。双模式 Game 的最小化与恢复已通过[呈现阻塞修复复验](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#wayland-呈现阻塞修复复验)。[实体键鼠与人工拼音](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#ubuntu-实体键鼠与人工输入法验收)已在原生 GNOME 桌面通过定向验收，手柄实测见[输入记录](input.md#ubuntu-wayland-采样)。macOS 已接入 AppKit 独立 Game 和 Modular SceneEditor，登录桌面的设备与交互验收待补。Android NativeActivity 已接入原生窗口生命周期与触摸。ARM64 双模式包的现场覆盖见[第五阶段验收记录](../../docs/superpowers/plans/2026-12-24-android-window-input.md#第五阶段验收记录)。[Ubuntu 第三阶段补验续记](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机补验续记)

## 启动与依赖

Windows Modular 运行部署目录的 `PanguGame.exe`，Monolithic 运行项目同名程序。独立 Game 可传 `--scene /Game/Scenes/origin.scene`。内容项目在 `AssetStage.json` 的 `window` 中配置窗口，无资产项目可在项目清单的 `[window]` 段配置。缺省为 Pangu Application、720 × 480、Windowed、可调整。命令行逐项覆盖项目值，`--fullscreen` 使用当前显示器无边框模式，`--windowed` 返回窗口化。编辑器使用 `PanguEditor.exe --project <Project.toml> --edit-scene [场景键]`，不借用项目窗口配置。

一个图形宿主在主线程持有一个 Window 消息泵。Window 管理 HWND、Wayland 表面或 AppKit 窗口，桌面适配层把样本翻译成 [Input](input.md) 事件，在内部借用原生句柄以连接 Renderer。Window 和 Input 互不依赖，Renderer 不持有 Window，ECS 不持有输入设备。应用层通过 `ReadSimulationInput` 暴露步内借用和可复制的请求端点。后台任务只持有端点或票据，不保留步视图。

## 请求与恢复

`WindowRequests::Submit` 立即返回票据或提交错误。未绑定、编号耗尽可直接失败。票据从 Pending 进入 Succeeded、Rejected、Unsupported、Failed 或 Canceled，失败原因由票据保有。新设置可替代尚未取走的同类设置。主线程执行前重新核对会话、表面与焦点，过期回执不能改写当前指针所有权。详见 [ADR-0028](../decisions/0028-desktop-window-routing.md)。

Windows 独立 Game 可请求标题、客户区逻辑尺寸、无边框切换、捕获、相对移动及退出。调整尺寸要求已确认窗口化且窗口可调整，切换期间也会拒绝。返回窗口化恢复原位置和逻辑客户区，实际物理像素以系统回报为准。指针位置按当前 DPI 转为左上原点的逻辑坐标，相对移动不再缩放。失焦或最小化会撤销指针授权，重获焦点需重新申请。原生窗口失焦时，`InputSystem::LoseWindowFocus` 取消持续动作并清除可能在窗口外释放的键鼠状态，不伪造原始释放。恢复后自动重复不激活动作，新的按下正常交付。宿主内部焦点切换仍用 `SetFocus`。

编辑器与 PIE 共用原生窗口和 Renderer，会话与预览 World 分离。PIE 禁止改标题、尺寸与显示模式，退出请求只停止试玩。面板点击或未被输入法消费的 Escape 归还编辑器焦点，首次场景聚焦点击及配对释放不触发游戏。关闭确认暂停推进，取消或保存失败保留文档。编辑器拖拽持有捕获期间，游戏释放请求按已释放完成，迟到回执和 Stop 均不解除编辑器捕获。最小化时暂停绘制和模拟，主线程仍在路由后处理旧捕获和退出请求。关闭确认期间暂缓处理试玩请求。恢复时按实际表面重新同步。设备或表面异常时先回收渲染绑定再重建，失败须交付诊断。获准退出后先结束绘制并回收在途工作，最后销毁窗口。

## Ubuntu Wayland

Game 支持 Modular 包中的 `PanguGame` 与 Monolithic 项目同名程序。Editor 使用 Modular `PanguEditor --project <Project.toml> --edit-scene [场景键]`。libdecor 负责窗口装饰及协商，Wayland 的定位由合成器管理。窗口化恢复使用最近的逻辑内容尺寸。具体支持的请求根据合成器能力返回。缺少指针约束或相对指针协议时，相应请求返回 Unsupported。失焦和 Escape 撤销指针捕获，等待中的旧回执按代次失效。

逻辑客户区和物理帧缓冲分别报告。窗口接入 viewporter 与 fractional-scale 以协商分数缩放，并在实际 buffer 提交时更新。支持 `xdg_toplevel.suspended` 的会话可暂停绘制和模拟，普通失焦保留模拟推进。无窗口入口、Cook、Input 与 ECS 继续使用各自的依赖边界。[窗口测试](../../Tests/Window/README.md)

Wayland 主表面在内容提交时申请一次 `wl_surface.frame`。回调尚未到达时，Game 和 Editor 继续由主线程泵送事件，每次等待最多请求 16 毫秒，不为每次唤醒额外推进模拟或提交画面。普通失焦不触发暂停。短暂隐藏可能只有 `wl_surface.leave` 和 `enter`，窗口离开最后一个输出且仍在等帧时，宿主丢弃这段等待时间，避免恢复首步跳变。输出变化不代替 `xdg_toplevel.suspended`，不改变窗口模式或输入取消原因。

## macOS AppKit

Window 在主线程管理 NSApplication 事件泵、NSWindow、内容 View 和 CAMetalLayer。Desktop Game 与 Editor 从事件队列按序处理样本，Renderer 在内部借用 layer 和实际 backing 像素。最小化时暂停模拟和呈现并撤销指针授权，普通失焦保留模拟推进。恢复按实际画面尺寸同步，并从新时钟基准计算首步。

AppKit 全屏回调确认显示模式，退出全屏恢复窗口化内容矩形。模式切换期间拒绝尺寸修改，关闭协商期间合并关闭请求并暂停推进。获得关闭许可后先回收渲染绑定，再销毁窗口。独立游戏使用 Modular 包的 `PanguGame` 或 Monolithic 项目同名程序。图形编辑器使用 Modular `PanguEditor --project <Project.toml> --edit-scene [场景键]`。[窗口测试](../../Tests/Window/README.md)

## Android NativeActivity

NDK Glue 持有窗口和事件队列，Application 在同一线程处理生命周期并采样 Window 提供的窗口度量。输入使用逻辑坐标，Renderer 使用物理像素。每次新窗口到达分配原生代次，每次 Vulkan 挂接尝试再分配表面代次。旧代次的触摸、尺寸和绘制不能影响新表面。

`APP_CMD_TERM_WINDOW` 回调返回前，宿主同步解除 Renderer 对原生窗口的借用。Activity 进入后台或表面失效时停止模拟与呈现。原 Activity 恢复时重置首步时钟，继续已有 EngineHost、World 与输入上下文。真机分别记录同进程的 Activity 延续、两代窗口的真实呈现及用户交互。[Android 窗口与触摸验收](../../Tests/Window/README.md#android-真机触摸与-vulkan-恢复)

## iOS UIKit

UIKit 在主线程持有窗口、视图、CAMetalLayer 和 CADisplayLink。Window 提供逻辑点与物理像素换算，ProjectHost 更新 layer 的 drawableSize，Renderer 使用物理像素。有效视图或 layer 替换、视图离窗或像素尺寸归零时，先使旧代次失效，保活原生对象直至 Renderer 完成退役或关闭。视图布局恢复有效尺寸后可创建新代次。

应用进入 inactive 时暂停推进并退役当前表面，返回 active 且可绘制时使用新代次。单独失去 key window 焦点只取消输入。恢复后的显示回调继续使用已有 EngineHost 和 World，重置首步时钟。iOS ARM64 Release Monolithic 项目已完成原生编译、最终链接与包结构检查，设备呈现和生命周期待实测。[iOS 窗口验收](../../Tests/Window/README.md#ios-uikit-与设备目标链接)
