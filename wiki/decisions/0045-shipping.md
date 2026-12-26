# ADR-0045 独立目录、Plugin 交付与 Shipping

**状态**　Accepted，2026-12-26。仅确认下述设计，尚未实施。

## 背景

Engine 资产需要跨项目复用，正式包要裁剪，插件可以晚于基础游戏交付。

## 决策

修订 [0034](0034-asset-catalog-and-package.md) 的单目录提案。按 Owner 独立生成 Catalog，按 Provider 安装，宿主统一索引。可选分发单位复用 Plugin。ProjectId 与 ShippingId 分离，Shipping 策略与编译配置正交。

## 取舍与待验证事项

分发身份写进每个引用会增加迁移成本。由清单记录归属，分离发布基线与部署事务。平台符号和兼容性校验成为发行条件。传输与签名服务另议。

[权威规范](../foundation/shipping.md)
