# 资产编辑器

> Partially Frozen · 2026-12-31 · 阶段六已接入多根索引、作者文档保存与撤销、预览、PIE 和正式 OriginGame。具体接口和文件编码仍按各自的冻结状态执行。[实施及验收记录](../../docs/superpowers/plans/2026-12-30-asset-stage-six.md#执行记录)

[ADR-0044](../decisions/0044-asset-editing.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-asset-editor-design.md)

## 作者工作流

Editor Core 消费 [Registry](assets.md#作者索引与构建数据库) 的磁盘索引并叠加未保存文档。Frontend 发起导入、批量确认、搜索、引用反查、拖放与撤销。浏览和诊断不需要可写构建缓存。保存、导入或检测到磁盘变化后自动请求增量构建，正式 Shipping 仍显式触发。

- 编辑器导入且来源明确的新文件可自动创建身份。外部新增但无法判明身份时批量确认；已知丢失的 .meta 应恢复。只读 Engine 和 Plugin 源不得由项目编辑器补写。无歧义的成对移动保留 ID，导入和删除事务失败不能破坏原件。
- 以稳定身份和文档修订号提交编辑，保存与磁盘版本冲突时保留未保存内容。删除检查包含磁盘与内存引用、初始映射、构建预设和 Cook 规则。默认资产、标签和导入设置显示最终值与来源。
- 同一宿主共享当前产品。可见内容更新遵循 [稳定记录](assets.md#稳定记录与内容更新)。Texture、Material 自动热重载，Mesh 按宿主策略。Scene、Prefab、InputMapping 的修改重启 PIE 才影响已有模拟。

## 更新事务

Asset Manager 统一协调[依赖组更新](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#更新事务的唯一入口)，提供反向索引、Revision 和通知。编辑器只提交变更并展示结果，不独立提交资产、修改恢复来源或回收旧载荷。领域自行确定重新验证、更新缓存或重建的范围。Prepare 仅协调必要消费者，Commit 在安全点一次提交相互依赖的候选，Notify 交付拥有型事件，Retire 等待实际保护解除。通知不递归提交。领域内部可批量去重。禁止把无关领域捆绑到全局更新事务。

Editor 能在缺失或失败时给出可见替代和原始错误。PIE 默认严格，显式允许替代才可降级。替代内容不改变真实身份或就绪状态。
