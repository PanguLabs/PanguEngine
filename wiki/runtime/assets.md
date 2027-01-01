# 资产系统

> Partially Frozen · 2027-01-01 · [资产域与 Cook](../decisions/0041-asset-domains-and-cook.md)、[加载与驻留](../decisions/0042-asset-loading-and-residency.md)已确认。

**首版基线**　阶段 0–6 已完成（Completed），对应 `main` 提交 `b806e281`。各平台的验收范围见[阶段六交接](../../docs/superpowers/plans/2026-12-30-asset-stage-six.md#阶段六交接)。阶段 7、8 暂缓（Deferred），保留现有扩展边界、设计提案与验收要求。出现实际项目需求或可测量的性能瓶颈时，按[阶段路线图](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#专项依赖与验收范围)重新评审相关扩展。

阶段 1 的磁盘扫描、产品声明、域检查、依赖图、诊断和可重建分析缓存已接入宿主工具与桌面编辑器的内部适配。阶段 2 已接入通用 DDC 和显式内建 Cook，交接复核通过的分域产品候选、成员表和工具侧输入清单。阶段 3 将同轮校验后的候选分域发布，桌面 Game 和移动包共用固定启动来源。阶段 4 已接入共享 CPU 产品、整块调度与宿主安全点更新。阶段 5 已在 OriginGame 隔离副本中接入 Renderer 上传、更新和设备恢复。阶段 6 已接入编辑器工作区视图和正式项目。资产配置由项目策略提供，Game 不从历史表或作者源恢复缺失的发布入口。[阶段 6 实施记录](../../docs/superpowers/plans/2026-12-30-asset-stage-six.md#执行记录) · [阶段 5 验收记录](../../docs/superpowers/plans/2026-12-29-asset-stage-five.md#执行记录) · [阶段 4 验收与交接](../../docs/superpowers/plans/2026-12-28-asset-stage-four.md#验收记录与交接) · [阶段 3 验收与交接](../../docs/superpowers/plans/2026-12-27-asset-stage-three.md#验收记录与交接) · [阶段 2 验收](../../docs/superpowers/plans/2026-12-27-asset-stage-two.md#阶段验收记录) · [AssetTools](../../Source/Developer/AssetTools/README.md) · [阶段 1 验收](../../docs/superpowers/plans/2026-12-26-asset-stage-one.md)

[设计规格](../../docs/superpowers/specs/2026-12-25-asset-system-design.md) · [编辑器](asset-editor.md) · [任务](../core/task-system.md) · [缓存](../foundation/derived-data-cache.md) · [I/O](io-system.md) · [发行](../foundation/shipping.md)

资产系统要让作者可以移动文件、复用材质、查明依赖，并让构建工具和游戏对同一个引用得出相同结论。以 OriginGame 为例，移动砖纹理后，左面板仍应显示砖纹，滑动门仍应使用自己的瓷砖材质。损坏的纹理应能追溯到引用它的场景和字段。

[设计规格与迁移验收](../../docs/superpowers/specs/2026-12-25-asset-system-design.md) · [ADR-0029](../decisions/0029-asset-identity-and-catalog.md)

## 当前项目入口

| 领域 | 来源 | 构建与运行 |
| --- | --- | --- |
| [场景与 Prefab](ecs.md#场景内容与-cook) | 文档内的 AssetId 和产品引用 | 合成 Prefab，按场景产品发布 Recipe |
| [输入](input.md) | `.input` 内的 AssetId 和策略中的初始映射 | 输入索引校验成员、身份和激活顺序 |
| [渲染](rendering.md) | 外部素材的 `.meta` 与材质文档 | Forge 转换后按 Catalog 产品加载 |
| [桌面编辑器](../../Source/Editor/SceneEditor/Core/EditorAssetIndex.h) | 挂载目录的 Registry 与工作区修订 | 浏览、诊断和预览使用同一组资产身份 |

## 资产身份与自动发现（已确定）

项目配置、场景字段定义和发布协议文件的主文件名使用 PascalCase，扩展名使用小写。OriginGame 在 `AssetStage.json` 中通过 `/Game/Scenes/Origin.schema` 指定场景字段定义。`.schema` 文件使用 JSON 编码，扫描器将其识别为辅助输入。桌面宿主读取 `ProjectRun.json`，Stage 入口为 `Current.json`，项目产品目录和输入索引分别为 `Catalog.json` 和 `Input/Index.json`。发布时保留这些名称的大小写，内部路径比较仍按各自的规范化规则执行。

扫描已挂载的 `/Engine/`、`/Game/`、`/Plugins/<id>/`。外部素材先导入或显式挂载到受管资产根，禁止保存任意外部绝对路径。同名文件分属不同根时均可存在，路径不产生覆盖。只读扫描不得补写 ID。虚拟路径供定位和显示，持久引用保持 ProductId。

| 来源 | 身份与维护方式 |
| --- | --- |
| Scene、Prefab、InputMapping、Material、Import Preset | 在原生文档内保存 AssetId |
| 外部 Mesh、Texture | 在同目录的 `wall.gltf.meta`、`brick.png.meta` 等伴随文件保存 AssetId 和导入设置，移动时与源文件配对 |
| Schema、glTF 外部缓冲等构建输入 | 跟踪实际读取的文件依赖，无需为每个辅助文件生成独立资产 |

## 产品身份（已确定）

按 [ADR-0030](../decisions/0030-asset-product-identity.md)，源资产和可引用的产品分别寻址。

- **AssetId** 是全局唯一的非零 128 位源身份。Prefab 合成、源文件定位和导入操作仍按 AssetId 处理。只有构建输入的文件无需产生运行时产品。
- **ProductId = (AssetId, SubId)**。SubId 是源内唯一的 32 位无符号整数，0 指主产品，1 至 4294967295 指子产品。作者引用省略 SubId 等价于 0。目标不存在即报错，不能改取首个可用产品。Kind 用于校验，不能靠不同 Kind 复用同一编号。
- **身份保持**。路径、内容、目标平台、编码及版本不参与 ProductId。不同平台的同一纹理保留相同 ProductId。同源不同产品即使类型和内容相同，仍能独立寻址。
- **分配与重导入**。外部资产在其 `.meta` 中持久化子产品映射和分配进度。移动、重排和可可靠匹配的重导入保留编号。新增产品取得新编号，删除后不复用，耗尽时报错。改名、缺名或重复导致匹配不确定时，须由作者确认，禁止按序号、名称或路径猜测。扫描、Cook 和 CI 只读这些记录。跨分支同号异物须结合共同基线和双方引用修复，不能证明归属时停止自动改写。

原生文档使用 JSON，按领域采用 `.scene`、`.prefab`、`.material`、`.input` 和 `.importpreset`。统一身份、版本与标签契约。每个资产可引用一个无继承的构建期预设。按导入器、项目、预设、单资产与单资产平台覆盖顺序求最终值。标签支持精确和层级匹配，默认仅用于工具链。原生作者文档、外部伴随文件与领域二进制产品分开版本化。

### 资产域与引用权限

每个根属于明确的资产域。Registry 内部执行同一份 C++ 规则，供 Editor、Cook 和 CI 调用。代码链接、资产可见性、挂载、交付和代码激活分别判断。下表跨域直接引用要求目标已挂载或由合法外部声明描述，同域仍检查类型、作用域和环。

| 引用者 | Engine | Engine Plugin | Project | Project Plugin | DLC |
| --- | --- | --- | --- | --- | --- |
| Engine | 同域 | 禁止 | 禁止 | 禁止 | 禁止 |
| Engine Plugin | 允许 | 显式直接依赖 | 禁止 | 禁止 | 禁止 |
| Project | 允许 | 已挂载 | 同域 | 已挂载 | External |
| Project Plugin | 允许 | 显式直接依赖 | 普通插件允许，可复用插件禁止 | 显式直接依赖 | External 且显式依赖 |
| DLC | 允许 | 显式直接依赖 | 允许 | 显式直接依赖 | 显式直接依赖 |

DLC 是交付角色。表中 DLC 一行仅表示交付时的额外限制，先按原 Owner 判定，再与 DLC 规则取交集。Engine Plugin 作为 DLC 也不能反向依赖项目，Engine 补充产品仍遵守 Engine 域权限。

跨 Plugin 权限不传递，可复用 Plugin 还要验证其传递内容闭包未引入项目专属内容。Plugin.toml 声明资产根、可用范围、必需和可选直接依赖。必需项未启用或缺失时报错；可选项不自动启用，不允许无条件 Hard + Local 依赖。工具资产限工具，Editor 资产限编辑器，运行时资产可用于两者。源码 Plugin 的编译依赖仍由 CMake 决定。

### 四种图

| 图 | 边的含义 | 检查 |
| --- | --- | --- |
| Reference | 带字段位置和策略的逻辑引用 | 禁止纯 Hard 环和 Hard 自引用；允许含 Soft 的环。Prefab 递归单独禁止 |
| Build | 实际读取输入或前序构建产物 | 任务必须无环，按实际输入失效 |
| Load | 到达 Ready 前的等待 | 所有等待关系无环，Worker 禁止阻塞等待其他产品 |
| Ownership | 持有者到被保活记录 | 强持有必须无环，弱观察不形成保活边 |

缺席提供方由 Cook 前可用的[外部产品声明](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#未安装的外部产品)定位，使用声明中的 Owner 校验直接引用权限。场景的网格和材质默认按 Soft + Local + Runtime 解析，材质必需纹理默认按 Hard + Local + Runtime 解析。显式 Hard 必须完成 CPU 加载，无窗口模式也不例外。

`AssetRef<T>` 只提供身份与解析。`AssetReferencePolicy` 描述一个引用位置的三个策略维度。`AssetDependency` 把目标 ProductId、期望 Kind 和生效策略绑定到来源字段。同一目标可以被不同位置以不同策略使用。Hard/Soft 决定是否等待，Local/External 决定交付归属，Runtime/EditorOnly 决定作用范围。字段 Schema 提供默认值。Runtime Local 的 Hard 和 Soft 都进入正式闭包，External 不自动打包，EditorOnly 不进入 Game。用户明确标记的入口、初始输入、必要引擎默认资产与 AlwaysCook 规则共同选根。依赖命中排除项时报告完整链。全局身份冲突始终阻断；其他不在闭包中的局部错误只进入诊断和全量 CI。

## 两种派生视图（Draft）

可重建作者索引记录路径、设置、引用位置、反向边和问题。每个内容 Owner 独立生成裁剪后的 Catalog。Asset Manager 在挂载时形成统一内存索引，交付归属见[正式发行](../foundation/shipping.md)。

| 概念 | 身份与有效范围 | 变更规则 |
| --- | --- | --- |
| 资产 | 全局非零 128 位 AssetId，跨种类唯一，Kind 校验用途 | 改名、搬移、重导入保留 ID。复制为独立资产分配新 ID。禁止把旧 ID 改作另一种资产 |
| 产品引用 | ProductId 加字段要求的 Kind | 路径用于查找、入口和诊断。场景节点、放置、动作和组件 ID 仍在各自的命名空间 |
| 构建产品 | ProductId 和目标配置 | 版本、导入设置和实际输入决定是否重建。内容相同的两个产品仍有独立身份 |
| 已加载数据 | 管理器域与完整 ProductId | 同一宿主内所有 World 共用一条稳定记录，更新成功后统一看到当前内容 |
| 渲染资源 | RenderScene 内的逻辑句柄与设备相关对象 | Renderer 负责共享、上传、设备恢复和 GPU 安全回收。句柄不进入源文件或 Recipe |

## 作者索引与构建数据库

按 [ADR-0031](../decisions/0031-asset-registry-and-database.md) 区分查询和持久化。工具端名称中的 Registry 指项目资产索引，独立于 Module 注册事务和反射目录。

| 数据 | 所有者和写入时机 | 使用者 | 缺失时的行为 |
| --- | --- | --- | --- |
| 作者源、伴随文件、项目策略 | 作者通过编辑、导入或迁移写入 | 扫描器、导入器和 Cook | 报告缺失或冲突，缓存不得补造身份 |
| Asset Registry | 进程内按项目构建的不可变索引，每次刷新生成新视图 | 编辑器查询、构建规划和诊断 | 从磁盘建立，可在无构建目录时浏览 |
| Asset Database | 宿主构建工具在本地 BuildRoot 写入的源分析、依赖和发布状态快照 | 构建工具、同宿主同配置的编辑器 | 重新分析，可继续查询 DDC |
| Derived Data Cache（DDC） | 构建工具在整项任务输出校验通过后写入的结果描述 | 构建规划器 | 未找到可验证结果时重新执行任务 |
| Content-addressable Storage（CAS） | 构建工具按 ContentHash 保存的不可变内容 | 构建工具与发布器 | 缺失或损坏时对应结果不可复用 |
| Catalog | 发布事务固定的目标产品清单 | 宿主共享的 Asset Manager | 新模式缺失时拒绝打开该版本 |

### 共享规则

[AssetTools](../../Source/Developer/AssetTools/) 的纯 C++ 工具代码负责路径归一、源身份与产品映射、依赖提取、索引构造和校验。分别编入宿主 PanguBuildTool 和桌面 SceneEditor Core，复用现有领域解析器。构建工具无需链接编辑器，游戏和 Runtime/Asset 无需读取作者数据库。现有 EditorAssetIndex 作为浏览适配层。Asset Database 封装在 Registry 的实现中。编辑器和构建规划器通过相同的刷新、查询和诊断入口工作，不直接解析数据库或依赖其磁盘布局。

构建输入以磁盘为准。编辑器按文档修订号在磁盘视图上替换已编辑文档的出站引用，得到预览视图。未保存内容不进入磁盘缓存或正式 Cook。删除检查取磁盘与编辑视图引用的并集，避免尚未保存的移除操作掩盖磁盘引用。

### 查询与快照

- 按规范逻辑键查找文件，按 AssetId 查找源，按完整 ProductId 查找产品及其来源。支持 Kind、名称与状态过滤。重复身份保留全部冲突位置，不按扫描先后选择胜者。
- 查询直接依赖、直接引用者和传递影响范围时明确关系类别。保留字段、放置、覆盖和 URI 等来源位置。列表按规范键、身份及来源位置稳定排序，避免线程完成顺序影响诊断。
- 一次查询只使用一个快照。读者持有快照期间可继续读取旧结果。异步操作携带原修订号，执行写操作前重新核对磁盘和编辑版本。旧浏览接口的借用仍只保证到下一次成功刷新。
- 扫描完整性与资产有效性分开表达。完整扫描可以报告坏文件，便于定位并修复。根不可读或枚举中断时保留上次视图并标明过期。依赖不完整时禁止据此判定资产可安全删除。正式交付须通过全局不变量和所选闭包校验。

## 构建缓存与内容存储

[DerivedDataCache](../foundation/derived-data-cache.md) 统一查询和提交通用命名值。Asset Builder 按当前项目输出计划绑定身份，缓存库不认识 ProductId。Engine 产物按需构建，项目私有结果严格隔离。Asset Database 记录可重建分析，并随阶段 3 的桌面交付记录最近发布状态。

| 标识 | 作用和范围 | 变化条件 |
| --- | --- | --- |
| AssetId | 源资产 | 独立复制时新分配 |
| ProductId | 资产内可引用的产品 | 更换来源或 SubId |
| ChunkId | 给定读取批次内可独立读取的块 | 由产品、块用途和序号等决定，允许同一块在新版拥有不同内容 |
| BuildKey | 决定一次构建任务的完整输入和处理规则 | 输入、输出计划或影响结果的工具与目标配置改变 |
| ContentHash | 包级压缩前的独立块内容 | 按已经完成领域编码的字节计算，作为 CAS 地址和分发复用依据 |
| ContainerId | 当前发布版本内的物理容器 | 由布局分配，不能用来判定跨版本内容是否相同 |
例如修改 tile 纹理时，原有 ProductId 和主块 ChunkId 保持不变。像素变化触发新的构建任务；若目标编码后的字节仍相同，则复用 CAS 内容，分发端无需为该块重复传输原始字节。新版仍需核对目录、依赖和物理布局。

Builder 对持久字节的确定性负责。GeometryTF 由宿主构建树中的 Forge 写入器在序列化时置零加载器会重建的指针占位，补丁指纹进入网格构建键。Pangu 只读校验候选并对完整字节计算摘要，不事后改写产物。不得以忽略差异区段的摘要代替确定性，也不得改写 The Forge 子模块。详见[阶段 0 验证](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#阶段-0-接入验证)。

## 导入器与构建器

按 [ADR-0032](../decisions/0032-asset-importer-and-builder.md) 划分处理阶段。一个工具可以实现多个阶段，业务类型无需继承统一的资产基类。独立 Plugin 宿主进程与通信协议留到阶段 7 验证。

| 参与方 | 输入与输出 | 权限和边界 |
| --- | --- | --- |
| 宿主工具与编辑器共享的注册逻辑 | 汇总内建描述和项目请求的工具描述，建立本次操作固定的类型与处理器表 | 校验身份、支持版本、来源和冲突。与按项目内容建立的 Asset Registry 分开 |
| Asset Importer | 解析源、设置与辅助文件，报告源引用、构建输入、候选产品及诊断 | 只读分析。显式导入时由编辑器或命令行宿主确认身份并写入元数据 |
| 构建规划器 | 绑定 ProductId、检查依赖、选择目标 Builder、计算增量键 | 统一管理任务顺序、缓存和发布。任何处理器均不得自行递归发起项目构建 |
| Asset Builder | 读取冻结输入，按目标配置产生暂存成员和实际依赖记录 | 无权补号、改写源文件、更新数据库或发布目录 |
| 运行时 Loader | 领域 Module 在声明事务中贡献工厂和类型描述，各宿主独立取得 Loader 实例 | 声明本身不持有永久 ModuleUse；执行、载荷和析构受相应保护，不能加载宿主工具 |

### 内建路径和扩展路径

Scene 与 Prefab 复用领域解析和合成，只有场景输出 Recipe。输入映射逐个 Cook，输入索引由宿主在成员完成后汇总。glTF、PNG 复用 Forge 工具。阶段 2 的 PanguBuildTool 通过显式 `cook-builtin --request <request.json>` 启动这条路径。正式测试提供可执行 [v1 请求夹具](../../Tests/BuildTools/PanguBuildTool/BuiltinCookIntegrationTests.cpp)。

源码 Plugin 可以只贡献宿主工具。项目选择工具、链接运行时 Module、启用编辑器界面和挂载内容目录是独立行为。Android 与 iOS 的导入和构建在对应开发宿主执行，目标平台、编码与能力作为明确输入传递。工具侧不装载目标库，不要求启动窗口、World、Renderer 或 Game。

### 身份与兼容性

源格式、产品 Kind、Importer 和 Builder 分别使用稳定的名称。自定义名称包含 Plugin ID，显示名称、文件路径和编译产物名不参与身份。Kind 约束消费方式，ProductId 定位具体产品。工具协议、源格式、导入设置、处理算法和产品编码分开版本化。缓存失效不能改变已保存的 SubId。

Editor 和 Cook 对同一项目选择同一套处理器。缺失或冲突时给出提供方与资产位置，禁止按枚举顺序抢占。运行时按产品契约解码，无需安装导入器。具体示例和失败行为见[自定义资产与源码 Plugin](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#自定义资产与源码-plugin)。

## 数据流和依赖方向

```mermaid
flowchart LR
  P[项目策略、原生文档与外部资产及其 .meta] --> I[扫描与 Asset Registry]
  DB[宿主本地 Asset Database] -.校验后复用.-> I
  T[内建处理器与项目选择的宿主工具] -->|Importer 分析| I
  I --> P1[构建规划]
  P1 -->|BuildKey 与输出计划| AC[DerivedDataCache]
  AC -->|未命中| C[领域 Cook]
  T -->|Builder| C
  C -->|提交无关业务身份的值| AC
  AC -->|已验证结果| S[暂存并校验]
  C -->|缓存不可用时直接暂存| S
  S --> D[Catalog 与 CompiledAssets]
  D -.发布成功后更新项目状态.-> I
  D --> A[EngineHost 内共享的 Asset Manager]
  A --> W[场景 Loader 与 World]
  A --> M[输入映射加载]
  A --> B[Application 资源解析]
  W --> B
  B --> R[Renderer 与 Forge]
  I --> E[SceneEditor Core]
  E -->|内存合成| W
```

图中箭头表示数据流。Runtime/Task 与 Runtime/Asset 为独立 Runtime Module。IO Dispatcher 首版可在 Asset 内部实现。Editor、Shader 工具和 Cook 按需链接宿主静态库，Game 无 DDC 或导入器依赖。

- **Foundation** 只承载无领域依赖的值和通用路径规则。资产身份值可在这里共享，场景和输入用显式适配保留强类型。无需通用 Object 基类、GC 或全局注册表。
- **宿主工具**由 PanguBuildTool 组织扫描、依赖分析、增量决策和部署。纯 C++ 格式与校验代码分别编进宿主工具和目标端，沿用 Scene Cook 的跨编译边界。ForgeAssetPipeline 处理网格和纹理。CMake 接线并传递目标参数，按消费者或显式命令触发。
- **Runtime/Asset** 提供数据契约、目录和管理器，使用 Foundation、Task 与必要的 Module 寿命保护。由宿主显式装配，禁止反向依赖 ECS、Input、Renderer、Window、Editor、Forge 或导入器。
- **领域 Loader** 由消费领域注册。ECS 与 Input 提供 CPU 解码；渲染资产在无设备条件下也能完成 CPU 准备。Application 协调 Renderer 的独立 GPU 就绪。
- **SceneEditor Core** 维护项目索引、文档与事务，Frontend 只提交操作和展示诊断。PIE 按启动时的文档和映射创建独立 World，默认与预览共用资产管理器及活动目录。

资源依赖分为构建时读取的输入和运行时必须可解析的产品。Prefab、Schema、glTF 外部缓冲属于前者，材质使用的纹理属于后者。两种关系可以同时存在，构建失效按实际读取内容传播，运行时保留按产品引用传播。只记录 ID 的场景无需因纹理像素变化重新编码。

## 数据块与存储后端

按 [IO System](io-system.md) 的整块接口读取。运行时只选当前记录。逻辑 ChunkId、内容摘要和物理容器各司其职，禁止仅凭 ChunkId 跨读取批次共享不同数据。

## 发布目录与产品包

Cook 生成按域独立的产品表、依赖与块描述，宿主挂载前检查所有候选。每个 ProductId 只能有一个当前有效来源。基础包与 DLC 的冗余副本通过 [Shipping](../foundation/shipping.md) 规则消解。目录格式示例见[发布规格](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#发布格式和兼容入口)。

Catalog v1 按 Owner 从已复核的候选发布。`OpenDeployment` 核对入口身份、布局、Catalog 原始字节摘要、安装策略和跨域依赖，再返回持有固定来源的 `DeploymentView`。入口最多 4 MiB，每份 Catalog 最多 64 MiB。目录集合的 Product 和 Member 分别最多 262,144 条，依赖最多 1,048,576 条。JSON 字符串最多 4,096 字节，最大嵌套深度为 16，块存储为 `file`。

阶段 4 通过 `MakeAssetSource` 投影 `CatalogIndex` 及其固定读取能力。`ProductKey` 由 AssetId 和 SubId 组成。将产品键与 `BlockKind::kMain`、序号 `0` 组成 `BlockKey`，可定位产品主块。以 `Package{}`、`BlockKind::kInputIndex` 和序号 `0` 定位包级输入索引。旧 `ReadBlock` 保留独立的有界读取与长度、SHA-256 校验。Stage 宿主使用[整块调度](io-system.md#宿主统计)处理场景和输入。[阶段 3 验收与交接](../../docs/superpowers/plans/2026-12-27-asset-stage-three.md#验收记录与交接)

## 运行时资产管理

按 [ADR-0036](../decisions/0036-host-shared-asset-manager.md)，每个使用资产的 EngineHost 共享一个 Asset Manager。由 Application 的宿主装配层创建并持有，随宿主排空销毁。EngineHost 库不反向链接 Asset。访问能力显式传递，不提供进程全局查询入口。校验和资源回收沿用 [ADR-0033](../decisions/0033-runtime-asset-manager.md) 仍有效的条款。

```mermaid
flowchart TD
    Editor[编辑预览 World] --> Manager
    PIE[PIE World] --> Manager
    Preview[材质预览] --> Manager
    Manager[宿主共享 Asset Manager] --> Active[活动 Catalog]
    Manager --> Records[稳定产品记录]
    Records --> Data[当前只读载荷]
    Data --> IO[IO Dispatcher]
```

同一宿主内，World 独立持有实体、游戏状态和材质实例参数。共享的网格、纹理和材质描述只读。修改某扇门的实例颜色只改该实例。编辑共享材质源并成功重建后，管理器在安全点统一更新记录。跨 EngineHost 的运行时状态各自独立。

按 [ADR-0037](../decisions/0037-soft-asset-references-and-load-handles.md) 使用加载句柄控制请求，按 [ADR-0038](../decisions/0038-stable-asset-records.md) 维持稳定资产记录。Editor、PIE 和预览均解析同一个当前产品，不向调用方提供固定 Catalog 或历史版本参数。

### 共享加载与场景装配（阶段 4–5）

[StageSession](../../Source/Runtime/ProjectHost/StageStartup.h) 固定部署视图并持有 [HostAssets](../../Source/Runtime/Application/Public/HostAssets.h) 和启动产品句柄。宿主的同一槽位只允许一个管理器。启动预算的常驻和硬上限均为 512 MiB。应用可选登记只读观察者，在管理器排空后获得装配、启动交付、释放消费者和完成关闭四份快照。`Domain` 和 `InitialBatch` 标识创建时的宿主和来源，分组更新后按实际产品的 `LoadReport::Batch` 追踪。成功预留一次计入 `CpuReservations`，扩大、复查和拆出块不重复计数。`Decodes` 包括执行后失败的解码。

[渲染 CPU 载荷](../../Source/Runtime/Application/Public/RenderAssets.h) 仅在对应的 `AssetBorrow` 有效期间可读。网格提供 Draw、索引、小端 float3 位置和 half2 UV 字节视图。纹理提供宽高和单层 RGBA8 sRGB 像素。材质保留 BaseColor 身份，Hard 子纹理受父版本保护，Soft 只保留引用。

Stage 场景在启动时将 Recipe 的引用序号还原为完整产品身份。内置 `SceneRenderable` 的 Mesh 和 Material 默认 Soft、Local、Runtime，显式 Hard 由 CPU 加载器装配。材质的必需基色默认 Hard、Local、Runtime。内置字段策略计入场景和 Prefab 的分析缓存指纹。无窗口加载不会触发 GPU 创建。首次可见时，[Application](../../Source/Runtime/Application/Private/RenderAssetBinding.cpp) 按 World 申请资源，在当前场景按产品和用途共享设备槽。每个 World 只撤销自己的请求。

`StageSession::Refresh` 在宿主帧间复核启动契约和输入集合。各依赖组独立接纳。组内所有可见场景准备成功后，设备绑定和 CPU 版本一同提交。混合批次下取每个产品最近接纳的来源，设备恢复通过 `ReopenBlock` 重读和校验。只换批次不增加内容修订号。旧借用、在途上传和已提交绘制分别按各自寿命释放。

已显示的视图遇到必需资源的可恢复错误时暂停同步，恢复时使用最新的 World。显式同源重试需要匹配的失败报告，排队等待者加入同一次尝试。预算和读取槽不足时按 Hard 闭包尚需的额度和槽位判断是否重新申请。只有部署声明的可选 Soft 纹理在未安装或读取失败时可以显示常驻基色。原引用与失败报告保留，必需项的失败优先报告。原件在所有相关场景完成 GPU 准备后才解除替代。

[UpdateParticipant](../../Source/Runtime/Asset/Public/AssetUpdate.h) 只在 Prepare 期间借用候选。失败方自行清理，成功准备的参与方只能得到一次 Commit 或 Abort。组回滚按准备逆序撤销。Commit 不可失败或回调管理器，整组可见后才 Notify，通知失败单独报告。旧借用继续使用旧子版本，提交时复查预算。

### 调度和事务归属

Asset Manager 对产品加载的最终结果负责。它合并产品请求、维护 Hard 等待图，向 IO 提交块请求并向 Task 提交解码工作。宿主同步接管由管理器限于目标产品及其前置。IO 只聚合块读取，Task 只推进 CPU 前置。执行方报告进度和终态，不反向管理产品。

同一管理器内部协调资产接纳、Provider 来源切换和热更新。Editor、DLC 与目录刷新提交候选及原因，领域决定必要准备和兼容性。共享同一条按依赖组提交的路径，不能各自修改当前记录。卸载和取消见[挂载状态机](../../docs/superpowers/specs/2026-12-26-shipping-design.md#内容挂载状态机)。

### 校验和恢复来源

目录验证成员和依赖。管理器核对类型和预算。Dispatcher 每次物理读取校验一次逻辑块。Loader 校验领域格式，Renderer 校验设备条件。CPU Ready 要求解码、必需 CPU 依赖和 Finalize 完成。GPU Ready 由 Renderer 独立报告。

Application 将可重开来源与已提交的资源内容绑定。Renderer 按逻辑资源和用途持有当前设备对象，热重载时更新所有引用该产品的活动绑定。设备重开时从最近成功提交的来源恢复，不能借助改变全局路径选择版本。失败的候选不得成为恢复来源。

CPU 预算区分常驻目标、替换时允许的额外峰值和不可突破的硬上限。超限不破坏旧绑定。仅在占用、限额、旧载荷的借用或上传状态或绑定要求变化后重试。配置与验收示例见[预算规则](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#cpu-预算与缓存)。

### 身份、所有权和借用

| 类型 | 所有权和线程契约 |
| --- | --- |
| `AssetRef<T>` | 可复制的软引用。Get 不发起 I/O，成功返回 Result 包装的强句柄，未就绪返回空句柄。按产品身份序列化，缓存不参与比较 |
| `AssetHandle<T>` | 保活稳定记录。仅移动，显式 Share 增持，允许跨线程共享与释放 |
| `AssetWeakHandle<T>` | 可复制。Lock 原子地与退役竞争，Idle 可提升，Retiring 后拒绝。绝不隐式重读 |
| `AssetBorrow<T>` | 由 Borrow 取得，只读、仅移动，允许跨帧或移至 Worker，保护该次载荷及代码直到借用结束 |
| `AssetLoadHandle` | 仅移动。持有请求和全部成功结果，Get 可重复取得独立强句柄。显式释放或析构解除请求自身持有 |

T 表达产品类型契约。例如材质句柄可读取材质描述，不能直接当作后端材质使用。按稳定 Kind 校验，避免依赖进程内类型地址。产品 Ready 时领域 CPU 装配已经完成，GPU 上传仍有独立结果。解码值若完全自持，可以在解码后释放租约。

软引用有三种基本状态。空引用没有产品身份。有效引用在当前管理器中能立即取得匹配的就绪产品。待解析引用有身份，但目前无法取得就绪产品。待解析不表示后台任务正在运行，具体进度和失败原因通过请求句柄或诊断查询。状态查询、取已有产品和提升弱句柄都不得触发 I/O。

弱缓存仅为查询加速。使用前核对管理器域、ProductId、Kind、槽位与 Generation。Revision 改变无需重绑记录。失效后软引用可以按身份重查，弱句柄只能提升原记录。字段的加载、内容归属和使用范围独立于引用类型，Hard 依赖由装配器保证就绪。

### 稳定记录与内容更新

- **Generation** 识别记录的一次存活期。热重载不改变 Generation。卸载并重新创建后，旧弱句柄失效，AssetRef 可按 ProductId 再次解析。
- **Revision** 标识该记录已提交的内容。首次成功加载从 1 开始。兼容的内容替换成功才递增，失败、重复通知、仅重新打包或设备恢复不改变它。Revision 供依赖缓存失效和诊断使用，不提供按修订号加载的接口。
- **发布**。先验证候选内容及依赖，准备必要的设备资源，再在安全点统一切换载荷、恢复来源和依赖绑定。已有强句柄、此前创建的弱句柄以及软引用的下一次访问均观察最新提交。跨多个 World 的任一必要准备失败，全部保留上次可用内容。
- **回收**。强句柄保活记录，数据借用保护一次读取的实际字节。提交后只允许新借用访问当前载荷。旧载荷、该载荷访问所需的 Hard 依赖保护及 GPU 对象仅为完成既有借用、上传和在途命令保留，保护解除后立即进入回收。不得将内部过渡数据作为业务可选历史。

### 请求归属与回收

每个 `ClientId` 和可重试的失败报告都绑定签发它的管理器实例。宿主释放管理器后可以用同一来源重新装配，宿主域保持不变。即使客户端序号、读取批次和尝试号全部重合，旧客户端也不能在新实例提交或关闭请求，旧报告不能用于新实例的 `Retry`。保存这些值不会延长管理器寿命。

阶段 4 的管理器共享 256 个整块读取槽。单项异步加载也会在同轮推进中提交整个 Hard 闭包的冷读。根与依赖合计需要 257 个不同冷读时，即使没有其他请求，仍会收到 `kCapacityExhausted`。该错误不进入可重试失败缓存，原样再次提交同一冷闭包也无法完成。调用方可分批预载并持有依赖，减少同轮冷读数。实际可用槽位还受其他在途读取影响。

新请求只能读取已接纳的依赖组。候选发布后若热更新失败，仍按旧组装配，新组独有的产品须拒绝或延后，不能拼接两批来源。共享记录的键为管理器域与完整 ProductId。Kind 是校验条件，World、Catalog、Revision 和请求归属都不参与记录身份。同一产品按一份当前载荷统计，另计更新期间的暂存和待回收内存。不能仅凭内容摘要合并逻辑记录。GPU 对象是否共享仍由 Renderer 按场景、用途和设备代次决定。

记录按域、槽位和 Generation 验证。槽位重新使用前须换代，禁止回绕。关闭或退役后拒绝提升。弱句柄不得解引用已销毁的管理器。

Asset Manager 为每次已装配的载荷维护必要的 Hard 依赖保护。记录持有当前载荷，未排空的旧借用另行保活其所需的载荷与代码。Idle 父记录保留全部必需子项。Soft 字段保持身份。加载、引用、持有和构建各自检查环。宿主负责闲置、退役和最终回收。旧载荷仍保有的依赖不得计入可释放量。CPU 计数不代替 GPU 完成信号。

Worker 可查询、提升、借用、释放与提交异步请求。宿主线程串行执行同步加载、完成通知、热更新提交、状态变更和最终回收。加载中断和卸载需排空代码保护。最后一份持有解除后进入 Idle，按预算或显式请求安全淘汰。诊断记录外部、依赖、请求、借用及在途占用。详见[运行时契约](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#运行时契约)。

### 默认资源与替代

Renderer 创建最小设备常量。Engine 默认资产由项目显式选择、按需进入闭包并长期强持有。必要 Shader 单独编译。三类资源按实际消费者纳入交付，Headless 和 Server 可裁剪无关资源。Editor 可以用占位显示错误，Shipping 仅对预先声明的可选资源降级。资产管理器保留原身份及失败状态，禁止替代循环。具体策略见[默认资源](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#缺失资产与默认资源)。

### 生命周期和错误边界

禁止跨调用缓存临时借用。设备重开沿用稳定记录和已提交的恢复来源。关闭时先停止新请求并结束消费者，再排空请求并释放产品、读取器及所属 Module。遵循[内存所有权](../core/memory-management.md)与[宿主关闭](../core/engine-host.md)规则。

工具失败保留上次成功发布。游戏对已声明且缺失或损坏的产品明确报错。编辑器保留可编辑文档，标记不可预览项。错误以拥有型诊断传递，至少能定位处理阶段、资产身份、期望种类、逻辑键和失败原因。具体检查时机、回滚与重试见设计规格。

首版只要求本地挂载与整块读取。网络传输、细粒度 Streaming、具体 ABI、磁盘格式和性能阈值仍待验证。
