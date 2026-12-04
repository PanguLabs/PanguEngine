# PanguEngine 测试维护规范

`Tests/` 保存长期维护、纳入 Git 的正式测试。采用**长期保留、定期维护、按需淘汰**的策略，Plan 完成不触发测试清理。目录生命周期总规则见 [AGENTS.md](../AGENTS.md)，构建与平台路径见[构建系统](../wiki/foundation/build-system.md)。

本文件规定测试维护与验收记录要求；具体功能契约以对应 `wiki/` 规范为准。下文区分维护要求与当前构建入口的实现状态，不将测试规划表述为已有平台覆盖。

测试分类、标签和运行集合的权威契约见[测试分类与运行契约](../wiki/foundation/testing.md)。本文件维护实际命令与测试生命周期。

构建系统集成测试集中在 [BuildSystem](BuildSystem/README.md)，按 PluginIntegration、ProjectIntegration、TestInfrastructure 等职责组织。它承接原 `Tests/CMake/` 的正式覆盖，相关 CTest 使用同名职责前缀；文件及测试名称迁移映射见该目录 README，运行分层保持不变。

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

运行生成的日志、对象、归档、临时工程及缓存写入对应宿主的 BuildRoot；普通测试工作目录使用该构建树的测试子目录。普通测试不生成 AbiProfile 收据或兼容证明。可变夹具应在测试工作目录内生成或从只读输入复制，不直接修改共享源码中的正式文件。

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

直接运行 test preset 前，必须先完成对应的 build preset，例如：

```sh
cmake --preset windows
cmake --build --preset windows-precommit
ctest --preset windows-precommit
```

基础 `windows` build preset 仍是普通 ALL 构建，不保证独立宿主工具测试已准备；基础 test preset 与 full 选择一致。定向筛选可在完成相应构建后附加 CTest 的 `-R` 参数。

以下示例先构建 precommit 集合，再用多个 `-L` 取交集；单个 `-L` 中的 `|` 取标签并集。两者都限定在已构建的 precommit 集合内：

```powershell
cmake --preset windows
cmake --build --preset windows-precommit
ctest --preset windows-precommit -L '^area\.module$' -L '^boundary\.integration$'
ctest --preset windows-precommit -L '^area\.(module|foundation)$'
```

Module 基准的三桌面配置、采样与恢复命令见 [Benchmark 说明](Module/Benchmarks/README.md)。

慢测试应评估隔离、重复准备、进程启动和运行条件，按需要调整执行频率。偶发失败应调查同步、资源竞争、时限及环境依赖，优先构造能够稳定识别问题的回归。

必要时可暂时隔离不稳定测试，但应记录原因、适用平台、修复事项和恢复条件；验收明确列出被隔离或未执行的覆盖。重跑结果与首轮结果分别记录，不把重跑通过写成首轮完整通过，也不以隐藏失败或无限放宽时限代替修复。

## 平台验证与验收记录

验收应区分目标平台与执行宿主，并注明实际完成的层次：

- **编译验证**：目标源码能够通过所选编译器及配置检查。
- **链接验证**：目标归档或最终产物完成相应链接检查；仅生成 STATIC 归档不等同于最终应用链接成功。
- **宿主检查**：必要时由宿主工具检查目标文件或 SDK，不代表目标程序已运行；普通 Tests 不运行自制 AbiProfile。
- **运行验证**：明确在桌面宿主、模拟器或真实设备上执行的测试及结果。

当前 Android/iOS Preset 默认关闭 `BUILD_TESTING`；显式开启时保留 Toolchain 编译验证，交叉目标不创建需要在设备上运行的测试程序。移动端最终链接冒烟另行显式执行，不计作设备运行验收，详见 [Toolchain 测试说明](Toolchain/README.md)。

记录测试命令、源码版本或工作区状态、配置、实际结果，以及跳过、隔离、重跑和未验证范围。编译型测试即使没有对应的 CTest 条目，也应记录构建结果。不同提交或轮次的通过数量分别保留，不拼接成当前版本的完整矩阵通过结论。

桌面测试 preset 在 `<用途>/<链接模式>/<配置>/` 配置 Engine 测试图。需要构建内置项目的集成用例显式选择清单，并对项目配置根调用正式目标。`ProjectIntegration.ExternalSwitch` 从实际内置清单枚举项目并逐项构建 `ForEditor`，同时保留外部项目严格版本锁和搬移后运行覆盖。[构建系统集成测试](BuildSystem/README.md)

## 双模式 ModuleManager 验收

正式矩阵以[当前验收记录](../docs/superpowers/plans/2026-11-06-module-manager-link-modes-validation.md)为准。桌面默认 Modular；Monolithic 的旧有效 Module 覆盖保留，Modular 的 ModuleRegression 在独立子图自动执行，子标记只防递归。ModuleLinkModeMatrix/Switch 验证父模式、目标类型、非法值/中途改值和往返；真实 DLL 的 RTTI/Pin/Scope/物理卸载不能由静态归档替代。同根模式切换须等上一会话结束，最终 format/tidy/build/CTest 也串行。

Android/iOS 两模式除正式根编译，还须显式运行 ProjectIntegration/CrossCompileTests.cmake，检查真实 Runtime/业务 Query、动态依赖、目标架构和最小宿主最终链接；不运行交叉目标 GTest，不宣称设备 RTTI/动态卸载、打包或签名。两模式六场景 benchmark 单独显式开启/dry run，完成恢复 OFF，新增常驻根成本保留在原计时区间，不混旧基线。

## 基础诊断与 Log 验收

Tests/Foundation 与 Tests/Log 保留后端零分配、报告/卸载、Fatal 精确退出与负对照、格式子集、队列/竞争、文件分区/轮转、Flush/Stop、Host 和真实物理卸载回归。受监督程序是正式测试依赖，不因计划完成而删除。LogAssertConfig 在隔离子图运行 Release/Debug × Assert ON/OFF；不修改第三方 NDEBUG。

三桌面正式验收先构建对应 full 目标再运行非空 full CTest，保留 ModuleRegression 和独立 Project；在固定已提交源码、override OFF 上按 Monolithic → Modular 执行。Full/Project Git 锁期间不修改共享 tracked 源码、文档或 HEAD。Android/iOS 两模式除正式根构建，另显式运行 ProjectIntegration/CrossCompileTests.cmake；它检查真实 LogSystem/FailureReport/Check 消费、Android 有类型 caller、ARM64 与动态依赖，拒绝宿主 LLVM/STL。移动不运行交叉 GTest，也不代表设备文件/线程/Fatal 验收。精确版本、命令、失败/重跑、计数及静态检查范围见[正式验收](../docs/superpowers/plans/2026-11-12-foundation-diagnostics-validation.md)。

`ProjectIntegration.Base` 的 Base 场景验证 Enabled/Disabled、ServiceHosts 和锁失效；独立
`ProjectIntegration.EmbeddedEngine` 验证 EngineOptIn 的真实 Full 构建、发现、owner 分类及反例恢复。
两者各用独立冷根；Base 保留 900 秒监督，EmbeddedEngine 在 macOS 使用 1200 秒、其他平台
保留 900 秒。macOS 完整冷场景实测 903.98 秒，新增余量只覆盖准备过程，不改变业务或发现期限。
Full 必须选择两者，原覆盖不重复执行或删除。手动
ProjectIntegrationTests.cmake 未指定阶段时仍运行 All。`PanguMetaProjectSwitch` 使用独立的嵌入根验证 A→B→A 实际运行和 no-op，并读取真实 fmt/spdlog 对象的 CRT/Debug 信息核对 B 的配置切换与 A 的 Debug 产物。

MyGamePluginCollaborationTests 仅在 macOS 显式设置 30 秒的启动发现窗口，测试自身仍为
60 秒；外层准备场景按各自登记的 900 或 1500 秒执行。其余目标和平台保留 GoogleTest 默认 5 秒发现预算。
这项容忍源自已记录的冷发现超时；系统扫描关联不是已完整证明的唯一原因，不能据此关闭安全检查。

macOS 的 Owner 矩阵按独立冷工作量登记为四项：Base、Project、Provider 保留 900 秒，
Engine 完整构建准备场景为 1500 秒（完整冷场景实测 1183.60 秒，不改变业务 deadline）。原
ProjectIntegration.PluginTestOwnership 为 Base（origin 负例、NoPlugins、AllDisabled），另外登记
ProjectIntegration.PluginTestOwnership.Project、ProjectIntegration.PluginTestOwnership.Engine、ProjectIntegration.PluginTestOwnership.Provider。
每项从当前正式夹具准备完整输入/目标，单选不依赖历史日志或其他场景结果；原 All 块顺序和
所有断言保持，Windows/Linux 默认继续执行 All，交叉测试 OFF 图不进入这些注册。

## EngineHost 生命周期验收

正式用例位于 `Tests/EngineHost`，覆盖 Startup、Failure、Shutdown、Scope、ServiceAccess、Concurrency 和 Modular 真实物理卸载；`Tests/Module/ScopeResourceAccessTests.cpp` 覆盖底层精确查询。MinimalHostSmoke 及其夹具位于 `Tests/EngineHost/Fixtures/MinimalHost`，随 Engine 测试固定进入 precommit/full，独立 Project 保留消费集合/部署/增量/双模式测试。Modular 的 ModuleRegression 构建最小宿主并运行旧 Module Mono 和新增 EngineHost Mono，不能仅以根 Modular 用例替代。

失败阶段测试配置真实可观测业务候选，确认常驻失败不继续业务 Query；并发测试检查每次竞态 TryBorrow 的成功值或失败错误，若竞态成功则保留 Borrow 至关闭后，确认其独立阻止完成，不要求调度必然产生成功。规格补强对应 `NonBusyStopFailurePreservesStartupFailure` 与 `QueriedAccessSurvivesPhysicalUnload`，分别验证 E1/E2 分离和新具名令牌跨真实卸载。实际三桌面双模式和两移动双模式证据统一记录于[EngineHost 验收](../docs/superpowers/plans/2026-11-07-engine-host-lifecycle-validation.md)，移动仅最终链接/宿主检查，不运行交叉 GTest。

## 项目产品与交付验收

`ProjectIntegration.Manifest`、`Layout`、`NativeTargets`、`EditorActivation`、`ExternalSwitch`、`ProjectPlugins`、`GameEntry`、`Deployment` 与 `AndroidPackage` 按各自主机条件登记，分别检查清单、源码及产物归属、原生依赖、激活、外部图切换、插件隔离、业务渲染、可搬移目录与 Android 包隔离。ExternalSwitch 在正式共享 checkout 上验证修订；Linux 单项超时为 1800 秒。Engine CTest 使用引擎自带夹具，独立 RpgGame 在其仓库中维护产品身份与首帧启动断言。

Windows 项目和插件的嵌套图以及 Renderer.ProjectShaders 在 `Build/Windows/T/<短键>` 生成可变夹具，避免宿主图目录、用例名与工具输出名叠加超过 Windows 文件名上限。短键由顶层构建图的物理路径与完整 CTest 名派生；同级 owner 文件保留两者，运行内按原先的 stage 和 runId 隔离。GoogleTest 仍为每个用例单独生成 XML。
