# 桌面性能基准

在仓库根运行 `cmake -P Benchmarks/RunAcceptance.cmake`，即可在当前 Windows、Linux 或 macOS 宿主构建并验收 Modular Release 和 Monolithic Release。使用正式桌面工具链环境。Windows 使用仓库下的 `Build/Windows`，Linux 和 macOS 分别使用 `$HOME/PanguEngineBuild/Linux` 和 `$HOME/PanguEngineBuild/macOS`。

| 程序 | 场景 | 手动采样说明 |
| --- | --- | --- |
| PanguModuleBenchmarks | 模块身份、作用域和 Catalog 创建，共 6 项 | [Module](Module/README.md) |
| PanguLogBenchmarks | 提交、丢弃、故障报告和刷新，共 6 项 | [Log](../Tests/Log/README.md) |
| PanguTaskBenchmarks | 串行、Taskflow 与 TaskScheduler，三种依赖形态及两种 Worker 配置，共 18 项 | [Task](Task/README.md) |
| PanguMetaAccessBenchmarks | 直接访问、生成访问、描述查询，共 3 项 | [Meta](Meta/README.md) |
| PanguFlecsAssertBenchOn、PanguFlecsAssertBenchOff | 同一 ECS 负载，分别运行断言 On 和 Off，仅适用于 Monolithic Release | [ECS](../Tests/ECS/README.md) |

专项逐个启动程序。Google Benchmark 使用 dry run 核对预期场景和错误、跳过标记，Log 使用自有采样入口并核对六项输出。构建、启动、场景或输出检查失败时命令返回非零。正式性能比较请使用表中采样协议。

只构建当前配置时，在 PowerShell 执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/build.ps1 benchmarks
powershell -NoProfile -ExecutionPolicy Bypass -File Scripts/build.ps1 benchmarks -LinkMode Monolithic
```

Linux/macOS 使用 `bash Scripts/build.sh benchmarks`，Monolithic 加 `--link-mode Monolithic`。脚本关闭正确性测试并开启两个默认关闭的基准开关。直接配置时，`PANGU_BUILD_BENCHMARKS` 选择 Module、Log、Task 及适用的 ECS，`PANGU_BUILD_META_BENCHMARKS` 独立选择 Meta。

程序位于 `<平台 BuildRoot>/Benchmarks/<模式>/<配置>/Bin/`。需要单独重建时，在已配置的树上运行 `cmake --build <基准构建目录> --target PanguLogBenchmarks`。仓库的 `benchmarks` 命令会将同一目录的配置和编译串行化。直接调用 CMake 或手动采样时，请协调该目录的并发使用。正式采样可按需指定输出文件。
