# ADR-0031 作者资产索引与构建数据库

**状态**　Accepted（仅索引与缓存封装），2026-12-25。补充 [ADR-0029](0029-asset-identity-and-catalog.md) 和 [ADR-0030](0030-asset-product-identity.md)，未冻结存储选型，尚未实施。

## 背景

[EditorAssetIndex](../../Source/Editor/SceneEditor/Core/EditorAssetIndex.h) 提供浏览和场景查找，[Scene Cook](../../BuildTools/PanguBuildTool/Private/SceneCook.cpp) 记录实际读取的依赖。自动发现启用后，新增文件没有旧依赖记录，编辑器还可能持有未保存的引用。两端需要一致的扫描规则，也需要区分磁盘、正在编辑的文档和已经发布的产品。

## 方案取舍

| 方案 | 优点 | 代价 |
| --- | --- | --- |
| 每次从头扫描、解析 | 实现简单，适合作为正确性基准 | 重启后重复解析，无法跨进程复用依赖提取结果 |
| 内存索引加版本化文件快照 | 可复用已有序列化依赖，读者之间独立，缓存损坏时可从头扫描 | 需要枚举并校验文件，快照变化时整份重写，有内存和写入成本 |
| SQLite 事务数据库 | 可按键查询、局部更新，适合大量记录 | 需接入宿主依赖、版本升级、锁管理与故障恢复，仍须验证源文件变化 |

## 决策范围与后果

确定编辑器和工具共享索引规则。存储方式建议第二种。编辑器和构建工具共用 C++ 扫描和依赖提取代码，各自持有不可变的 Asset Registry。按 [ADR-0035](0035-chunk-and-content-addressing.md)，Asset Database 缓存可再生的磁盘分析与最近发布状态，由当前宿主上的构建工具单写。原资产专用缓存封装由 [ADR-0040](0040-derived-data-cache.md) 的通用 DerivedDataCache 替代。Asset Database 仅由 Registry 实现访问。编辑器在进程内叠加未保存的文档。游戏只读取发布目录。数据库缺失时仍能独立构建，清空数据库不能改变资产身份或发布集合。

每次构建重新验证输入，编辑器可按 [ADR-0044](0044-asset-editing.md) 自动触发。逐文件校验仍有读取成本，优先复用解析、合成输入分析和实际 Cook 的结果。若实测瓶颈是读取源文件，替换数据库不会直接解决问题。

## 待决问题

在 OriginGame 和放大规模的夹具上分别测量枚举、摘要、解析、建图、数据库读写耗时及峰值内存，再决定是否需要分片、SQLite 或文件监视。见[架构草案](../runtime/assets.md#作者索引与构建数据库)与[验证设计](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#索引与数据库验收)。
