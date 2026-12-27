# 派生数据缓存

> Partially Frozen · 2026-12-27 · 宿主静态库、工作区隔离、任务事务和 Cook 接入已实现并过三桌面验收。API 名称、布局及文件编码属于首版实现选择。

[ADR-0040](../decisions/0040-derived-data-cache.md) · [设计规格](../../docs/superpowers/specs/2026-12-26-derived-data-cache-design.md)

## 使用者和所有权

[DerivedDataCache](../../Source/Developer/DerivedDataCache/) 是宿主工具可私有链接的静态库。阶段 2 的 PanguBuildTool 已接入资产转换。资产转换、Shader 编译及编辑器派生数据可直接使用，Cache 不要求 AssetId、ProductId、World 或 EngineHost。Runtime Game 使用已发布产品，不能依赖开发缓存。Asset Database 由 Registry 独立维护。C++ 编译、构建工具和 Meta 的既有缓存保持各自规则。

| 域 | 可复用范围 | 写入规则 |
| --- | --- | --- |
| Engine | 同一 Engine checkout、同一宿主上兼容的 Engine 和 Engine Plugin 任务 | 只接受由 Engine 拥有且不含项目私有输入的派生任务 |
| Native Project | 当前实际工作区及其 Project Plugin | 不查询其他 Project 缓存。相同 ProjectId 的不同工作区仍隔离 |

项目请求 Engine 产物时可以命中共享 Engine 域。项目覆盖或项目私有输入参与的变体落入项目域。不能把任意项目内容提升为 Engine 数据。各域独立预算、锁、清理和诊断。采用本机原生文件系统和已有 BuildRoot 隔离，跨平台与跨宿主不得复用二进制构建树。

## 记录和字节

- `Records/` 按 BuildKey 保存任务输出元数据及命名值集合。`Content/` 按 ContentHash 保存不可变字节。临时提交与损坏隔离分别在 `Temporary/` 和 `Quarantine/`。这些路径是当前首版布局。
- 只将影响结果的输入编码进 BuildKey。默认保守，纯转换可排除不影响字节的身份、路径和标签。输出内嵌身份时必须包含相关身份。命中后由调用方建立当前项目的产品映射。
- 查询、提交、统计和清理属于同一个接口。以单项任务为事务，先保护所有待提交内容，再写对象，最后发布整条记录。读取租约、写入保护和已提交记录都阻止回收。校验失败的对象隔离，同域同键经进程间协调最多自动重建一次。相同键对应两份已验证但不同的结果时拒绝发布并报告非确定性。
- 使用文件存储和跨进程保护，首版无常驻服务。读者和写者持有期间不可删除内容。BuildKey 互斥只协调相同任务，跨键的同摘要对象由内容层协调。锁、保护转移和崩溃恢复都在库内完成。按域独立配置磁盘预算、高低水位、保留空闲空间与清理策略，按 LRU 淘汰记录再回收不可达字节。无法安全清理时停止清理，必要时停止写入并允许构建走已验证的直出路径。

当前实现及统计口径见[库说明](../../Source/Developer/DerivedDataCache/README.md)，并发、恢复和三桌面增量成本见[阶段 2 验收](../../docs/superpowers/plans/2026-12-27-asset-stage-two.md#阶段验收记录)。
