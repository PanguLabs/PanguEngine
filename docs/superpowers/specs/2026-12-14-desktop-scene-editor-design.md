# 桌面场景编辑器首版

**状态**　首版已实现并完成计划验收。Windows 实窗、桌面无窗口和移动最终链接的实测范围见[实施计划](../plans/2026-12-14-desktop-scene-editor.md#任务-8-验收记录)。Windows Editor 使用 Dear ImGui `v1.93.1-docking`，在主窗口内绘制场景，支持位置编辑、撤销和保存。首版 PIE（Play In Editor）与编辑器同进程，每次试玩使用独立的 Play World。

## 用户目标

用桌面 Modular Editor 打开 OriginGame 项目，在底部 Asset Browser 展开 `Scenes` 并双击 `origin.scene.json`。选择 `Panels / SlidingDoor`，修改局部 X，滑动门应移动，左侧面板应留在原处。作者可以撤销、保存、重新打开场景，也可以带着已提交但尚未保存的位置进入试玩。通用编辑能力放在 `Source/Editor/`，OriginGame 提供项目和可辨认的验收画面。[OriginGame 场景](../../../Projects/OriginGame/Assets/Scenes/origin.scene.json)

## 方案选择

| 方案 | 对首版的影响 |
| --- | --- |
| 主窗口画场景，Dear ImGui 叠加层级树、属性面板、Asset Browser 和工具栏（采用） | 一套窗口事件、一条 GPU 命令提交流程。能用一次真实输入验证场景移动、编辑历史和呈现，所需新增渲染能力集中在场景完成后的 UI 绘制。 |
| 场景渲染到离屏纹理，再嵌入可停靠面板 | 适合后续多视口。首版就需要管理离屏目标、纹理寿命、面板缩放和输入坐标映射。可停靠视口和变换 Gizmo 放在后续迭代。 |

## 入口与接入边界

- 增加显式交互入口 `PanguEditor --project <Project.toml> --edit-scene [<场景逻辑路径>]`。省略场景路径时进入项目并显示 Asset Browser，指定路径时直接打开该场景。直接启动与从 Asset Browser 双击共用场景打开规则。Editor 从项目 `Assets/` 下发现的作者文档解析 Scene 和 Prefab 身份，复用路径规范化、schema 读取及项目组件准备。现有 `--play-scene` 继续用于无窗口的一帧冒烟，单独的 `--project` 仍按原有项目激活契约执行。[宿主入口](../../../Source/Runtime/ProjectHost/Main.cpp) · [场景启动](../../../Source/Runtime/ProjectHost/ProjectLaunch.cpp)
- 交互入口在主线程持有一个窗口、一个 Renderer 会话、一个 `SceneWorkspace` 和一个 `ScenePlaySession`。窗口持续处理鼠标、键盘、文字输入、焦点、缩放与关闭事件。工具栏提供保存、撤销、Play 和 Stop。作者可以从 Asset Browser 打开和切换场景，每次编辑一个场景。
- Dear ImGui 从上游 `ocornut/imgui` 作为独立 ThirdParty 依赖引入，固定标签 `v1.93.1-docking` 对应的提交 `144727fad6ded3055d388dadc4072c9c25ee1891`。Windows Editor 私有链接同一版本的核心与 Win32 输入后端。首版场景直接绘制到主窗口，主窗口内的层级树、属性面板和 Asset Browser 支持拖动停靠和合并为标签页，默认左侧层级树、右侧属性面板、底部 Asset Browser。布局保存在当前用户的编辑器设置中，重新打开时恢复。调整布局只更新用户设置。[上游标签](https://github.com/ocornut/imgui/releases/tag/v1.93.1-docking) · [ThirdParty 接入约定](../../../wiki/foundation/third-party.md)
- 接入时参考同一标签的官方 Win32 + DirectX 12 示例，核对窗口消息转发、每帧 UI 调用顺序及关闭时的资源释放。交换链和帧提交由引擎现有 Renderer 管理。[官方示例源码](https://github.com/ocornut/imgui/blob/v1.93.1-docking/examples/example_win32_directx12/main.cpp)

## Asset Browser（资源浏览器）

首版的五个区域为工具栏、场景区域、层级树、属性面板和 Asset Browser。打开项目或手动刷新时，浏览器扫描 `Assets/` 下首版支持的场景、Prefab、网格和纹理，按逻辑目录展示。项目清单已声明但磁盘文件缺失的条目标记为“文件缺失”。搜索框按名称或逻辑路径检索整个 `Assets/` 中的已发现资源，结果显示类型和逻辑路径；清空搜索后恢复原浏览目录。

右侧属性面板跟随单击选择。选场景节点时显示其属性，选资源时显示只读类型和逻辑路径。单击场景资产只查看信息，双击才打开。首版提供浏览、搜索、定位与打开场景，资源导入、改名、移动、删除及拖入场景留待后续。

双击有效且 `AssetId` 唯一的 `.scene.json` 即可打开编辑，包括未列入 `Project.toml` 的场景。若多个作者文档声明相同的 `AssetId`，尝试打开冲突场景时列出该 ID 和冲突文件的逻辑路径，保留当前编辑状态。浏览与打开均不改写清单，Cook 和部署遵循既有项目规则。[OriginGame 项目清单](../../../Projects/OriginGame/Project.toml)

编辑模式下，双击当前场景会将焦点交回编辑视图。双击另一个场景时，若当前作者文档已修改，提示保存、放弃或取消。选择“放弃”后，只有新场景成功打开才丢弃旧编辑；若目标读取失败或身份冲突，显示诊断，保留旧文档的未保存内容、脏标记、选择和撤销历史。取消切换或保存失败也保留原编辑。PIE 期间可浏览和搜索，尝试打开另一场景时提示先 Stop，当前试玩继续。

### 项目资产清单与 Cook

首版保留 `Project.toml` 的 `[assets]`。构建工具根据 `meshes`、`baseColorTextures` 选择要转换的网格和纹理，根据 `scenes`、`prefabs` 的身份和路径烹制场景，可选的 `sceneSchema` 提供项目字段描述。原始文件按既有规则部署；Game 加载编译资源时还需要对应产物及运行清单中的映射。[场景 Cook 契约](../../../wiki/runtime/ecs.md) · [场景产物加载](../../../Source/Runtime/ProjectHost/GameSceneRecipe.h)

后续改造 Cook 时，清单将以发布场景和显式额外包含项为主，构建工具从发布场景递归收集引用的 Prefab、网格和纹理。OriginGame 的 `RetainedScene` 通过字符串加载 `Meshes/right-panel.gltf`，这类无法从场景引用推导的资源仍需显式纳入。届时单独迁移 `sceneSchema` 的配置职责。[OriginGame 动态资源加载](../../../Projects/OriginGame/Source/OriginGame/RetainedScene.cpp)

### 预览所需的编译资源

只要场景文档有效且身份唯一，Editor 就能打开它。若引用的网格或纹理缺少编译产物或运行清单映射，层级树、属性编辑、撤销和保存仍可用。场景区域显示缺少的资源类型和逻辑路径，例如“预览需要已编译的纹理 `Textures/door.png`”。作者按现有项目规则声明并构建该资源后，重新打开场景即可预览。若所需资源和映射均已就绪，未登记的场景首次打开时即可显示画面。打开场景本身不触发 Cook。

## 一帧如何显示

Editor 处理输入并提交已确认的编辑，按当前模式借用预览或试玩 World，将其通过 Application 的 World 与 RenderScene 桥接同步到对应场景。预览与试玩各自拥有独立的场景绑定，首次绑定与设备重开复用项目已编译的网格、纹理和 Shader 配置。文档中的位置变化走 World 增量同步。[WorldRenderScene](../../../Source/Runtime/Application/Public/WorldRenderScene.h)

Renderer 负责在同一交换链图像上先画场景、再以像素裁剪和透明混合画 UI，最后呈现一次。Editor 将 ImGui 绘制数据转换为帧内借用的顶点、索引、裁剪矩形和绘制范围。首版只需要字体图集纹理。ImGui 类型和可执行回调留在 Editor 边界，Renderer 掌握资源上传、GPU 完成前的存储寿命和交换链状态。已有场景调用走原有单次呈现路径。窗口调整大小后同时更新绘制区域、鼠标坐标与 UI 缩放。最小化暂停呈现，恢复窗口重新绘制。没有可绘制场景但图形设备可用时，仍显示面板和内容诊断。[RendererSession](../../../Source/Runtime/Renderer/Public/RendererSession.h)

## 位置编辑与磁盘行为

- **选择。** 层级树展示当前文档中的节点与 Prefab 放置，按合成结果展开。界面保留根文档、放置路径和节点的稳定身份。刷新、撤销及 Stop 后据此恢复选择，目标已消失时清空属性。OriginGame 将原 `Right` 节点改名为 `SlidingDoor`，沿用已有节点 ID、初始位置和子 Prefab 放置。`Left` 与 `SlidingDoor` 的子放置引用同一份 Panel Prefab。
- **修改。** 对有局部变换字段的选中节点显示 XYZ。只读其余矩阵分量，确认时只替换平移分量。输入中的临时文本由面板持有，Enter 提交一次有限数值的变更，Escape 取消。失焦取消未确认的输入。值未变时跳过事务。没有该字段的节点显示只读信息。修改当前场景中的 Prefab 子节点时，按放置路径向当前场景写字段覆盖，源 Prefab 由其作者文档持有。[场景编辑接口](../../../Source/Editor/SceneEditor/Core/SceneWorkspace.h)
- **预览与保存。** 每次确认使用一笔 `EditTransaction`，由 `SceneWorkspace::Apply` 或 `Undo` 通知已有预览刷新。工具栏根据 `IsDirty` 显示修改状态。保存用 `Save` 写当前作者文档，失败时保留内存编辑与错误信息。关闭有未保存修改的文档时提供保存、放弃和取消，保存失败保持窗口打开。首版使用现有文档编码。[SceneGraph 编辑契约](2026-12-12-ecs-scene-graph-design.md)

## 引擎、编辑工具与项目玩法的职责

| 归属 | 首版职责 | 以滑动门为例 |
| --- | --- | --- |
| 引擎 Runtime | 管理 World、场景实例、层级与变换，提供推进 World、同步渲染场景及呈现一帧的能力。 | 局部位置变化后，更新子节点的世界变换，绘制新位置。 |
| 引擎 Editor | 管理作者文档、选择、属性、编辑事务和保存，创建与停止独立 Play World，管理编辑输入和最终画面。 | 作者确认 X 后写入一笔可撤销事务。Stop 后显示原编辑文档的预览。 |
| 项目游戏模块与内容 | 定义游戏对象的行为、触发条件和参数，向参与游戏模拟的 World 登记所需组件与系统。 | OriginGame 的 `Door` 组件配置滑动距离与速度，项目系统按组件识别门，节点改名后仍可交互。 |

OriginGame 在场景文件中给 `SlidingDoor` 挂载 `Door` 组件，开关规则写在 `Projects/OriginGame/Source/OriginGame/Door.cpp`。作者设定的局部位置是关门位置。游戏取得输入焦点后，每按一次 `E` 切换开关目标，门按配置速度沿局部 X 轴滑动，途中再次按键则从当前位置反向。每个游戏 World 持有自己的方向和进度。属性面板首版提供局部位置 XYZ 编辑。

**首版接入建议。** 独立 Game 和 Editor Play 在各自的 World 中使用同一份项目玩法登记与更新逻辑。首个用例采用项目侧 ECS 系统，宿主按帧提供时间并推进相应 World，编辑预览只反映作者内容。每个模拟步执行一次玩法，绘制额外视图不会重复推进。项目玩法更新只依赖模拟所需的数据，可以在无窗口测试中运行。

现有引擎 `GameEntry::Frame` 将图形帧转交给项目。OriginGame 的 `Game::Frame` 还包含示例场景选择后的绘制分派和呈现观察。独立 Game 可以继续使用该回调，Editor 自行组织场景、UI 和最终呈现。若某条项目规则已经写在图形帧回调中且需要参与试玩，将这条规则提取为两端共用的项目逻辑。具体接入接口依首个用例确定。[引擎转发入口](../../../Source/Runtime/Application/Private/GameEntry.cpp) · [OriginGame 帧回调](../../../Projects/OriginGame/Source/OriginGame/OriginGameModule.cpp)

## 试玩与故障处理

编辑器进程在整个 Play / Stop 周期内持有编辑 World。每次 Play 都从工作区当前已提交的内容创建新的 Play World。项目玩法的可变状态由该 World 持有，例如门的开启进度存放在门实体的组件中，随试玩 World 一起释放。编辑器与试玩共享进程级故障边界。

Play 成功后，场景取得游戏输入焦点。点击工具栏或编辑面板时由编辑器接收该次点击及后续输入，点击场景可将焦点交回游戏。用于取回焦点的第一次鼠标按下及配对释放由编辑器消费，后续点击才交给游戏。游戏持有焦点时按 `Esc`，编辑器释放游戏的鼠标捕获并收回键盘焦点，Play World 继续推进。Stop 主动结束试玩。焦点转移或窗口失焦时清除游戏侧已按下的键和鼠标按钮，避免回到场景时延续先前的输入。

Play 在编辑线程提交 `RequestPlay`，在安全点执行 `PumpPlay`。成功后显示并推进独立的 Play World，隐藏编辑输入或置为只读，Stop 仍可用。试玩从工作区中已确认的内容加载，包括未存盘的改动。启动失败时继续显示编辑预览，从场景报告中展示文档、相关节点或字段以及原因。Stop 先结束当前帧借用，解除试玩渲染绑定，再通过 `StopPlay` 退休试玩 World 并切回预览。遇到 Busy 时保留待停止状态并按现有宿主约定重试。关闭期间依次排空试玩、编辑预览、渲染资源和窗口。[ScenePlaySession](../../../Source/Editor/SceneEditor/Core/ScenePlaySession.h)

试玩时关闭编辑器主窗口，若作者文档有未保存编辑，先暂停模拟并显示保存、放弃、取消提示。保存只写作者文档。取消关闭或保存失败时保留本次 Play World，从原进度恢复，输入焦点回到编辑器，对话框停留时间不计入模拟步长。保存成功或明确放弃后才结束试玩并退出。作者文档干净时可直接结束试玩并关闭；单纯的开门进度或面板布局调整不会触发场景保存提示。

## 实施顺序与验收

1. **窗口与画面。** Windows D3D12 真实 Editor 从项目清单打开 OriginGame 场景并连续呈现。检查左右面板及编辑 UI 在同一帧可见，调整窗口大小后仍可点击树项，最小化恢复后继续呈现。拖动属性面板并重开 Editor，检查停靠布局恢复、场景仍可见且文档未被标脏。从未指定场景的交互入口启动，在 Asset Browser 找到并打开 `Scenes/origin.scene.json`。保留既有普通 Game 呈现与无窗口 Editor 冒烟覆盖。
2. **选中、修改、撤销、保存。** 使用可写的 OriginGame 验收副本。选中 `SlidingDoor`，修改 X 后核对右侧几何位置、左侧几何位置及矩阵的其余分量。一次撤销恢复原值。再次修改、保存并重开，作者文档和画面都应呈现新值，共享 Prefab 文件内容一致。另用带局部变换的 Prefab 节点验证同源双放置中只有被编辑的一次产生覆盖。覆盖非法输入、取消输入和保存失败。
3. **项目玩法与 Play 隔离。** 在独立 Game 和 Editor Play 中输入相同的 `E` 按键序列并推进相同步长，核对滑动门的位移、途中反向时的位置连续性和左侧面板的位置。另给可写副本中的门改名，验证项目系统仍按 `Door` 组件识别它。另在 Editor 提交尚未保存的位置，从该值启动试玩，观察项目规则驱动画面变化。Stop 后编辑值回到开始试玩时的值，选择、脏状态及原有撤销仍有效。在同一编辑器进程中再次 Play，核对初始位置仍为未保存的编辑值，经历相同模拟步数后位移与第一次一致。核对 `Esc` 后首次点击只取回焦点。门移动途中关闭主窗口，停留数秒再取消，检查仍在同一次试玩且位置连续。保存并关闭后重开，核对作者位置；另测保存失败保留试玩、内容冲突阻止 Play、部分预览仍可读以及关闭时释放借用。

4. **资源发现与场景切换。** 在可写项目副本的 `Assets/` 下新增未登记的纹理和具有独立 `AssetId` 的场景。刷新后跨目录搜索、单击查看类型和路径、清空搜索恢复目录，并双击打开该场景；核对 `Project.toml` 的内容。再复制一份同 ID 场景，核对诊断列出的两个路径。对带有未保存编辑的原场景分别验证保存、放弃和取消；选放弃后打开损坏或同 ID 的目标，核对原编辑值、脏标记、选择和撤销。覆盖保存失败、已声明文件缺失，以及 PIE 中可搜索但切换需先 Stop。

5. **预览缺少编译资源。** 在可写副本中新建未登记的有效场景，引用已有源文件但尚未转换的 `Textures/door.png`。双击打开后核对场景区域提示的类型和路径，修改节点位置并保存。声明并构建该纹理，保持场景未登记，重新打开，核对纹理和已保存的位置均正常显示。另用资源齐备的未登记场景验证首次打开即可呈现。

Windows 首版以真实键鼠操作和最终窗口画面覆盖上述核心流程，数据语义复用现有 SceneEditing 测试，回归夹具写入测试所属 BuildRoot。Ubuntu 与 macOS 在后续接入本机窗口、输入与图形后独立验收。首版保留这两个平台既有的桌面 Editor 构建与无窗口入口。具体 C++ 类型名称、着色器文件组织、面板尺寸及自动化输入方式在实施计划中确定。[测试维护规范](../../../Tests/README.md)
