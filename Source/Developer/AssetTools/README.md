# AssetTools

阶段 1 已实现磁盘扫描、源身份及产品声明、资产域与依赖检查、不可变快照、结构化诊断和可重建的 Asset Database。PanguBuildTool 的内部 `InspectAssets` 与桌面 `AssetRegistryView::Refresh` 以同一 `ScanRequest` 进入 Registry。宿主提供挂载、领域策略、Schema 和目标配置。挂载缺少唯一的 Owner 时产生领域诊断。

构建侧可在隔离于作者根的目录显式启用分析缓存写入，编辑器侧只读。缓存可删除并重建，作者文件由工具只读访问。两适配供内部分析与正式测试调用，现有 ProjectManifest、EditorAssetIndex 和 Cook 继续处理原有项目。所有权归属、缓存格式及数据输入边界见[阶段 1 验收](../../../docs/superpowers/plans/2026-12-26-asset-stage-one.md)。

| 调用场景 | 调用方提供 | 调用方取得 |
| --- | --- | --- |
| 浏览与诊断（阶段 1） | 挂载根、项目策略和已选处理器 | 磁盘 Registry 快照、产品声明、各类依赖和引用诊断 |
| 规划 Cook（后续） | 磁盘索引、目标、入口和所需领域声明 | 带身份的产品与依赖闭包、实际输入、预期输出和缓存域 |
| 交付（后续） | 经校验的构建结果、交付策略和目标 | 分域 Catalog、确定的物理文件清单和归属诊断 |

Registry 封装可重建的 Asset Database。构建规划器负责将可复用的命名值与本次 ProductId 绑定，调用者无需了解缓存磁盘布局。平台暂存只消费交付结果，不重新扫描作者目录。

规则由[资产规范](../../../wiki/runtime/assets.md)和[发行规范](../../../wiki/foundation/shipping.md)维护。
