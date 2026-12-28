# AssetTools

阶段 1 已实现磁盘扫描、源身份及产品声明、资产域与依赖检查、不可变快照、结构化诊断和可重建的 Asset Database。PanguBuildTool 的内部 `InspectAssets` 与桌面 `AssetRegistryView::Refresh` 以同一 `ScanRequest` 进入 Registry。宿主提供挂载、领域策略、Schema 和目标配置。挂载缺少唯一的 Owner 时产生领域诊断。

构建侧可在隔离于作者根的目录显式启用分析缓存写入，编辑器侧只读。缓存可删除并重建，作者文件由工具只读访问。两个适配供内部分析与正式测试调用，ProjectManifest、EditorAssetIndex 和默认 Cook 仍服务现有项目。所有权归属、缓存格式及数据输入边界见[阶段 1 验收](../../../docs/superpowers/plans/2026-12-26-asset-stage-one.md)。

| 调用场景 | 调用方提供 | 调用方取得 |
| --- | --- | --- |
| 浏览与诊断（阶段 1） | 挂载根、项目策略和已选处理器 | 磁盘 Registry 快照、产品声明、各类依赖和引用诊断 |
| 内建 Cook 规划（阶段 2） | 同轮磁盘快照、入口、目标、领域和交付规则 | 产品闭包、生效依赖、实际构建输入、预期输出和缓存域 |
| 候选交接（阶段 2） | 已绑定并校验的构建结果、原件交付规则、隔离目标根 | 分域产品与物理成员表、工具侧输入清单、候选复核结果 |

Registry 封装可重建的 Asset Database。阶段 2 的磁盘 Cook 会话固定同轮快照，沿 Runtime Local 的生效 Hard 和 Soft 引用闭包选择产品，记录外部依赖和原件排除。构建规划器封装实际输入及预期结果，PanguBuildTool 校验缓存命名值并与本轮 ProductId 绑定。候选接收前复核作者输入、成员和清单。

显式入口为 `PanguBuildTool cook-builtin --request <request.json>`。正式测试中的 [`BuiltinCook.Command`](../../../Tests/BuildTools/PanguBuildTool/BuiltinCookIntegrationTests.cpp) 生成可运行的 v1 请求并验证冷建、热建和错误返回。详见[完整回归](../../../docs/superpowers/plans/2026-12-27-asset-stage-two.md#阶段验收记录)。

阶段 3 使用 `PanguBuildTool stage-assets --request <request.json> --batch <batch>`，在同一 Cook 会话内复核策略、作者输入和实际载荷，生成 Catalog v1 和物理描述。成功回执绑定 ProjectId、目标、批次及描述摘要，桌面回执同时给出实际部署根。包布局由打包器按本轮回执校验全部非原生成员。[阶段 3 验收与交接](../../../docs/superpowers/plans/2026-12-27-asset-stage-three.md#验收记录与交接)

规则由[资产规范](../../../wiki/runtime/assets.md)和[发行规范](../../../wiki/foundation/shipping.md)维护。
