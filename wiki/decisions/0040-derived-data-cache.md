# ADR-0040 通用派生缓存与缓存域隔离

**状态**　Accepted，2026-12-26。仅确认下述设计，尚未实施。

## 背景

资产、Shader 与编辑器派生计算均可能得到可复用字节，部分任务没有产品身份。

## 决策

用 DerivedDataCache 封装 Records 与 Content。相同 Engine 的兼容消费项目共享 Engine 缓存，每个 Native Project 的实际工作区独占项目缓存。仅影响结果的身份进入键。修订 [0031](0031-asset-registry-and-database.md) 与 [0035](0035-chunk-and-content-addressing.md) 的封装及缓存范围。

## 取舍与待验证事项

避免每次按 ProductId 重算，也避免全机器混用项目内容。跨进程写入、自愈和清理必须协调。远程存储及服务化暂缓。

[权威规范](../foundation/derived-data-cache.md)
