# ADR-0038 稳定资产记录与内容热重载

**状态**　Accepted，2026-12-25。取消同一宿主中按 World、调用者或句柄选择资产内容版本的机制。修订 [ADR-0033](0033-runtime-asset-manager.md)、[ADR-0036](0036-host-shared-asset-manager.md) 与 [ADR-0037](0037-soft-asset-references-and-load-handles.md) 涉及版本选择和持有的部分。尚未实施。

## 背景

原设计允许预览和 PIE 对同一 ProductId 分别固定不同的 Catalog。每次更新需要传播新句柄，并处理同一宿主中长期并存的内容与恢复来源。当前需求是编辑共享纹理后，所有引用者继续使用原来的资产对象，并在更新成功后看到相同内容。

参考 UE 5.8.4（本地分支 `f45729c0b6f0`）的普通纹理重导入路径。`InterchangeTextureFactory.cpp` 中的重导入可复用已有 UTexture，`Texture.cpp` 的 `UTexture::UpdateResourceWithParams` 释放旧渲染资源并创建新资源。参见 [UTexture::UpdateResource](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/UTexture/UpdateResource)。借鉴的是对象身份与底层资源分离。Pangu 的准备、失败回退和安全点提交规则由自身的所有权契约决定。

## 决策

每个启用资产的 EngineHost 有一个 AssetManager。同一管理器内每个 ProductId 最多有一个活跃记录，所有 World 共享。每条记录只公开当前内容。无按版本查询的接口，也没有按 World 固定目录的选项。需要独立运行状态时使用实例数据，需要两个可独立引用的纹理时使用不同产品身份。

| 事件 | Generation | Revision | 对已有句柄的影响 |
| --- | --- | --- | --- |
| 首次加载成功 | 取得当前槽位代次 | 从 1 开始 | 强弱句柄指向该记录 |
| 兼容内容成功替换 | 保持 | 递增一次 | 原强句柄和原弱句柄提升后的新访问都看到当前内容 |
| 更新失败、无内容变化或仅重建设备 | 保持 | 保持 | 继续使用已提交内容 |
| 卸载后重新加载 | 使用新的记录身份，复用槽位须换代 | 从 1 开始 | 旧弱句柄失效，软引用可按身份重新解析 |

更新期间，候选数据不对业务开放。既有借用及在途上传、命令可以短暂保留旧载荷，结束后按 CPU 和 GPU 各自的完成条件回收。强句柄维持记录存活，不永久保留取得句柄时的字节。已提交的恢复来源随内容一起切换。

## 影响

继续保留 [ADR-0034](0034-asset-catalog-and-package.md) 的磁盘发布、故障回退和 [ADR-0035](0035-chunk-and-content-addressing.md) 的 I/O 校验。构建历史、回退包和在途读取的内部来源不对业务提供版本选择。对不支持热重载的变更，延后到重启或安全重建，不能让同一记录同时公开两种内容。

[运行时规范](../runtime/assets.md#稳定记录与内容更新) · [设计与验收](../../docs/superpowers/specs/2026-12-25-asset-system-design.md#运行时资产管理验收)
