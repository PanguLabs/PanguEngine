# PanguEngine 测试维护规范

`Tests/` 保存长期维护、纳入 Git 的正式测试。采用**长期保留、定期维护、按需淘汰**的策略，Plan 完成不触发测试清理。目录生命周期总规则见 [AGENTS.md](../AGENTS.md)，构建与平台路径见[构建系统](../wiki/foundation/build-system.md)。

本文件规定测试维护与验收记录要求；具体功能契约以对应 `wiki/` 规范为准。下文区分维护要求与当前构建入口的实现状态，不将测试规划表述为已有平台覆盖。

测试分类、标签和运行集合的权威契约见[测试分类与运行契约](../wiki/foundation/testing.md)。本文件维护实际命令与测试生命周期。

构建系统集成测试按 PluginIntegration、ProjectContracts、TestInfrastructure 等职责组织。ProjectContracts 提供显式运行的桌面项目契约。构建系统共享夹具位于 BuildSystem/Fixtures，移动最终链接脚本位于 BuildSystem/MobileLink。[构建系统集成测试](BuildSystem/README.md)

Linux Wayland 窗口取色、Android 真机画面与生命周期验收见 [Renderer 平台呈现验收](Renderer/README.md)。

Windows、Ubuntu 与 macOS 的桌面实窗、输入和项目双模式验收见[窗口测试](Window/README.md)。macOS 的原生链接、Shader 工具缺失和桌面验收状态详见[第四阶段验收记录](../docs/superpowers/plans/2026-12-23-macos-metal.md#第四阶段验收记录)。Ubuntu 的环境选择与证据要求见 [Ubuntu Wayland 验收方法](#ubuntu-wayland-验收方法)。

`InputParity.*` 在输入集成目标中对照作者源与真实 Cook 产物，覆盖逐步输入、重开会话与损坏部署。`Input.IndependentProject` 在两个隔离的桌面 Project 构建图内分别验证 Modular 和 Monolithic 的编译、链接、实际加载与退出。`Renderer.Headless` 保留通用工具入口的无输入依赖回归。筛选命令为 `ctest --preset windows-full -R 'InputParity[.]|^(Input[.]IndependentProject|Renderer[.]Headless)$' --no-tests=error --output-on-failure`。[Runtime 输入契约](../wiki/runtime/input.md)

`Input.Deployment` 属于 Full，执行六次 Stage 发布，核对增量输入、映射选择和用户文件保护。完成对应平台 Full 构建后，用 `ctest --preset windows-full --no-tests=error --output-on-failure -R '^Input[.]Deployment$'` 运行，Linux 和 macOS 分别使用 `linux-full` 和 `macos-full`。

Meta 首版的强类型访问、描述 Pin、真实卸载及 ARM64 移动最终链接入口见 [Meta 测试](Meta/README.md)，三桌面双模式与移动双模式证据见[Meta 正式验收](../docs/superpowers/plans/2026-11-09-pangumeta-tool-validation.md)。根 Full 包含 `BuildTools.PanguMetaTool` 的九个互斥组（Clang/IR/Request/Context/Ownership/Attr/CodeGen/Publish/Cli），其内层用例不与根调度数量累加。移动仅编译、最终链接和宿主产物检查。

## 保留范围与测试准入

正式测试包括以下类型；类型可以重叠，目录按功能领域组织，无需为每种类型复制测试或建立独立目录。

| 类型 | 验证范围 |
| --- | --- |
| 单元测试 | API、算法、数据结构、错误表达与传播 |
| 集成测试 | Module、Service、构建系统及跨模块协作 |
| 回归测试 | 已确认缺陷的触发条件与修复后的正确行为 |
| 契约测试 | ABI、生命周期、所有权等明确约定的行为；标明对应规范及冻结范围 |
| 平台测试 | 编译器、标准库、SDK、文件系统和原生平台行为差异 |

新增或从临时探针迁入正式测试时，应具备：

- 明确的验证对象、预期结果和失败判据；断言能够发现目标问题，而非仅检查程序能够运行。
- 可维护的源码、必要夹具与输入；适用平台、SDK/工具链等前置条件能够从测试或说明中确定。
- 正式 CMake 测试接线；编译型测试通过构建验收，可运行测试通过 CTest 验收，不依赖 `.probe/` 或 `.superpowers/sdd/` 中的文件。
- 对应缺陷或契约的必要说明。回归测试保留原触发模式；可复现时记录修复前失败、修复后通过的结果，不要求为文档或机械修改新增测试。

测试不以 API 已冻结为准入前提；验证未冻结 API 时应明确当前适用行为，随接口演进维护。已有测试中的 `Probe`、`Fixture` 命名表达验证角色，不决定其生命周期；例如 [Toolchain](Toolchain/README.md) 属于正式测试。

## 测试源码与运行产物

`Tests/` 保留测试源码、辅助脚本、夹具定义、必要输入和预期结果。需要版本化的二进制样本应有明确用途和来源；与运行时生成的产物区分。

运行生成的日志、对象、归档、临时工程及缓存归属对应宿主的 BuildRoot。桌面测试在 `<平台 BuildRoot>/Tests/<测试单元>/` 保存生成物，默认使用完整 CTest 注册名或独立脚本的专项名称。子目录使用完整职责名称，禁止使用含义不明的缩写。Windows 路径过长时先减少嵌套，确需缩写时按[路径命名规范](../wiki/foundation/build-system.md#构建与测试路径命名)记录超限证据和例外。工作目录示例见[测试工作目录](../wiki/foundation/testing.md#测试工作目录)。

GoogleTest 用例目录保留 `<目标名>.<测试套件名>.<用例名>`，例如 `Tests/PanguMetaContextTests.MetaOwnership.ExistingAliases/`。每个用例在自己的目录运行并写入 `result.xml`。可变夹具在所属目录内生成或从只读输入复制。首次重置使用空目录并写入 `.pangu-test-run`。重跑前核对该标记的目录身份。若固定位置已有未标记的旧结果，整体备份后再运行。普通测试不生成 AbiProfile 收据或兼容证明，不直接修改共享源码中的正式文件。

Engine 的桌面测试配置图固定在其平台构建根的 `Tests/Engine`。声明了自有 CTest 用例的 Project 将测试配置图放在自身平台构建根的 `Tests/Project`。Windows Project 平台构建根为 `<项目目录>/Build/Windows`，Linux 和 macOS 分别使用 `~/PanguProjectBuild/<项目名>/Linux` 和 `~/PanguProjectBuild/<项目名>/macOS`。各用例在所属平台构建根的 `Tests/<用例名>` 执行。

各平台使用根目录 Preset 和隔离的 BuildRoot，具体路径以[构建系统](../wiki/foundation/build-system.md)为准。清理测试产物前确认没有任务使用；清理产物不删除正式测试源码，也不操作其他任务或平台的构建状态。

并发执行的测试应隔离输出、锁和环境；确需共享资源时，在接线中明确依赖或互斥。测试应能在约定前置条件满足后重新生成所需状态，不依赖上一次运行残留。

## 测试淘汰机制

本机制适用于所有正式测试，按需开展存量维护，独立于 SDD 开发流程。沿用现有测试准入与评审要求，不增加逐用例价值说明、审批或每轮 Plan 的必填步骤；Plan 完成不触发正式测试淘汰。

### 触发与审查范围

出现以下情况时，对相关测试开展一次审查：

- 日常反馈或全量验收明显变慢，或已有日志显示少数测试占据主要耗时。
- 子系统重构、功能移除或契约废弃后，已有测试可能失效。
- 维护中发现重复场景、重复夹具准备，或已有正式测试可能等效替代旧覆盖。

审查从相关子系统和主要耗时测试开始，无需每次盘点整个仓库。使用已有构建与 CTest 日志，核对源码版本、平台、配置及冷构建/增量构建条件；区分配置、构建、夹具准备与运行成本，证据不足时再补定向测量。已有审查结论仍适用时直接复用，出现相关变更或新证据后再复查。测试年龄、数量或长期未失败不作为淘汰指标。

### 审查与处理

先核对测试保护的当前行为、原缺陷触发条件、关键断言和适用平台，再确定处理结果：

| 结果 | 适用情况与处理 |
| --- | --- |
| 保留 | 仍有独立有效覆盖；替代证据不足时先保留，指出待核对项 |
| 优化 | 覆盖有效但成本高，优化重复准备、构建失效、进程启动或资源调度；按契约调整运行频率 |
| 合并或替代 | 满足下述等效覆盖判据，将断言迁入承接测试并移除重复入口 |
| 删除 | 满足下述删除判据，移除失效测试及确认无其他使用者的接线与夹具 |

调整运行频率时遵守累计运行集合契约；移出 fast 或 precommit 的有效测试继续保留在 full。偶发失败的调查与临时隔离遵守下文规则，不以隐藏失败代替淘汰判断。

### 删除、合并与替代

仅在以下情况考虑删除或合并测试：

1. 对应功能已正式移除。
2. 测试验证的行为契约已废弃。
3. 多项测试验证的条件与断言完全重复，可以合并且不降低有效覆盖。
4. 已有正式测试等效覆盖原测试，包括从临时探针迁入的场景。
5. 测试绑定的内部实现已不存在，且经评估已无独立的有效行为需要验证。

内部实现变化时，优先将断言调整到仍有效的行为边界。测试失败、运行缓慢、偶发失败或维护成本高，本身均不足以构成删除理由。

替代依据应核对原触发条件、失败路径、平台差异和关键断言；“新测试更完整”、源码行覆盖率相同或测试数量变化，都不能单独证明等效覆盖。正常构建成功不能替代并发清理竞态或失败回滚回归。

### 记录与完成条件

处理结论写入本次维护的提交或 PR 说明，复用已有缺陷、规范和验收材料，不另设常驻淘汰台账或逐用例报告。按场景组记录即可：原测试验证什么、处理结果与理由、替代测试或已废弃契约，以及针对性的验证结果；仅保留且无改动的测试无需单独形成变更。

删除、合并或替代完成前，同步更新 CMake 目标、CTest 注册、夹具依赖及相关文档引用，确认剩余用例仍能按约定独立构建和运行。依据受影响的行为、接线与平台执行定向验证；调整运行集合时核对选择结果。验收记录明确尚未处理的项目与未验证范围，不能将审查清单当作已经完成的淘汰。

## 运行分层与偶发失败

运行分层用于控制反馈时间，保留同一套有效测试：

| 运行范围 | 用途 | 结果边界 |
| --- | --- | --- |
| 定向验证 | 修改后检查受影响的行为和平台 | 明确测试选择及遗漏范围 |
| 快速验证 | 提供日常高频反馈，优先选择稳定且依赖少的测试 | 不能替代相关集成、契约和平台验证 |
| 完整验证 | 执行该配置下注册的完整 CTest 集，并完成需要的构建验收 | 只代表实际执行的配置与平台 |

桌面平台推荐从仓库根目录运行 workflow，分别覆盖累计的 fast、precommit 和 full 集合：

```sh
cmake --workflow --preset windows-fast
cmake --workflow --preset windows-precommit
cmake --workflow --preset windows-full
```

Linux/macOS 使用对应的 `linux` / `macos` 前缀和约定源码挂载路径。workflow 依次配置、构建所选集合及运行测试；空选择报错。正式 Engine full 要求 `BUILD_TESTING`、`PANGU_BUILD_ENGINE_TESTS` 均为 ON；接入 Engine 测试后始终配置 Toolchain。Project 自有 full 不继承 Engine 的开关前提。

桌面脚本的[测试性能报告](../Scripts/README.md#测试性能报告)包含阶段墙钟时间、按领域累计的用例时间和慢测试排名。`LocalBuildScripts` 覆盖计时报告、范围匹配、预算提醒及错误传播。验收记录须注明平台、层级和领域范围，不能把并行用例时间之和当作实际耗时。

`AffectedSelection` 是 `area.toolchain` 下的桌面 precommit 集成测试。它使用本轮配置找到的 Python 和宿主分析器，在独立 Git 仓库和隔离 CMake 图中覆盖默认基线与显式 Base、净变更、只读预览、跳过、整层回退、手选并集和两端脚本的退出码。`BuildTools.PanguBuildTool.Affected` 在独立工具图验证影响模型和传播。`LocalBuildScripts` 保留原入口和性能报告回归。

维护影响规则时，用独立夹具声明预期领域，并验证 fast 私有实现有限传播与 precommit 反向传播的差异。桌面正式验收对照手选和自动选择的构建目标与 JUnit 用例名，同时核对回退与该层级的 CTest 名单。记录跳过状态、回退理由、阶段耗时及未覆盖风险。[按 Git 变更选择受影响测试](../Scripts/README.md#按-git-变更选择受影响测试)

按领域运行可用[构建脚本的 Area 参数](../Scripts/README.md#按领域构建和测试)。例如 `.\Scripts\build.ps1 fast -Area ecs,scene-graph` 同时限制构建目标和运行集合。已有产物时可单独执行 `ctest --preset windows-fast -L '^area[.](ecs|scene-graph)$'`。

原 `area.ecs` 中的场景图与场景 Cook、编辑器核心、编辑器前端与交互验收分别归入 `area.scene-graph`、`area.scene-editor-core`、`area.scene-editor-frontend`。ECS World 和 Flecs 注册测试保留在 `area.ecs`。按名称筛选的命令不变。

局部构建后优先用脚本运行。CTest 原生 `-L` 在 GoogleTest 发现之后筛选，其他领域的旧程序仍可能因动态库变更而加载失败。脚本同时限制发现范围，避免启动未选中的测试程序。

注册时用 `BUILD_TARGETS` 声明脚本测试直接使用的程序和夹具。跨领域复用同一程序时，每个消费者都要声明依赖。额外的准备步骤通过 `pangu_test_build_dependencies(AREA <领域> TIER <层级> TARGETS ...)` 关联领域。

`full -Area testing` 包含检查全图标签的 `TestInfrastructure.TestClassification`，因此会构建全部 GoogleTest 发现目标，执行范围仍限于 `testing`。

直接运行 test preset 前，必须先完成对应的 build preset，例如：

```sh
cmake --preset windows-tests
cmake --build --preset windows-precommit
ctest --preset windows-precommit
```

Windows、Linux 和 macOS 的 CTest 仅提供 `<platform>-fast`、`<platform>-precommit` 和 `<platform>-full`，均读取 `<platform>-tests` 配置的测试图。原先使用基础或 Game 测试预设的命令统一改用 `<platform>-full`。基础和 Game 的 configure/build preset 仍用于产品构建。定向筛选可在完成相应构建后附加 CTest 的 `-R` 参数。

以下示例先构建 precommit 集合，再用多个 `-L` 取交集；单个 `-L` 中的 `|` 取标签并集。两者都限定在已构建的 precommit 集合内：

```powershell
cmake --preset windows-tests
cmake --build --preset windows-precommit
ctest --preset windows-precommit -L '^area\.module$' -L '^boundary\.integration$'
ctest --preset windows-precommit -L '^area\.(module|foundation)$'
```

Module 基准的三桌面构建入口与采样命令见 [Benchmark 说明](../Benchmarks/Module/README.md)。

慢测试应评估隔离、重复准备、进程启动和运行条件，按需要调整执行频率。偶发失败应调查同步、资源竞争、时限及环境依赖，优先构造能够稳定识别问题的回归。

必要时可暂时隔离不稳定测试，但应记录原因、适用平台、修复事项和恢复条件；验收明确列出被隔离或未执行的覆盖。重跑结果与首轮结果分别记录，不把重跑通过写成首轮完整通过，也不以隐藏失败或无限放宽时限代替修复。

## 平台验证与验收记录

资产阶段六的正式项目验证见[集成测试](BuildSystem/README.md)和[实施记录](../docs/superpowers/plans/2026-12-30-asset-stage-six.md#执行记录)。项目直接读取正式资产策略和作者文档。阶段七接入真实 DLC 时，须沿用 T09 的第二来源、分组接纳、取消、释放和关窗排空检查，并另行记录实际挂载与卸载结果。

验收应区分目标平台与执行宿主，并注明实际完成的层次：

- **编译验证**：目标源码能够通过所选编译器及配置检查。
- **链接验证**：目标归档或最终产物完成相应链接检查；仅生成 STATIC 归档不等同于最终应用链接成功。
- **宿主检查**：必要时由宿主工具检查目标文件或 SDK，不代表目标程序已运行；普通 Tests 不运行自制 AbiProfile。
- **运行验证**：明确在桌面宿主、模拟器或真实设备上执行的测试及结果。

当前 Android/iOS Preset 默认关闭 `BUILD_TESTING`；显式开启时保留 Toolchain 编译验证，交叉目标不创建需要在设备上运行的测试程序。移动端最终链接冒烟另行显式执行，不计作设备运行验收，详见 [Toolchain 测试说明](Toolchain/README.md)。

记录测试命令、源码版本或工作区状态、配置、实际结果，以及跳过、隔离、重跑和未验证范围。编译型测试即使没有对应的 CTest 条目，也应记录构建结果。不同提交或轮次的通过数量分别保留，不拼接成当前版本的完整矩阵通过结论。

桌面 `<platform>-tests` preset 在 `<平台 BuildRoot>/Tests/Engine/` 配置 Engine 测试图。需要构建内置项目的专项显式选择清单，并对项目配置根调用正式目标。ProjectIntegration 的 BuildReuse 验证共享 Editor 的清单枚举和构建复用。[构建系统集成测试](BuildSystem/README.md)

### Android 窗口与触摸验收

[OriginGame Android 真机专项](Window/README.md#android-真机触摸与-vulkan-恢复)在 Windows 分别构建 Monolithic 和 Modular 的 ARM64 普通包、观察包，验证包成员、实体触摸与同一 Activity 的 Vulkan 窗口恢复。观察包轨迹通过独立校验后在 Ubuntu 回放。ADB 前后台用例、触屏实体操作、宿主单测、APK 最终链接和像素证据分别记录。

## Ubuntu Wayland 验收方法

按[桌面验收规范](../wiki/foundation/testing.md#ubuntu-wayland-桌面验收)选择环境。一次验收可以复用同一份部署包，分别记录两层结果。

| 层次 | 运行方式 | 重点检查 |
| --- | --- | --- |
| 自动化回归 | 在私有嵌套 Sway 中运行 Game 实窗 CTest，另行执行[编辑器交互和 GPU 恢复脚本](SceneGraph/README.md#ubuntu-wayland)。使用独立项目副本、布局和输入席位 | 窗口尺寸与模式、合成输入、截图取色、编辑与试玩流程、受控设备重建与表面重挂 |
| 真机最终验收 | 启动已部署的 Game 和 Editor，直接连接 Ubuntu on Wayland 登录会话的 GNOME / Mutter | 实际显示器上的 Vulkan 画面、缩放与拾取、输入法候选定位、跨应用剪贴板、焦点与指针捕获、最小化与恢复 |

1. 按 [Ubuntu 桌面操作指南](../docs/misc/unlock-ubuntu-screen.md)确认 `seat0` 的活动用户和 Wayland 会话，记录初始锁屏状态。**若 `LockedHint=yes`，先唤醒并解锁原会话。** 确认 `Active=yes`、`LockedHint=no` 后，核对实际输出、`XDG_RUNTIME_DIR` 和 `WAYLAND_DISPLAY`，沿用原桌面。解锁失败或确认没有可用的本地桌面会话时，记录原因，再按[虚拟显示指南](../docs/misc/ubuntu-wayland-virtual-display.md)继续隔离回归，单列原生桌面待验项。
2. 在原生桌面用 `cua-driver` 按 PID 和窗口 ID 确认目标。输入前复核前台归属，失焦或身份不明时停止输入。自动操作受限时可手工核验，并注明操作方式。合成按键驱动真实输入法可以验证预编辑与提交，实体键鼠和手柄另行记录。
3. 区分普通失焦、遮挡和系统最小化。核对窗口可见性、`suspended` 与恢复事件的到达时机、模拟步数和呈现计数，确认恢复后出现新画面。仅凭计数停止无法排除 Vulkan 等待，也无法证明引擎已处理挂起通知。
4. 按轮次注明源码与部署版本、直接连接的合成器及版本、物理或虚拟输出、缩放、GPU、输入法、输入来源和证据路径。结束后释放临时亮屏请求，恢复原锁屏状态。

专项命令见[窗口](Window/README.md#ubuntu-wayland)、[渲染](Renderer/README.md#linux-wayland-桌面验收)和[场景编辑器](SceneGraph/README.md#ubuntu-wayland)。

## 双模式 ModuleManager 验收

桌面默认 Modular。修改原生模块库加载、Query 或 Module 与 EngineHost 的跨模式行为时，按需运行 Game 模块与宿主专项。修改父模式、目标类型或同目录模式切换时，先构建两套 Game Release 的 `PanguEngineTargets`，再串行运行 Matrix 和 Switch。修改部署、搬移或清理时，在 Linux 或 macOS 运行 RuntimeDeployment。[Game 模块与宿主专项](Module/README.md#game-模块与宿主专项) · [链接模式和运行库部署命令](BuildSystem/README.md#模块链接模式专项)

五个专项都在 Engine Full 之外显式运行，结果位于 `<平台 BuildRoot>/Tests/<专项名>/`。Matrix 和 Switch 的正式验收使用干净 checkout 及默认 Git 版本锁。[2026-11-06 双模式历史验收](../docs/superpowers/plans/2026-11-06-module-manager-link-modes-validation.md)

Android/iOS 两模式除正式根编译，还须显式运行 Tests/BuildSystem/MobileLink/CrossCompileTests.cmake，检查真实 Runtime/业务 Query、动态依赖、目标架构和最小宿主最终链接；不运行交叉目标 GTest，不宣称设备 RTTI/动态卸载、打包或签名。Module 的两模式六场景由独立基准目录执行 dry run，新增常驻根成本保留在原计时区间，不混旧基线。

## 基础诊断与 Log 验收

Tests/Foundation 与 Tests/Log 保留后端零分配、报告/卸载、Fatal 精确退出与负对照、格式子集、队列/竞争、文件分区/轮转、Flush/Stop、Host 和真实物理卸载回归。受监督程序是正式测试依赖，不因计划完成而删除。`DiagnosticsConfig.ConsumerMatrix` 在隔离子图运行 Release/Debug × Assert ON/OFF，并验证第三方 NDEBUG 保持工具链默认值。`DiagnosticsConfig.InvalidLogLevel` 独立验证非法日志级别的配置诊断。

三桌面正式验收先构建对应 full 目标再运行非空 full CTest，Module 和 Project 各自按需运行专项。测试 Git 版本锁时，使用已提交的干净源码和 override OFF。Android/iOS 两模式除正式根构建，另显式运行 Tests/BuildSystem/MobileLink/CrossCompileTests.cmake；它检查真实 LogSystem/FailureReport/Check 消费、Android 有类型 caller、ARM64 与动态依赖，拒绝宿主 LLVM/STL。移动不运行交叉 GTest，也不代表设备文件/线程/Fatal 验收。精确版本、命令、失败/重跑、计数及静态检查范围见[正式验收](../docs/superpowers/plans/2026-11-12-foundation-diagnostics-validation.md)。

独立 `EmbeddedProject` 用 Base 检查项目测试开关、服务宿主和锁失效，用 Engine 准备真实 Full 并验证发现、owner 分类和反例恢复。两个阶段使用独立冷根。
`PanguMetaProjectSwitch` 使用各自的嵌入根验证 Baseline → Alternate → Baseline 的实际运行和 no-op，并读取真实 fmt/spdlog 对象的 CRT/Debug 信息，核对 Alternate 的配置切换与 Debug 产物。

`TestOwnership` 在 Windows 与 Ubuntu 执行 All，在 macOS 分别执行 Base、Project、Engine、Provider。每个阶段独立准备其夹具、目标和 CTest 发现。
ProjectBehavior 复用启用测试目标的 Game Monolithic 消费图，直接运行 `MyGameProbe`、`MyGameGameplayPluginTests` 和 `MyGamePluginCollaborationTests`。两项 GoogleTest 按完整用例名筛选，并通过本次运行的 XML 核对各有一项成功执行。[专项命令](BuildSystem/ProjectIntegration/Desktop/README.md)

## EngineHost 生命周期验收

正式用例位于 `Tests/EngineHost`，覆盖 Startup、Failure、Shutdown、Scope、ServiceAccess、Concurrency 和 Modular 真实物理卸载；`Tests/Module/ScopeResourceAccessTests.cpp` 覆盖底层精确查询。MinimalHostSmoke 及其夹具位于 `Tests/EngineHost/Fixtures/MinimalHost`，随 Engine 测试固定进入 precommit/full，独立 Project 保留消费集合/部署/增量/双模式测试。修改跨模式行为时，`MonolithicModuleAndEngineHost` 专项构建最小宿主并运行 Monolithic 的 Module 与 EngineHost 用例。

失败阶段测试配置真实可观测业务候选，确认常驻失败不继续业务 Query；并发测试检查每次竞态 TryBorrow 的成功值或失败错误，若竞态成功则保留 Borrow 至关闭后，确认其独立阻止完成，不要求调度必然产生成功。规格补强对应 `NonBusyStopFailurePreservesStartupFailure` 与 `QueriedAccessSurvivesPhysicalUnload`，分别验证 E1/E2 分离和新具名令牌跨真实卸载。实际三桌面双模式和两移动双模式证据统一记录于[EngineHost 验收](../docs/superpowers/plans/2026-11-07-engine-host-lifecycle-validation.md)，移动仅最终链接/宿主检查，不运行交叉 GTest。

## 项目产品与交付验收

从仓库根显式运行 ProjectContracts，检查清单、源码与产物归属、原生依赖、插件隔离和版本锁。Game 入口、Editor 激活、构建复用和可搬移部署由 [项目集成桌面专项](BuildSystem/ProjectIntegration/Desktop/README.md) 验收，Android 打包见 [项目集成 Android 专项](BuildSystem/ProjectIntegration/Android/README.md)。独立 RpgGame 在其仓库维护产品身份与首帧启动断言。

`SceneGraph.ProjectScene` 在桌面 Full 上构建并启动真实 Docking 部署包，验证 Cook 后的场景与无 GPU World、Editor 预览和试玩一致。用例记录桌面实际呈现结果。macOS 无渲染设备时验证包启动和 World 一致性。移动端的最终链接、包成员与设备运行分别记录。[ECS 桌面验收](ECS/README.md#桌面运行)

Windows 和 Linux 编辑器实窗验收使用 `cmake -P Tests/SceneGraph/InteractiveEditor.cmake`，Linux GPU 恢复使用 `cmake -P Tests/SceneGraph/WaylandRecovery.cmake`。两项均不注册 CTest，详见[执行说明](SceneGraph/README.md)。Windows 交互验收由 PowerShell 驱动，使用隔离的 OriginGame 项目和生产构建图，按实际客户区识别控件和采样场景。

用例目录保留完整 CTest 名称，例如 `Tests/PluginIntegration.BuildToolConfigure/`、`Tests/TestInfrastructure.Registration/` 和 `Tests/Renderer.ProjectShaders/`。目录名中无法直接作为文件名的字符替换为 `_`。同级 `.owner` 文件记录完整 CTest 名称，配置或发现时检查目录归属。BuildTools 的独立测试图位于 `Tests/<工具名>/`，各工具组在 `Tests/BuildTools.<工具名>.<组名>/` 写入 `ctest.log` 和 CTest 生成的 `result.xml`。

资产扫描宿主组通过 `-R '^BuildTools[.]PanguBuildTool[.]AssetTools$' --no-tests=error` 选择。内层 `AssetInspection.DiskView` 与[编辑器组](SceneGraph/README.md)独立运行并检查同一预期，构建侧复用子进程验证冷写和热读。`AssetInspection.ScanCosts` 在其用例的 `SourceTree/scan-costs.json` 记录 OriginGame 同构夹具及含 1,000 对纹理与伴随文件的夹具在冷扫描、无变化及单文件等长修改后的计数、阶段耗时、缓存大小与进程峰值常驻内存。时间与内存只建立基线。

### 内建 Cook 与增量成本

正式桌面宿主构建使用 `cmake --preset windows-tests` 和 `cmake --build --preset windows-full`。Ubuntu、macOS 使用对应的 `linux`、`macos` 前缀。全量测试图中的 `BuildTools.PanguBuildTool.BuiltinCook` 包含 `BuiltinCook.Command`，该用例从隔离夹具生成 [v1 请求](BuildTools/PanguBuildTool/BuiltinCookIntegrationTests.cpp)，执行真实 `PanguBuildTool cook-builtin --request <request.json>`，核对候选、热命中和请求错误。 `BuildTools.PanguBuiltinForge.Cook` 验证真实网格和纹理转换、缓存损坏与恢复、禁用 DDC 对照和增量产物一致性。

```powershell
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]BuiltinCook$' --no-tests=error --output-on-failure
ctest --preset windows-full -R '^BuildTools[.]PanguBuiltinForge[.]Cook$' --no-tests=error --output-on-failure
```

`BuiltinCookCosts.OriginAndTexture1000` 对 OriginGame 同构场景和显式选中额外 1,000 对 PNG 与伴随文件的夹具，分别运行冷建、热建、单文件修改、禁用 DDC 的修改对照。扩充纹理有 999 张使用同一 PNG，另 1 张使用不同 PNG，所有伴随文件持有独立身份。测试断言热建转换为零、修改只转换一次、候选与对照逐字节一致，以实读数据校验候选字节，以独立生成观察核对重编码集合。耗时和进程峰值驻留内存作为基线。每次运行保存在 `<BuildRoot>/Tests/PanguForgeCookTests.BuiltinCookCosts.OriginAndTexture1000/Costs-<运行时间戳>/`，内含 `Origin/costs.json` 和 `Texture1000/costs.json`。[三桌面验收](../docs/superpowers/plans/2026-12-27-asset-stage-two.md#阶段验收记录)

### 资产发布与平台暂存

完成桌面 Full 构建后，用以下筛选验证本轮 Stage 批次、Catalog v1、固定块读取和启动适配。Ubuntu、macOS 使用各自的 `linux-full`、`macos-full`。

```powershell
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.](AssetStage|AssetBatch)$' --no-tests=error --output-on-failure
ctest --preset windows-full -R 'StageStartup[.]|InputParity[.]|MobileInput[.]' --no-tests=error --output-on-failure
```

上述 Forge 组中的 `StageForge.PublishedBytes` 从实际桌面部署核对冷建、热建、单 PNG 变更、禁用 DDC 和搬移后的读取。`StageForge.PolicyParity` 对照 Development 与 Shipping，用等长错内容的包成员验证 `VerifyBundle` 和 `ReadBlock` 的拒收。各用例的 `result.xml` 记录目标、输入摘要、实际转换进程计数、产品和 Catalog 字节及暂存耗时。

桌面双模式最终链接和搬移启动使用 `cmake -P Tests/BuildSystem/ProjectIntegration/Desktop/AssetStageTests.cmake`。Android 在 Windows、iOS 在 macOS 分别运行同级 `Android/AssetStageTests.cmake`、`iOS/AssetStageTests.cmake`，验证实际最终链接和包内字节。Android 有已获授权的设备时，另传入 `-DverifyDevice=ON` 执行设备读取检查。移动设备和 macOS Metal 呈现证据分别记录。[阶段 3 验收与交接](../docs/superpowers/plans/2026-12-27-asset-stage-three.md#验收记录与交接)

### 共享资产与领域加载

完成对应的桌面 Full 构建后运行以下非空筛选。Ubuntu 和 macOS 换用各自的 preset。额外的 Stage 双模式脚本沿用上一节命令。

```powershell
ctest --preset windows-full -R 'TaskBackend[.]|TaskGraph[.]|TaskLifetime[.]' --no-tests=error --output-on-failure
ctest --preset windows-full -R 'AssetSource[.]|AssetIo[.]' --no-tests=error --output-on-failure
ctest --preset windows-full -R 'Asset(Loader|Record|Budget|Request|Sync|Batch|Domain|Update|Close|Host|Origin)[.]' --no-tests=error --output-on-failure
```

`PanguAssetHostTests` 通过 TEST_LAUNCHER 在独立用例目录执行生产 `stage-assets`。precommit 复用 PanguBuiltinForge 子图的两个转换工具，运行时目标不链接 Cook。移动目录并移除生产者后，`AssetOrigin.Interact` 对照 OriginGame 输入副本，`AssetHost.ForgeDds` 与 `ForgeKtx` 在桌面无窗口宿主读取真实 Windows 和 Android 格式的网格、材质与纹理。两 World 与预览先只加载同一纹理，核对物理读取、摘要、成功预留与解码各一次，再验证材质复用这份纹理。关停时检查阻塞持有和未交付回调的捕获，XML 中的 `peakBytes` 为管理器预算峰值。

桌面项目启动检查同一域与来源的四份快照，空场景选择仍须加载策略选定的输入。Android 与 iOS 的宿主检查只确认观察代码进入最终产物。Android 的设备专项另按本次启动标记和进程号核对运行计数。诊断通过夹具进程输出，不向交付目录写统计文件。[阶段 4 验收与交接](../docs/superpowers/plans/2026-12-28-asset-stage-four.md#验收记录与交接)

### 移动渲染来源与 OriginGame 副本

构建对应桌面测试图后，运行以下无窗口验证。两项 `MobileRenderSource` 测试分别阻塞包读取并撤销旧回调、在真实固定目录上重开测试设备。后者检查两个实例只重读一份网格和一张纹理，且旧设备提交失败。设备代次由测试后端提供。

```powershell
ctest --preset windows-full --parallel 1 --no-tests=error --output-on-failure -R 'MobileRenderSource[.]|Asset(Close|Host|Update)[.]|SceneTransfers[.]'
```

Android 与 iOS 双模式实包使用[移动项目部署专项](BuildSystem/README.md#移动项目部署)。默认只执行构建和宿主检查。Android 设备运行、实体触摸、像素以及 iOS 签名与呈现分别记录。
