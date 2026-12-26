# DerivedDataCache

面向宿主工具的通用缓存库，尚未实现。调用者选择缓存域，提供构建键、期望的命名值和生成操作。命中与重建均返回有寿命保护的完整结果，另行报告缓存降级或冲突。

- 纹理转换和 Shader 编译可使用不同的键空间。记录不要求 AssetId 或 ProductId。
- 调用者在结果保护期内完成物化，不能保存临时内容路径当作交付文件。已发布内容独立于缓存。
- 对象保护、租约转移、损坏隔离和清理由库内部协调。调用者不持有跨进程锁，也不操作 Records 或 Content 目录。

[缓存域规范](../../../wiki/foundation/derived-data-cache.md) · [并发与故障验收](../../../docs/superpowers/specs/2026-12-26-derived-data-cache-design.md#验收)
