# Meta 访问基线

默认关闭 `PANGU_BUILD_META_BENCHMARKS`，复用 Meta 宿主夹具与固定版本 Google Benchmark，支持关闭 Engine 测试后独立构建。三项分别测量本地对象直接读写、同语义生成成员访问、每次重新经过 Host/Module Gate 与 RTTI 查询的描述借用。描述场景包含 Pin 获取/释放；启动与关闭属于基准准备，不计入循环。数据是延迟基线，不代表加载或指令缓存强制清空后的延迟。

从[基准构建入口](../README.md)选择 Modular 或 Monolithic。进入相应的 `Bin/` 后运行 `./PanguMetaAccessBenchmarks --benchmark_min_time=0.1s --benchmark_repetitions=3`，在 Windows 使用 `.\PanguMetaAccessBenchmarks.exe`。保留源码版本、宿主、链接模式和原始输出以便比较。

2026-11-11 首次基线：Windows、Clang 23.1.5（以实际 binary 核对，旧 CMake cache 曾显示 23.1.0）、Release（`-O3 -DNDEBUG`）、12 逻辑处理器 / 3700 MHz；以上命令的 3 次重复 wall-time 均值如下。对应历史提交为 `78c8306`；这是短时微基准，不构成跨机器性能保证，也不能用小于噪声的差异断言生成访问更快。

| 模式 | DirectAccess | GeneratedAccess | DescriptionColdQuery |
| --- | ---: | ---: | ---: |
| Modular | 1.07 ns | 1.04 ns | 45.0 ns |
| Monolithic | 1.05 ns | 1.01 ns | 36.8 ns |
