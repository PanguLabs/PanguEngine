# ADR-0035 IoStore 风格的 I/O 分层与寻址选择

**状态**　Accepted，2026-12-25。已确认 IoStore 风格分层、运行时逻辑寻址、构建侧 DDC 与 CAS 分工、分发侧按块和内容判断变化。具体键编码、存储格式和交付阶段仍为提案。尚未实施。

## 已确定的边界

沿用 [ADR-0030](0030-asset-product-identity.md) 的 ProductId。Catalog 描述产品与可独立读取的数据单元（Chunk），IO Dispatcher 负责读取，散文件和 Container 是可替换的存储后端。取消此前的独立 Pak 归档方案。普通文件接口继续服务配置、存档等用途。只借鉴架构，不要求兼容 UE 文件格式。

## 评估

Chunk 是读取粒度，内容寻址（CAS）是根据字节确定存储键的规则。两者可以同时使用。为便于比较，下表中的逻辑寻址指块的名称独立于内容，CAS 指按块内容摘要查找不可变字节。两种方案都可以集中打包、按需读取并校验数据。

| 场景 | 逻辑 ChunkId | 以内容摘要寻址 |
| --- | --- | --- |
| 同一纹理修改像素 | 块的用途不变，换版本后解析到新字节。缓存必须区分快照 | 新内容取得新地址，旧目录仍引用旧内容 |
| 两个产品字节相同 | 身份独立，若需省空间还要查重 | 可共用字节，Kind、依赖和领域实例仍归各自产品 |
| Mip 或 LOD 按需读取 | 可直接表达产品内的用途和序号 | 同样可行，需在目录中把用途和序号映射到摘要 |
| 只读移动包 | 构建时可直接生成按块定位的范围表 | 可生成摘要到范围的表。无需每次读取前重新计算地址 |
| 多版本构建、分发与回收 | 跨版本复用需比较内容或维护额外索引 | 可按缺失摘要传输。共享存储须保护仍被目录、构建或会话引用的对象 |

## 混合寻址决策与成本

| 环节 | 已确定的查找关系 | 责任 |
| --- | --- | --- |
| 项目分析 | Asset Database 按项目、源与产品记录状态 | 记录发现结果、依赖及最近发布状态，供分析和诊断 |
| 构建复用 | Derived Data Cache（DDC）按 BuildKey 查结果描述 | 判断任务输出是否可复用。一个结果可包含多个产品和块 |
| 内容存储 | Content-addressable Storage（CAS）按 ContentHash 查不可变字节 | 相同内容可共享，保留各自的产品身份、依赖与格式 |
| 运行时 | 固定存储视图内用 ChunkId 请求数据 | 分派到散文件或 Container 后端，按内容摘要校验 |
| 分发 | 按 ChunkId 对齐新旧映射，按 ContentHash 判断内容变化 | 可复用相同内容，新目录决定产品与依赖。ContainerId 在目标版本内定位物理容器 |

三个工具侧职责可以共享存储实现，无需三套独立服务。DDC 命中仍要核对产品映射、版本和实际字节。CAS 存有相同字节并不能证明本次构建任务可以跳过。删除任何构建缓存不得影响已发布版本。首版建议每个产品只提供一个主块，直接由 ProductId 推导，无需附加随机 ID。

以包级解压后的 Cook 字节计算内容摘要，保留领域编码。DDS 与 KTX 即使来自同一 PNG 也不能假定相同。压缩算法改变可以保留内容摘要，但压缩后的物理文件需独立核对。使用摘要校验文件本身并不构成 CAS。相同内容可能为提高顺序读取效率而在不同容器各存一份。

## 证据与待决问题

Epic 的 [IO Dispatcher](https://dev.epicgames.com/documentation/en-us/unreal-engine/API/Runtime/Core/FIoDispatcher) 按块标识读取，[TOC 记录](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Core/FIoStoreTocChunkInfo?application_version=5.8) 同时有块标识和摘要。[Zenserver](https://dev.epicgames.com/documentation/en-us/unreal-engine/using-zen-storage-server-as-cooked-output-store-for-unreal-engine) 用内容寻址复用 Cook 产物。[Bazel 的缓存设计](https://bazel.build/versions/9.4.0/remote/caching) 也分开记录构建结果与内容。

OriginGame 现有产物的探索性抽样中，Windows Modular Release 部署目录与 Android Modular agdkDebug 暂存目录各有 7 个编译文件，各自内部均无重复。两者共有 3 个相同文件，共 3,445 字节，占合计 15,514 字节的约 22.2%。按完整文件长度与 SHA-256 比较，包含输入索引，未计算索引开销、文件系统分配和压缩。样本来自已有构建，未控制源码版本和配置，不能用作收益预测或验收基线。

实施时先比较同一目标、同一输入的两次干净 Cook，再测连续修改、跨平台和多项目构建。分别记录唯一字节比例、实际磁盘占用、补丁传输量、索引内存、冷读耗时和回收开销。共享范围与回收按 [ADR-0040](0040-derived-data-cache.md) 限定在同一 Engine 的兼容内容与各自独立的项目域。请求调度见 [ADR-0043](0043-chunk-dispatch.md)。在线分发和细粒度流送另行评审。

[构建缓存规范](../runtime/assets.md#构建缓存与内容存储) · [运行时规范](../runtime/assets.md#数据块与存储后端) · [发布目录提案](0034-asset-catalog-and-package.md)
