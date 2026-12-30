# ADR-0042 领域加载、持有与闲置回收

**状态**　Accepted，2026-12-26。补充 [0036](0036-host-shared-asset-manager.md)、[0037](0037-soft-asset-references-and-load-handles.md) 和 [0038](0038-stable-asset-records.md)。替代 [0032](0032-asset-importer-and-builder.md) 的直接解码器接线提案与 [0033](0033-runtime-asset-manager.md) 的零持有立即回收基线。

**实施进度**　阶段 4 已接入宿主共享加载、显式借用和预算回收。阶段 5 在 Game 迁移副本中接入首次可见装配、跨场景组提交和按设备完成证据回收。编辑器未保存视图与正式项目切换留给后续阶段。[平台验证边界](../../docs/superpowers/plans/2026-12-29-asset-stage-five.md#执行记录)

## 背景

共享记录需要避免重复解码、Worker 递归等待和区域往返引起的反复加载。资产可用性与设备可用性也需要分别判断。

## 决策

领域 Module 注册 Loader。Asset Manager 分阶段协调加载和 Hard 持有，CPU Ready 与 GPU Ready 独立。强句柄保护记录，显式借用保护字节。加载句柄在完成后继续保活并允许多次取得强句柄。零外部持有且没有依赖持有时进入有预算的 Idle，支持显式安全回收。禁止强持有环与 Hard 环。

## 取舍与待验证事项

不引入对象 GC，也不强迫每个 Loader 实现调度器。代价是需验证并发提升、取消、依赖链级联回收、预算和卸载顺序。具体容器、限额和性能指标待定。[运行时资产管理](../runtime/assets.md#运行时资产管理)
