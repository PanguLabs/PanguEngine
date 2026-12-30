# Android 真机唤醒、解锁与安装

在 Windows 上通过 USB 或已配对的无线 ADB 连接 Android 真机。设备就绪后，可在 PowerShell 中调用脚本唤醒并解锁设备。同一桌面会话内，每个 ADB 连接只保留一个由脚本管理的 `Android-scrcpy` 窗口。重复调用会复用现有窗口，发现同一连接有多个匹配实例时会关闭多余实例。

## 运行前确认

- Android 真机已授权调试，且在 `adb devices -l` 中的状态为 `device`。
- Windows 已安装 Android SDK Platform-Tools。脚本依次从 `ANDROID_HOME`、`ANDROID_SDK_ROOT` 和 `%LOCALAPPDATA%\Android\Sdk` 确定 SDK 路径。
- `scrcpy.exe` 可通过 `PATH` 调用。设备处于锁屏状态时，还需要 `cua-driver.exe`。

## 选择设备

从仓库根目录运行。确保 `adb.exe` 在 `PATH` 中，或用 `-Adb` 指定 SDK 中的可执行文件。只有一个在线连接时，[选择脚本](../../Scripts/resolve-android-serial.ps1)自动返回其标识，忽略离线和未授权的连接。

```powershell
$serial = .\Scripts\resolve-android-serial.ps1
```

有多个在线连接时（包括同一台手机同时通过 USB 和无线连接），请显式选择。复制设备状态前的完整标识，保留 mDNS 名称中的空格和括号。

```powershell
adb devices -l
$serial = .\Scripts\resolve-android-serial.ps1 -Serial (Read-Host '输入目标设备标识')
```

USB 序列号、无线连接地址和 mDNS 服务名均可使用。同一轮投屏、安装和验收复用当前 PowerShell 会话的 `$serial`。无线连接变化后重新选择并确认目标，不把 IP 和端口写入脚本或项目配置。

## 唤醒并解锁

只有一个在线连接时，可直接运行。

```powershell
.\Scripts\unlock-android.ps1
```

已选择设备时，传入同一个标识。

```powershell
.\Scripts\unlock-android.ps1 -Serial $serial
```

设备需要 PIN 时，脚本优先使用传入的 `-Pin`（`SecureString`）。省略该参数时，脚本从本地 `.local\credentials\android-device.xml` 读取与设备序列号匹配的凭据。文件缺失或序列号不匹配时，按 PowerShell 提示输入手机的数字锁屏 PIN。

脚本输出「设备已解锁，scrcpy 窗口已打开」后，可在 `Android-scrcpy` 窗口中操作设备。

[脚本源码](../../Scripts/unlock-android.ps1)

## 投屏与触摸验收

投屏脚本使用 `--mouse=uhid`，Android 将其识别为鼠标。引擎的 [ReadTouch](../../Source/Runtime/Window/Private/Android/Native.cpp) 只接收 `AINPUT_SOURCE_TOUCHSCREEN`，鼠标点击不能作为触屏验收证据。

如果 `adb shell input tap` 因缺少 `INJECT_EVENTS` 被拒绝，scrcpy 的 `--mouse=sdk` 也可能遇到同一限制。此时可保留投屏观察画面，按[手动触摸说明](../../Tests/BuildSystem/README.md#手动安装后续验)在手机屏幕上操作，以游戏日志和实际呈现为准。

## ADB 安装失败后手动安装

`adb install` 失败时（例如 `INSTALL_FAILED_USER_RESTRICTED`），保留错误信息。若设备离线，先恢复同一台设备的授权连接。将本轮 APK 复制到手机的 **Download** 目录，告知用户文件名并等待手动安装。不要反复发起安装、代点授权或修改设备安全设置。

先按[选择设备](#选择设备)设置 `$serial`，再指定本轮已验包的 APK 路径。若有构建回执，使用回执中的 `apk`，并先核对 `apkSha256`。

```powershell
$apk = '本轮已验包的 APK 路径'
$hash = (Get-FileHash -LiteralPath $apk -Algorithm SHA256).Hash.ToLowerInvariant()
$name = [IO.Path]::GetFileNameWithoutExtension($apk) -replace '[^a-zA-Z0-9_.-]', '_'
$target = "/sdcard/Download/$name-$($hash.Substring(0, 8)).apk"
adb -s $serial push $apk $target
if ($LASTEXITCODE) { throw '复制 APK 失败' }
$copy = adb -s $serial shell sha256sum "'$target'"
if ($LASTEXITCODE -or ($copy -split '\s+')[0] -ne $hash) { throw '手机上的 APK 摘要不匹配' }
$target
```

请用户在手机文件管理器的 Download 目录中点选对应 APK 并安装。多个链接模式共用包名时，按 **安装一个、验证一个** 的顺序操作，等当前模式验收结束再安装下一份。

用户安装后，用 `adb -s $serial shell pm path <包名>` 定位已安装的 APK。对单 APK 使用 `adb -s $serial shell sha256sum <已安装的路径>` 核对完整摘要，路径去掉 `package:` 前缀。仅复制成功、包名相同或旧版本仍在均不能视为安装成功。确认匹配后继续本轮运行验证，避免重新构建或再次触发安装。OriginGame 副本见[手动安装后续验](../../Tests/BuildSystem/README.md#手动安装后续验)。
