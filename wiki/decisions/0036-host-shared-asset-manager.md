# ADR-0036 EngineHost 内共享资产，World 独立运行

**状态**　Accepted（宿主共享与 World 隔离），2026-12-25。替代 [ADR-0033](0033-runtime-asset-manager.md) 中每个资产会话独占管理器、缓存和预算的选择。保留其分层校验、显式持有、版本恢复与安全关闭约定。轻量会话与纯身份引用的原提案已由 [ADR-0037](0037-soft-asset-references-and-load-handles.md) 替代。按 World 固定版本的方案由 [ADR-0038](0038-stable-asset-records.md) 替代。尚未实施。

## 背景

UE 5.8.4 的同进程 PIE 复制 World，普通外部资产可以共享，关卡内部对象按 PIE 实例重映射。参考本地 UE 5.8.4 分支 `f45729c0b6f0` 的 `UAssetManager::Get`、`UWorld::GetDuplicatedWorldForPIE` 和 `FSoftObjectPath::FixupForPIE`。另见 [Epic 资产管理](https://dev.epicgames.com/documentation/en-us/unreal-engine/asset-management-in-unreal-engine)与[编辑器内试玩](https://dev.epicgames.com/documentation/en-us/unreal-engine/ineditor-testing-play-and-simulate-in-unreal-engine)。

Pangu 采用共享外部资产和隔离运行状态的原则。PIE 保留现有从内存文档合成新 World 的流程。Pangu 的强类型身份、稳定记录与内部载荷更新不依赖 UObject、GC 或 PIE 路径前缀。

## 方案取舍

| 方案 | 影响 |
| --- | --- |
| 每个会话独占管理器 | 隔离简单，但重复读取、预算和恢复状态分散 |
| 各会话独立管理器，共用字节缓存 | 减少部分重复数据，仍需跨管理器协调读取、预算和关闭 |
| 每个启用资产的 EngineHost 共用一个管理器 | 同一产品版本的读取、持有和预算集中管理，必须按调用方区分取消与关闭 |

## 决策

采用第三种。Application 的宿主装配层为每个使用资产的 EngineHost 创建一个 Asset Manager，向消费者显式传递访问能力。同一进程的不同宿主互不共享。无资产消费者无需创建管理器。遵守 [EngineHost](../core/engine-host.md) 的依赖方向。

Editor、预览和同进程 PIE 默认从活动 Catalog 解析新请求。World 持有各自的实体、游戏状态和可变实例。只读产品、在途读取和 CPU 预算由宿主内的管理器共享。消费者持有各自的加载请求句柄，共享当前内容。退出一个 World 不能撤销其他使用者的请求或产品。

使用可重新解析的软引用 `AssetRef<T>`、持有稳定记录的 `AssetHandle<T>` 和只观察已有记录的 `AssetWeakHandle<T>`。更新成功后原句柄访问当前内容。World 的可变状态仍独立，保留失败回退和设备重开能力。

## 后果与待决事项

同一记录只公开一份当前内容。跨场景 GPU 复用及具体 C++ 接口需另行验证。共享运行时产品不会改变构建缓存归属，也不要求分进程的编辑器与游戏共享内存。

[运行时资产管理](../runtime/assets.md#运行时资产管理) · [运行时契约与验收](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#运行时契约)
