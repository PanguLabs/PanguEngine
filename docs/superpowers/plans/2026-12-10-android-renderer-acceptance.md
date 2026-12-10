# Android Renderer 真机验收收敛

目标是每个链接模式仅构建一个 OriginGame 产品 APK 和一个清屏测试 APK。共用 Android 模板、ADB 观察器和 SurfaceFlinger 呈现检查。

- [x] 将独立 NativeActivity 固定为 FirstFrame，移除夹具专用的网格选择、着色器部署和缓存分支。保留两个链接模式、Swappy、120 次呈现请求以及原生与 Java 销毁检查。
- [x] 四场景使用同一 OriginGame APK。检查两代窗口的像素、三角形换位换色和移动网格；保留默认场景验收。同步清理独立网格、三角形夹具中仅 Android 使用的代码以及现行说明。
- [x] 检查构建入口、两个包的资源和设备可用性，按实际执行情况记录结果。

## 验收记录

- ARM64 `agdkDebug` 的 Monolithic 和 Modular 都完成清屏应用及 OriginGame 打包。分别解包核对包名、原生入口库和资源：清屏 APK 无项目着色器，两个 OriginGame APK 均含 `Graph.vert`、`Graph.frag` 和 `MeshTransform.vert`。
- Gradle 旧索引网格开关给出迁移诊断。CMake、C++ 格式和两个 PowerShell 入口的语法检查通过。桌面三份夹具的定向 clang-tidy 通过。OriginGame 的 Android 编译数据库报告一个仅在该平台分支下可以将成员函数改为静态的提示；桌面实现使用实例状态。
- 两个 Monolithic Debug APK 已复制到测试手机 Download，SHA-256 与构建产物一致。安装后核对两个包的 base.apk 与本轮 SHA-256 一致。在 23127PN0CC 真机上，清屏测试记录同一 Activity 两代窗口、420 次呈现请求、0 次跳帧及正常销毁；Swappy 三轮分别取得 126、127、127 个实际呈现时间戳。
- 同一次安装的 OriginGame 完成四个显式场景及默认场景，每项均检查两代窗口的 SurfaceFlinger 时间戳和像素。三角形采样确认恢复后旧位置变黑、新位置出现换色图形；显式变换场景两代窗口的中心横坐标分别为宽度的 33% 和 71%，两代均观测到持续运动。
- Modular 已完成两种 APK 构建和产物核对；本轮设备运行使用 Monolithic。
