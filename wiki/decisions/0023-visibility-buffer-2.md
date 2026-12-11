# ADR-0023：正式场景渲染管线采用 Visibility Buffer 2.0

> 状态：Accepted。2026-12-11 确认选型，PanguEngine 接入与平台验收待完成。

## 背景与决策

PanguEngine 优先复用固定版本 The Forge v1.63 的场景渲染技术。讨论过的 TVB 1.0 通过间接绘制和硬件光栅化生成可见性。正式场景管线选用 TVB 2.0，复用 Forge 已提供的三角形分组和 Compute 光栅化路径，再根据可见三角形重建表面属性并着色。[上游方案说明](../../Source/ThirdParty/TheForge/Repo/README.md) · [TVB 2.0 样例](../../Source/ThirdParty/TheForge/Repo/Examples_3/Visibility_Buffer2)

## 后果与待定项

管线接入属于引擎 Renderer，Game Runtime 与后续 Editor 预览共享场景提交契约。后续需核实各目标 GPU 对接入所用 Shader 和资源格式的支持，测量实际场景成本。设备能力不足时的处理方式和对外场景接口由后续规格确定。[渲染接入规范](../runtime/rendering.md)
