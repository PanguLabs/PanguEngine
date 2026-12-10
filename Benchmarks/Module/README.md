# Module 性能测量

开启 `PANGU_BUILD_BENCHMARKS` 后构建 `PanguModuleBenchmarks`，独立于正确性测试。`ModuleIdentityParse` 和 `ModuleIdentityFormat` 分别测量固定合法 ID 的解析和格式化；`ScopeAccessBorrowRelease` 测量已准备好的 gate 上借用、读取和释放；`CatalogCreate/1`、`/8`、`/32` 使用预先准备的线性依赖，业务输入仍为 1/8/32 项，另包含 Foundation/Log/Module 三个必要基础常驻根，计时覆盖 ModuleManager::Create 和对应 Manager 析构。失败以 `SkipWithError` 标记，结果验收必须检查 JSON 中错误。dry run 仅为冒烟，不是性能基线。

在[桌面基准构建目录](../README.md)选择链接模式，进入对应的 `Bin/`。Windows 的采样命令如下，Linux/macOS 使用 `./PanguModuleBenchmarks` 和相同参数。输出文件由调用者选择。

```powershell
.\PanguModuleBenchmarks.exe --benchmark_repetitions=5 --benchmark_out=module.json --benchmark_out_format=json
```

当前 v1.10.0 的三桌面验收和 Windows 基线见 [验收记录](../../docs/superpowers/plans/2026-11-06-google-benchmark-1.10.0-validation.md)；旧 v1.9.5 基线保留为历史。

## 统一模式后的比较边界

两模式都显式构建并 dry run 全部六场景。CatalogCreate 的依赖业务输入和操作目的不变，但 Manager 接纳 Foundation/Log/Module 三个持久基础根；深复制、依赖检查及同步 Shutdown/析构成本仍在原区间，不用 PauseTiming 移走。Modular 的这些已链接 benchmark Query 是显式常驻集合，不测试动态 Load 吞吐。旧 StaticModuleHost 样本只有业务 Catalog，不能直接混合比较。新[验收记录](../../docs/superpowers/plans/2026-11-06-module-manager-link-modes-validation.md)分别保存模式/源码/JSON，dry run 不建立新性能基线。
