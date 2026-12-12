# Android Vulkan 真机验收

在 Android Studio 打开仓库的 `Templates/Android/`。本目录的 Gradle 包装器转发到同一个工程。命令示例从仓库根执行，要求 PowerShell、Python 3.11+、Android SDK 37、NDK r30 和 Gradle JDK；本机使用 Android Studio 随附的 JBR 25。[Android 工具链](../../../../wiki/foundation/android-toolchain.md)

## OriginGame 五场景

每个链接模式只需安装一次 OriginGame。下例使用 Monolithic；将 `$mode` 改为 `Modular` 可验证另一种模式。多台设备或同一设备有多个 ADB 连接时，安装前设置 `ANDROID_SERIAL`，或在观察脚本中指定 `-Serial`。

```powershell
$mode = 'Monolithic'
$project = (Resolve-Path Projects/OriginGame).Path
.\Templates\Android\gradlew.bat -p Templates/Android :app:installAgdkDebug "-PpanguProject=$project" "-PpanguLinkMode=$mode" -PpanguPresentationProbe=true
$root = "$project/Build/Android/Gradle/$mode"
$package = (Get-Content -Raw "$root/app/outputs/apk/agdk/debug/output-metadata.json" | ConvertFrom-Json).applicationId
foreach ($scene in 'clear', 'triangle', 'indexed-mesh', 'mesh-transform', 'retained-scene') {
    .\Tests\Renderer\PresentationCheck\Observe.ps1 -ProjectPackage $package -Scene $scene -LogPath "$root/$scene.log"
}
```

两代窗口分别保留 SurfaceFlinger 时间戳、直接从当前 Surface 取得的 PixelCopy PNG、采集归属和取色结果。清屏采样指定颜色，三角形在窗口恢复后换位和换色，索引网格检查红绿区域及黑色背景，变换场景检查网格运动及恢复前后的左右位置。常驻场景检查前后实例的独占区、重叠区、背景像素和两代窗口间的几何复用。省略 `-Scene` 可单独验收默认的移动四边形。APK 名如 `OriginGame-Monolithic-Debug.apk`，包名为 `org.panguengine.origingame`。省略 `-PpanguPresentationProbe` 仍可从正常的 NativeActivity 启动这些场景。

## NativeActivity 生命周期与 Swappy

省略 `-PpanguProject` 构建清屏测试应用，包名为 `org.panguengine.presentationcheck`。CMake 目标 `PanguAndroidPresentationCheck` 生成 `libPanguPresentationCheck.so`，APK 名如 `PanguPresentationCheck-Monolithic-Debug.apk`。该应用使用 `FirstFrame`，只需 Vulkan、GPU 配置和 Swappy。生命周期脚本核对 120 次呈现请求、同一 Activity 的窗口撤销与重建、两代窗口的实际呈现，以及宿主退出。Swappy 脚本默认采样三轮，记录帧间隔并核对 Java 类加载、原生销毁和 Java 销毁。

```powershell
$mode = 'Monolithic'
.\Templates\Android\gradlew.bat -p Templates/Android :app:installAgdkDebug "-PpanguLinkMode=$mode"
$root = "Build/Android/Tests/PresentationCheck/Gradle/$mode"
.\Tests\Renderer\PresentationCheck\Observe.ps1 -LogPath "$root/lifecycle.log"
.\Tests\Renderer\PresentationCheck\ObserveSwappy.ps1 -LogDirectory "$root/Swappy"
```

两个应用均沿用模板的 [Forge GPU 配置](../../../../Templates/Android/GPUCfg/gpu.cfg) 与 AndroidX Frame Pacing 2.1.3。可用 `-PpanguSwappyAar=<绝对路径>` 选择已下载的同版本 AAR。包装器按项目与链接模式隔离 Gradle 缓存。使用 Android Studio 选择产品项目时，将 `--project-cache-dir` 指向该模式构建根的 `GradleCache`。
