# Taskflow

Taskflow v4.1.0 固定到 Git 子模块提交 `45366fe5bc4f2f8ec9aa590b40c504e296886865`。上游使用 [MIT 许可证](Repo/LICENSE)。[上游版本](https://github.com/taskflow/taskflow/releases/tag/v4.1.0)

初始化仓库依赖时检出此提交。CMake 使用本地子模块头文件，配置期间不下载源码，也不配置上游测试或示例。头文件目标 `ThirdParty::Taskflow` 仅由 `Pangu::Task` 私有链接，`TF_DISABLE_EXCEPTION_HANDLING=1` 仅应用于 `TaskflowExecutor.cpp`。

按 [ADR-0047](../../../wiki/decisions/0047-adopt-taskflow.md)，Taskflow 是 `Pangu::Task` 长期采用的 CPU 任务执行后端。适配层先校验 Worker 数量，再构造执行器。任务经 `silent_async` 投递，排空用 `wait_for_all`，业务错误经 Pangu 的 `Status` 返回。
