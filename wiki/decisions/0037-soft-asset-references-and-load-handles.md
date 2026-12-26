# ADR-0037 软资产引用与加载请求句柄

**状态**　Accepted，2026-12-25。修订 [ADR-0036](0036-host-shared-asset-manager.md) 的引用和请求管理方案。每个使用资产的 EngineHost 仍共享一个管理器。已确认职责和名称，版本持有和快照选择由 [ADR-0038](0038-stable-asset-records.md) 替代。[ADR-0042](0042-asset-loading-and-residency.md) 补充 Get 返回强句柄、跨线程借用与成功请求保活。回调形式及内部缓存布局仍为 Draft。尚未实施。

## 背景与取舍

原设计让轻量资产会话同时承担请求归属与版本选择。一个 World 内的两次加载可能需要不同版本，两个消费者又可能共享同一次读取。用会话表达这些关系会给使用者增加一层创建、关闭和撤销顺序。

参考本地 UE 5.8.4 分支 `f45729c0b6f0` 的 `SoftObjectPtr.h`、`PersistentObjectPtr.h` 和 `StreamableManager.h`。借鉴 `TSoftObjectPtr` 的身份、弱解析与显式加载能力，以及 `FStreamableHandle` 的请求控制和组合能力。Pangu 继续按 ProductId 寻址，由调用方提供宿主的管理器，避免隐式选择另一个 EngineHost。

## 决策

- 取消独立资产会话。消费者直接向 AssetManager 加载，统一解析当前资产。取消与交付由请求句柄管理。
- `AssetRef<T>` 是可序列化的软引用。保存身份，允许弱缓存解析结果，提供无 I/O 查询以及显式同步和异步加载。只序列化身份，保留原有 ID 与 SubId。资产依赖的 Hard / Soft 策略仍由字段描述决定。
- `AssetHandle<T>` 持有稳定资产记录。`AssetWeakHandle<T>` 只观察原有代次。产品释放后，软引用可以按身份再次解析，旧弱句柄不能转向重新加载的记录。
- `AssetLoadHandle` 表示逻辑请求，管理完成通知、取消和结果释放。批量操作复用组合加载句柄。独立请求即使合并了底层 I/O，也各自拥有交付权。

## 后果

消费者负责保管请求句柄及已经取得的强句柄。World 退出不触发管理器整体关闭。内容更新不使仍存活的记录或其弱缓存失效。强弱句柄的后续访问读取当前已提交内容。沿用 [ADR-0033](0033-runtime-asset-manager.md) 中仍有效的读取校验与回收约束。

[资产规范](../runtime/assets.md#身份所有权和借用) · [接口与验收规格](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#资产引用与句柄)
