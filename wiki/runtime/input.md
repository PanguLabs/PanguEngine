# 平台无关输入与动作映射

**状态**　Partially Frozen。第一阶段实现了无窗口合成输入、动作声明、模拟步查询和双路径资源加载。桌面独立 Project 可以显式消费 `Pangu::Input` 和 `Pangu::EngineHost`。Windows [桌面宿主](window.md) 已接入键鼠、文本、标准手柄采样以及 Game 和 PIE 会话。OriginGame 通过交互动作控制门。独立 Game 加载部署 Recipe，PIE 每次 Play 读取源，会话期间不热换。Android NativeActivity 从 APK 读取场景与映射 Recipe，并按原生触点事件驱动相同的 `OriginGame.Interact` 动作。见[第一阶段](../../docs/superpowers/plans/2026-12-18-input-mapping-cook.md)和[Windows 验收记录](../../docs/superpowers/plans/2026-12-19-windows-window-input-d3d12.md)。

## 宿主调用顺序

1. 在 `EngineHost::Start` 时注册 `QueryInputModule` 和参与游戏逻辑的 Module Query。每个动作所有者在注册事务中用 `DeclareActionSet` 发布一个集合。动作的持久键全局唯一，必须与绑定声明的值类型和 State/Delta 行为一致。会话持有所有者的使用凭证，阻止卸载接纳。[ADR-0027](../decisions/0027-module-declaration-use.md)
2. 由宿主提供项目的 `InputManifest` 和读取器。开发时调用 `LoadSources`，部署时调用 `LoadRecipes`。两者返回拥有所有映射与初始项的 `MappingBundle`。工具和编辑预览可直接创建宿主 Context 或 World，游戏输入资源只在宿主显式加载时读取。
3. 将 bundle 的 `Mappings`、`InitialMappings` 传给 `OpenSession(host, system, ...)`，通过 `SetFocus(session.Context())` 授予焦点。一个宿主线程协调一个 `InputSystem`，设备状态由该系统维护，各上下文独立求值。普通失焦、暂停、捕获丢失、设备断开与系统取消有独立原因。重用设备编号后以重新连接时的采样为准。
4. 用 `Submit` 交付标准化事件，以接收顺序分配 Sequence，保留 Timestamp。每个模拟步在 `BeginStep` 与 `EndStep` 之间借用 `StepView`，查询该步的 `RawEvents`、有序 `Changes`、`PressCount`、`Held` 和 `Value`。State 轴分量限幅至 [-1, 1]。Delta 用 `double` 缩放并累加原始贡献，在下一步清零。发布单条变化或步总值时，各分量转为 `float`，绝对值超过 `FLT_MAX` 的分量取同号的 `FLT_MAX`。Application 的 `AdvanceInputSimulation` 只在同步推进期间把同一视图借给当前 World。
5. `QueueMappings` 原子校验整批请求，在该上下文的 `EndStep` 提交。优先级高的映射先处理，同级由较晚激活者优先。撤销贡献产生的变化在下一步可见。上一组活动映射的贡献同时因映射停用和遮挡而被撤销时，取消原因优先使用 `MappingDeactivated`。结束当前步，释放会话及所有借用后再关闭宿主。

## Windows 标准手柄采样

Windows 桌面适配层使用 XInput 标准状态，每轮在窗口消息之后读取槽位 0–3，空闲等待期间也须定期轮询。对应的 DeviceId 为 16–19，WindowId 留空，由宿主按游戏焦点路由。首次发现和重连只交付当前控件快照；断开只交付一次断连事件。已按住的按钮或偏转的轴在释放或回中后才能重新激活动作。

A、B、X、Y 对应 FaceSouth、FaceEast、FaceWest、FaceNorth。适配器还提供肩键、摇杆按键、方向键、Start、Back、双扳机与双摇杆。标准状态不提供 Guide、厂商或产品标识，保留位不参与采样。摇杆向右和向上为正，负向除以 32768，正向除以 32767，扳机除以 255。每次摇杆变化交付完整 XY。死区、数字阈值与迟滞由 Input 求值。[XInput 标准状态](https://learn.microsoft.com/en-us/windows/win32/api/xinput/ns-xinput-xinput_gamepad)

实体手柄校准须记录型号、厂商、驱动版本、双摇杆静止时各轴的原始漂移范围、实测死区和扳机按下与释放的原始值。完成实测前沿用第一阶段映射默认值。

## Ubuntu Wayland 采样

桌面适配层通过 xkbcommon 读取布局和修饰键，物理键保留独立标识，原始相对指针样本按接收顺序提交。`text-input-v3` 的组合与提交按协议批次归当前编辑控件。切换焦点会使旧批次失效。剪贴板经当前席位的数据设备传输 UTF-8，外部内容读取有等待上限，消息泵推进非阻塞写入。私有 Sway 的虚拟键盘已验证中文字形更新、裁剪及失焦时中止逐键派发。

Ubuntu 隔离实窗使用合成按键驱动实际输入法。GNOME Shell 46 与 IBus libpinyin 已观察到中文预编辑、候选定位、提交和取消。私有 Sway 与 Fcitx5 拼音已验证可见预编辑选区、中文提交，以及 Ctrl+S 在组合期间不写盘、Esc 清除组合。GTK3 与 Editor 已验证跨进程 UTF-8 剪贴板往返。[Sway 1.10.1 候选窗](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#sway-候选窗复验)已通过两档缩放下的显示、跟随、提交与取消检查。Sway 1.9 的对照未显示候选窗。原生 GNOME 登录桌面已通过[实体键鼠与人工输入法验收](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#ubuntu-实体键鼠与人工输入法验收)，覆盖 IBus 拼音预编辑、候选、提交、取消及 PIE 相对鼠标输入。[真机补验续记](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#真机补验续记)

Linux 手柄适配层使用 libudev 枚举和监视标准手柄节点，经 libevdev 读取状态。初次打开、重连与事件丢失后的同步以当前完整报告为准。Input 负责死区、阈值与迟滞。完整状态及边沿由合成报告覆盖，[Ubuntu 实体手柄补验](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#ubuntu-实体手柄补验)通过普通拔插及 Game / PIE 的 A 键与焦点检查。一次持续按住 RT 重连时，初始快照为 0，延迟上报满值后发生一次误触发。[第三阶段验收记录](../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#第三阶段验收结果)

## macOS AppKit 采样

桌面适配层复制 AppKit 键鼠样本，保留物理键和接收顺序。在进入编辑器文本焦点时启用 NSTextInputClient，预编辑、选区和提交按会话与控件归属交付。从当前有效候选矩形返回屏幕坐标，焦点转移后丢弃旧会话的提交。系统剪贴板在主线程传输 UTF-8。

GameController 读取标准扩展手柄，主线程为每次连接分配标识并在派发前核对归属。首份报告记录当前控件状态，断开取消本设备贡献，旧连接的迟到回调丢弃。首份报告中已按住或偏转的控件须先回到中性才可再次激活。合成报告已检查重连与多设备，并保留普通首次按下的对照。实体手柄、系统中文输入法和跨平台厂商记录仍待验。[第四阶段验收记录](../../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录)

## Android 触摸

Android Window 在 NativeActivity 的事件队列中读取设备及接触 ID，按视图左上原点和逻辑坐标交付触点。每组触点仅首指获得主指资格，主指离开后仍在组内的手指与后来加入的手指均不会重新触发。整组离开后的下一次按下重新取得资格。系统取消撤回未交付的按下或终止已经交付的状态，取消原因由对应模拟步读出。

进入后台或失去表面时暂停步进、取消当前输入贡献。恢复使用同一会话的 Context 与映射，首步重置时钟基准。Android 真机的已验证项与待验项见[第五阶段验收记录](../../docs/superpowers/plans/2026-12-24-android-window-input.md#第五阶段验收记录)。

## iOS 触摸

ProjectHost 启动时从 App 的 `CompiledAssets` 读取输入映射，并在主线程交付 UIKit 四类直接触摸事件。Window 使用接触期间的身份生成递增的触点 ID。触点坐标是视图左上原点的逻辑点。Input 复用移动首指分组，OriginGame 的场景门响应 `OriginGame.Interact`。失焦、暂停或表面失效后清空触点流，恢复后等待新的接触开始，并继续使用已有输入上下文和映射。

Windows 合成回归覆盖接触分组、取消、迟到事件和首步时钟。Mac 检查设备 App 的回调方法定义与输入映射成员。设备触摸行为与门的逐步对照待实测。[第六阶段验收记录](../../docs/superpowers/plans/2026-12-24-ios-window-input.md#第六阶段验收记录)

## 资源与失败处理

| 资源 | 首版契约 |
| --- | --- |
| Project.toml | `[assets].inputMappings` 登记非零的 32 位十六进制字符 ID 及相对 `Assets/` 的源路径。可选 `[input].initialMappings` 保留激活顺序和有符号 32 位优先级。无登记、无初始项的项目直接得到空 bundle。 |
| `*.input.json` | UTF-8 JSON v1，包含 `version`、`block` 和有序 `bindings`。绑定指定动作键、类型、行为、设备、控件和消费标志，按控件类型校验选轴、转换、死区、比例及阈值。 |
| `CompiledAssets/Input/<id>.input.recipe` | `input-cook` 按 ID 将单个映射编码为 v1 CBOR，封套包含 `PGINPUT`、Recipe 版本和映射身份。 |
| `CompiledAssets/Input/index.json` | `input-index` 生成 v1 JSON。成员按 ID 排序，路径相对 `CompiledAssets/`，摘要是 16 位十六进制 FNV-1a 64 内容校验值。初始项保留项目顺序。 |

`ReadAsset` 只接收相对路径。源读取器以 `Assets/` 为根，每次加载重新读取全部登记文件。新会话可见源编辑，已打开的会话保持其映射副本。Recipe 读取器以 `CompiledAssets/` 为根，依次核对清单、索引、初始项及每个成员的摘要、身份、版本和结构，也校验未激活成员。任何失败均终止本次加载，部署入口不会读取作者源文件。传入调用方拥有的 `std::string` 可保存错误路径、绑定字段和原因，未知版本需要重新 Cook。`OpenSession` 在发布上下文前逐项核对动作声明，失败详情由 `InputSystem::LastDiagnostic()` 提供。

映射源与 Recipe 共用解码与结构校验实现，宿主工具只编译纯数据代码。构建与发布规则见[构建系统](../foundation/build-system.md)。合成事件、映射事务及两种加载方式的完整契约见[设计规格](../../docs/superpowers/specs/2026-12-16-window-input-scene-editor-design.md)。
