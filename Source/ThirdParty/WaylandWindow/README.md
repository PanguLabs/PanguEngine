# Wayland 窗口依赖

`ThirdParty::WaylandWindow` 是 Linux 图形 Application 的构建接口。它通过 pkg-config 链接系统提供的 [wayland-client](https://wayland.freedesktop.org/) 和 [libdecor](https://gitlab.freedesktop.org/libdecor/libdecor) 0.2.2 或更新版本。

Ubuntu 构建需要 `libwayland-dev` 和 `libdecor-0-dev`。GNOME 运行时使用 `libdecor-0-plugin-1-gtk` 提供客户端装饰。构建、运行及验收步骤见 [Linux Wayland 桌面验收](../../../Tests/Renderer/README.md#linux-wayland-桌面验收)。

Window 直接使用 `wayland-cursor`。协议由 `wayland-scanner` 以 `wayland-protocols` 的 XML 在构建目录生成。桌面 Application 使用 xkbcommon 及 libudev、libevdev，Editor 字体发现使用 Fontconfig。Ubuntu 安装 `libxkbcommon-dev`、`libudev-dev`、`libevdev-dev` 和 `libfontconfig-dev` 准备相应图形构建。Forge 仍依赖 X11 头用于编译，Pangu Linux 图形窗口采用原生 Wayland。运行首帧还需要 Vulkan 设备支持目标 Wayland 表面的呈现队列。[第三阶段环境与验收](../../../docs/superpowers/plans/2026-12-21-ubuntu-wayland-vulkan.md#第三阶段验收结果)
