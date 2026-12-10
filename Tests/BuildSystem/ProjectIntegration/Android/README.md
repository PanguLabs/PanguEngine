# 项目集成 Android 打包验收

在已配置 Android SDK、NDK、JDK、Ninja、Python 3.11 或更新版本及 LLVM 的 Windows 构建宿主上，从仓库根运行。

```powershell
cmake -P Tests/BuildSystem/ProjectIntegration/Android/AndroidPackageTests.cmake
```

专项从隔离 Engine 的 Android 模板运行 `:app:assembleAgdkDebug`，显式选择内置 FixtureGameA 和外部 FixtureGameB。核对真实的 ARM64 Debug APK、业务库、NativeActivity 入口、Shader、资源散列和 ELF Build ID。CLI 与 AGP 使用独立消费图，兼容时共享同一个物理生产根。验收覆盖邻居 APK 隔离、资源新增／修改／删除、错误 Gradle 缓存和不兼容 ABI 拒绝、Swappy 的等价与损坏 AAR、归档更新和 Gradle clean。

夹具、日志、APK 与解包结果均位于 `Build/Android/Tests/ProjectIntegration/AndroidPackage/`。Gradle 初始化脚本将原生 CMake 中间产物放在专项根的 `Native/<项目名>/<模式>/` 下，为 Windows Shader 工具保留路径空间。APK 文件名为 `<项目名>-<模式>-Debug.apk`，在各夹具项目的 `Build/Android/Gradle/<模式>/app/outputs/apk/agdk/debug/` 下。外部项目使用本轮隔离 Engine 的严格 Git 版本锁。真机安装和画面验收见 [Android 真机验收入口](../../../Renderer/PresentationCheck/AndroidStudio/README.md)。
