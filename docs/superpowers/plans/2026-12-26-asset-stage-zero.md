# 资产系统阶段 0 接入验证 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**目标**　为 GeometryTF 完整字节可复现、构建批次交接和跨场景纹理恢复分别提供可重复的正式测试。

**架构**　由 Forge 写出稳定字节，Pangu 宿主只读校验后发布。隔离构建图模拟生产和消费，Renderer 用测试后端验证更新事务及设备重开。沿用 [ADR-0046](../../../wiki/decisions/0046-developer-libraries.md) 的库边界。

**技术栈**　C++23、Clang、CMake 4.0+、Ninja、CTest、GoogleTest、The Forge v1.63。

**规格**　[阶段 0](../specs/2026-12-25-asset-system-design.md#阶段-0-接入验证) · [Shipping 构建期交接](../specs/2026-12-26-shipping-design.md) · [稳定记录](../../../wiki/decisions/0038-stable-asset-records.md)

## 全局约束

- 基线为 `feat/asset-system` 的 `b9235e09`。保留无异常、RTTI、第三方源码和原项目入口。遵守 [C++ 规范](../../../wiki/foundation/cpp-guidelines.md) 与 [测试维护规范](../../../Tests/README.md)。
- [DDC](../specs/2026-12-26-derived-data-cache-design.md) 将在阶段 2 的 Cook 接入时消费转换器补丁指纹。[Task](../specs/2026-12-26-task-system-design.md) 与 [IO](../specs/2026-12-26-io-system-design.md) 的运行时协作留到阶段 4。[编辑器](../specs/2026-12-26-asset-editor-design.md) 联调留到阶段 6。
- 测试在独立目录执行。临时记录限于 `.superpowers/sdd/asset-stage-zero/`。阶段 0 不发布新项目格式、正式部署器或游戏侧热重载 API。

## 评审重点

1. 同宿主进程地址变化不影响最终字节，修改顶点仍改变内容。
2. 未知布局、越界或截断时保留原发布。
3. 一次配置后增删、更名和根级成员即刻生效。
4. 生产失败后即使旧描述完整，消费者仍须拒收。
5. 第二处纹理准备失败时，两处均保留上次成功内容和恢复来源。

### Task 1: 稳定 GeometryTF（修订）

**接口**　取代 `007f7c54` 的二进制改写方案。`ForgeAssetPipelineCmd -pgltf` 直接输出稳定的静态网格，`PanguRenderAssetTool validate-mesh <candidate>` 只读检查候选。保留 `cda98cf0` 的索引检查和 `1fcadedf` 的 Apple 编译边界。

- [x] 扩展 `Tests/Renderer/Acceptance/ConvertAssets.cmake`，直接调用转换器，确认原版输出与发布文件不同。保留 wall、mixed 各四次完整比较、顶点变化及不变输入零重转。
- [x] 在 `Source/ThirdParty/TheForge/Patch/` 增加 0004，由 `BuildTools/ForgeAssetPipeline/CMakeLists.txt` 校验输入、输出摘要并编译构建树副本。仅清除读取器重建的指针，保持段长和数据不变。
- [x] `Private/GeometryOutput.h/.cpp` 和 `Private/Main.cpp` 改为只读校验。更新 `cmake/PanguRenderAssets.cmake` 与 `cmake/ConvertRenderAsset.cmake`，让补丁参与增量构建。运行 A，确认指针污染、非法布局被拒绝，截断与越界不破坏原发布。
- [x] 在干净提交执行 B，复验补丁版转换器的场景部署。

## 任务 2　固定构建批次

**位置与接口**　在 `Tests/BuildTools/PanguBuildTool/CMakeLists.txt` 和 `Tests/CMakeLists.txt` 登记 `AssetBatch`，同目录 `AssetBatchTests.cmake` 驱动一次配置的 Ninja 夹具。生产和消费通过同批描述与独立的预期批次交接。平台接线留到阶段 3。

- [x] 构造根级 catalog.json、嵌套产品及源文件与 .meta 排除项，逐轮检查增加、移动、删除和空集合。运行 C，确认旧批次负例能检出错误接纳。
- [x] 生产端验证暂存文件后原子提交，消费端绑定项目、目标、批次、暂存根和目录摘要。第二轮注入失败，确认消费未执行，直接交给消费端旧描述亦失败，修复后可重试。
- [x] 运行 C，核对一次配置和每次精确集合。提交建议为 `test: 验证构建期资产批次交接与失败隔离`。

## 任务 3　共享纹理的恢复来源

**位置与接口**　扩展 `Tests/Renderer/{SessionTests.cpp,FakeFrameBackend.h}`，在 `Source/Runtime/Renderer/Private/{RenderSceneStore.h,RenderSceneStore.cpp,FrameBackend.h}` 增加内部更新事务，按需接入 `RendererSession.cpp`。沿用 `LoadTexture(SceneId, std::string_view)` 与现有材质引用，实际 Forge 设备替换留到阶段 5。

- [x] 在 SceneRecovery 用同一 Session 的两个场景加载相同逻辑键，记录 TextureId 和材质。运行 D，确认基线无法更新或恢复错误。
- [x] 全部准备成功后统一提交绑定和来源。让第二处准备失败，确认候选撤销。成功和失败后各重开，检查两处内容标记、原有引用和恢复次数。
- [x] 运行 D，保留关闭和旧恢复用例。提交建议为 `feat: 验证跨场景纹理更新与恢复的一致性`。

## 定向验收

从仓库根执行，要求非空且全部通过。改动的自有 C++ 运行 clang-format 与所对应编译数据库的 clang-tidy。桌面复验使用同一源码和各自宿主 preset。

```powershell
cmake --preset windows-tests
cmake --build --preset windows-full
# A
ctest --preset windows-full -R '^Renderer[.]ConvertAssets$' --no-tests=error --output-on-failure
# B
ctest --preset windows-full -R '^Renderer[.]SceneAssetDeployment$' --no-tests=error --output-on-failure
# C
ctest --preset windows-full -R '^BuildTools[.]PanguBuildTool[.]AssetBatch$' --no-tests=error --output-on-failure
# D
ctest --preset windows-full -R 'SceneRecovery[.]' --no-tests=error --output-on-failure
```

- [x] 归档各项实测结果、提交与未覆盖范围。
- [x] 清理临时工作区 `asset-stage-zero/` 和 `2026-12-26-asset-stage-zero/`。

**收尾**：评审修复提交 `5233cfe6` 随功能分支压缩合入 `main`（`25d06884`），两者文件树一致。合并后 Windows 定向复验 A、C、D 共 11/11 通过；B 的验收记录见下文，合并后未重复执行。未运行全量测试。

## 写入器补丁复验（2026-12-26）

- 基于 `1fcadedf`。应用补丁前，直接转换 wall 的第一份原始文件就与宿主改写后的发布字节不同。改用 `0004` 后，Windows、Linux、macOS 的 A 各 1/1 通过。wall、mixed 各直接转换两次，与各自的发布文件逐字节相同。Mac 首轮期间补丁上下文变更触发重配，固定补丁后复验通过。
- Windows B 首次因 Git 锁检测到未提交改动（`dirty=ON`）而拒绝配置。提交补丁后在干净的 `7a32a841` 上完成对应构建，B 1/1 通过，未放宽版本锁。
- Windows 自有工具 `clang-format` 和实际编译数据库 `clang-tidy` 通过。另验输入、输出摘要不符均拒绝，正确补丁可应用。补丁指纹只进入网格转换命令，不进入纹理命令。

## 评审修复与定向回归

- `8838233a` 的批次夹具：新增缺失批次负例，修复前生产端错误接纳，修复后生产和消费均在访问暂存根前拒绝。另以合法暂存根和摘要、仅批次字段错误的描述验证拒收。
- `93609a86` 的恢复测试：按场景成对保存纹理与材质，保留成功、失败及重开后的内容和引用检查。
- 转换测试在 Python 优化模式下原先只调用一次合法候选校验，跳过八个负例。改为显式执行并检查退出码、诊断和文件内容。Windows 设置 `PYTHONOPTIMIZE=1` 后 A 1/1、C 1/1、D 9/9 通过。`clang-format` 通过，`clang-tidy` 仅报告未修改行的 11 条逗号风格建议。
- 本次修改仅涉及测试和计划；未复跑 Linux、macOS 或全量测试。正式平台部署、真实 GPU 替换与编辑器联调仍属后续阶段。
