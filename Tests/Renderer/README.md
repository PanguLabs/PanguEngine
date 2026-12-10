# Renderer 平台呈现验收

## Android 真机验收

Android 的 `PanguAndroidJniThreadCheck` 目标生成可执行文件 `PanguJniThreadCheck`。它使用 NDK 的 JNI 调用表验证线程已附加、需要附加及两种失败路径。在 Android ARM64 设备上运行该检查可核对原始 JNI 状态码和线程分离责任。

Android 通过 `pangu_add_application(KIND GRAPHICS)` 构建 `PanguAndroidPresentationCheck`，经 `Pangu::Renderer` 使用 Forge 的 Vulkan 取图和呈现。
`agdkDebug` 使用 `FirstFrame` 打包 ARM64 清屏 APK，支持 Monolithic 和 Modular，链接 Swappy 2.1.3 并编译对应 Java 源码。清屏、三角形、索引四边形及逐帧变换的画面验收由同一 OriginGame APK 承担。[Android 真机验收](PresentationCheck/AndroidStudio/README.md)

安装对应链接模式的 APK 后，生命周期脚本在前台呈现后把 Activity 切到后台并恢复，核对窗口撤销、同一 Activity 的窗口重建、继续呈现和宿主主动关闭。[生命周期观察脚本](PresentationCheck/Observe.ps1)

呈现采样脚本默认采集三轮 SurfaceFlinger 实际呈现时间，并检查 Swappy Java 类加载与正常退出。[呈现采样脚本](PresentationCheck/ObserveSwappy.ps1)

## Linux Wayland 桌面验收

Linux 首帧使用原生 Wayland 桌面。Ubuntu 构建依赖包括 `libwayland-dev`、`libdecor-0-dev`（0.2.2+）及 Forge 头所需的 `libx11-dev`。GNOME 上使用 `libdecor-0-plugin-1-gtk` 提供标题栏、拖动边框和窗口按钮。GPU 必须能够向目标窗口呈现。选卡时查询实际 Vulkan Surface 的队列族支持，再按 Forge 规则排序。在支持 xdg-shell v6 的 libdecor 和合成器上，收到 `suspended` 后暂停提交，恢复时采用最近协商的内容尺寸。

在 `moozen-ubuntu` 的共享源码根运行以下命令。桌面验收使用 Python 3、Sway（含 `swaymsg`）和 `grim`。通过 SSH 执行时，使用桌面会话所属用户的 `XDG_RUNTIME_DIR` 和 `WAYLAND_DISPLAY`（本机桌面为 `wayland-0`）。

```sh
cmake --preset linux-tests
ctest --preset linux --no-tests=error -R '^Renderer[.]DesktopFrame$' --output-on-failure
```

`Renderer.DesktopFrame` 构建、搬移并运行独立 Project。[Wayland 观察器](Acceptance/ObserveWayland.py) 清除 X11 显示入口，在隔离的嵌套桌面按 PID 定位窗口。它先采样 720×480 窗口的中心像素 `#3F99C8`，调整到 560×360 后触发换色，确认 `#FF0000` 与至少 120 次呈现请求，再由合成器关闭窗口并检查进程成功退出。该轮的像素与退出摘要保存在测试运行目录的 `deployment.log`，逐帧计数在 `Deploy/first-frame.stdout`。[Renderer 接入规格](../../docs/superpowers/specs/2026-11-20-renderer-forge-igraphics-design.md)

配置 `linux-tests` 时传入 `-DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON` 注册 `Renderer.DesktopTriangle`。它复用搬移部署和合成器关窗，在同一 Sway 窗口的四个采样点验证初始三角形、同交换链代次换位和 resize 后的绘制。`deployment.log` 记录三阶段尺寸、view ID、RGB 和呈现请求汇总，`Deploy/first-triangle.stdout` 保留原始交换链与逐帧记录。[首个三角形验收](../../docs/superpowers/plans/2026-11-25-renderer-first-triangle.md#首轮平台验收)

2026-11-23 在 `moozen-ubuntu` 验证了 `f2d551d` 加本轮未提交修复的 Release / Modular 工作区。独立 Project 使用本地源码锁覆盖。上述预览 CTest 在嵌套 Sway 中采到两种指定颜色和尺寸，并由合成器关闭成功。原生 Ubuntu v6 桌面运行了 120 次呈现请求，零跳帧。另用隔离的 Mutter 46 虚拟显示器最小化窗口，稳定后一秒内计数保持 98，恢复后增长至 160，随后收到关闭事件并正常退出。预览关闭的独立 Project 在无显示服务时通过 Open 拒绝检查。恢复预览和本地覆盖为 OFF 后，16 项 Renderer 单测及 Vulkan 导出符号检查通过，其中无可用呈现队列与查询失败由单测覆盖。

同日在 `789f662` 加窗口装饰修复的 Release / Modular 工作区复测。Ubuntu 的 libdecor 0.2.2 与 GTK 插件在原生 GNOME 会话协商 xdg-shell v6，完成 120 次呈现请求，零跳帧。独立 Mutter 46 会话中，鼠标拖动标题栏使窗口移动 65×38 像素，拖动右侧边框使窗口增宽 90 像素，最小化时呈现计数停止，恢复后继续增长，点击标题栏关闭按钮后进程成功退出。嵌套 Sway 的原有清屏像素、调整尺寸及关闭验收和 17 项 Renderer 定向 CTest 通过。关闭预览重新构建独立 Project 后，仍可在无桌面服务时返回呈现不可用。

2026-11-24 的干净提交双模式复验见 [Linux Wayland 双模式验收](../../docs/superpowers/plans/2026-11-20-renderer-forge-igraphics.md#linux-wayland-双模式验收)。

## 索引网格变换的 Linux 桌面验收

配置 `linux-tests` 时启用 `-DPANGU_BUILD_TRIANGLE_SHADER_CHECK=ON`。`Renderer.ProjectShaders` 通过同一个 OriginGame 宿主运行 `indexed-mesh` 和 `mesh-transform` 场景，在嵌套 Sway 中取色。变换场景还验证透视除法、非等比缩放后的旋转、resize 后右移以及设备重开后回到原位。

若当前 GNOME 会话中的嵌套窗口长时间收不到呈现事件，可在 Ubuntu 真机启动独立 Mutter 虚拟显示。以下命令在第一个 SSH 终端运行，使用同一桌面用户的 `XDG_RUNTIME_DIR`。它打印独立 Wayland socket 的绝对路径。

```sh
runtime=$(mktemp -d "$XDG_RUNTIME_DIR/pg-mutter-XXXXXX")
printf '%s\n' "$runtime/pangu-wayland"
XDG_RUNTIME_DIR="$runtime" XDG_CONFIG_HOME="$runtime/config" XDG_CACHE_HOME="$runtime/cache" \
    XDG_DATA_HOME="$runtime/data" GSETTINGS_BACKEND=memory \
    dbus-run-session -- gnome-shell --wayland --headless --no-x11 \
    --virtual-monitor 1280x720@60 --wayland-display pangu-wayland
```

在第二个终端将 `WAYLAND_DISPLAY` 设为上述路径，保留该终端原有的 `XDG_RUNTIME_DIR`，从共享源码目录运行 `WLR_RENDERER=vulkan ctest --preset linux -R '^Renderer[.]ProjectShaders$' --no-tests=error --output-on-failure`。测试结束后在第一个终端以 Ctrl+C 关闭独立桌面。该流程使用真实 Vulkan 设备和原生 Wayland 窗口，画面证据取自合成器的虚拟输出。[网格变换实施与验收](../../docs/superpowers/plans/2026-11-26-renderer-mesh-transform.md)
