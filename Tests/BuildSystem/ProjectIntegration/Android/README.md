# 项目集成 Android 打包验收

在已配置 Android SDK、NDK、JDK、Ninja、Python 3.11 或更新版本及 LLVM 的 Windows 构建宿主上，从仓库根运行。

```powershell
cmake -P Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake
```

专项从隔离 Engine 的 Android 模板运行 `:app:assembleAgdkDebug`，显式选择内置 FixtureGameA 和外部 FixtureGameB。核对真实的 ARM64 Debug APK、业务库、NativeActivity 入口、Shader、资源散列和 ELF Build ID。CLI 与 AGP 使用独立消费图，兼容时共享同一个物理生产根。验收覆盖邻居 APK 隔离、资源新增／修改／删除、错误 Gradle 缓存和不兼容 ABI 拒绝、Swappy 的等价与损坏 AAR、归档更新和 Gradle clean。

夹具、日志、APK 与解包结果均位于 `Build/Android/Tests/ProjectIntegration/AndroidPackage/`。Gradle 初始化脚本将原生 CMake 中间产物放在专项根的 `Native/<项目名>/<模式>/` 下，为 Windows Shader 工具保留路径空间。APK 文件名为 `<项目名>-<模式>-Debug.apk`，在各夹具项目的 `Build/Android/Gradle/<模式>/app/outputs/apk/agdk/debug/` 下。外部项目使用本轮隔离 Engine 的严格 Git 版本锁。真机安装和画面验收见 [Android 真机验收入口](../../../Renderer/PresentationCheck/AndroidStudio/README.md)。

## 资产 Stage

从仓库根运行资产 Stage 专项。

```powershell
cmake -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake
```

专项通过 `-PpanguAssetStageRequest=<绝对路径>` 为选定 Project 启用 Stage。两种 LinkMode 的 `:app:assembleAgdkDebug` 均执行原生 ARM64 链接、同轮资产生产、资源物化和 APK 核验。专项验证单目录、多域目录、文件名仅改变大小写、增删、空选择和失败后的重新生产。故障用例向验包任务提交带有未声明文件、重复路径、越根路径和等长错内容的 APK，并覆盖 APK 和 Java 资源同时包含未声明文件的情况。失败后核对上一份通过验包的副本及其他构建模式的 APK。

专项结果保存在 `Build/Android/Tests/ProjectIntegration/Stage/`。各 Graph 的 `Verified/agdkDebug/LatestReceipt.json` 指向已通过验包的唯一 APK，并记录它的 SHA-256 和相应 Stage 回执。真机分支安装该 APK，将本轮随机标记传入启动 Intent，用应用日志绑定进程 ID，再核对该进程的场景键、映射 ID 和宿主正常退出。

```powershell
cmake -DverifyDevice=ON -DANDROID_SERIAL=<设备序列号> -P Tests/BuildSystem/ProjectIntegration/Android/AssetStageTests.cmake
```
