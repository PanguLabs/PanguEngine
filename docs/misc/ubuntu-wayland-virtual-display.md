# 在 Ubuntu 创建 Wayland 虚拟显示

用 Mutter 启动一个独立的 Wayland 合成器，给 Wayland 应用提供一个虚拟显示输出。这个输出有自己的分辨率和刷新率，无需连接实体显示器。

**Ubuntu 真机锁屏时，先按[桌面操作指南](unlock-ubuntu-screen.md)唤醒并解锁原会话。** 确认 `Active=yes`、`LockedHint=no` 后使用原桌面，无需创建独立 Mutter。解锁失败或确认没有可用的本地桌面会话时，记录原因，再用下列步骤继续隔离回归。虚拟输出与[原生桌面验收](../../Tests/README.md#ubuntu-wayland-验收方法)分开记录。

## 创建虚拟显示

以同一 Ubuntu 用户打开两个终端。本地终端和 SSH 终端均可使用。

在第一个终端运行以下命令。Mutter 将创建一个 1280×720、60 Hz 的虚拟输出，并使用独立的运行目录和 D-Bus 会话。可通过 `--virtual-monitor` 调整分辨率和刷新率。记下打印出来的 Wayland socket 绝对路径，保持该终端运行。

```bash
runtime=$(mktemp -d "${XDG_RUNTIME_DIR:?}/pg-mutter-XXXXXX")
printf '%s\n' "$runtime/pangu-wayland"

XDG_RUNTIME_DIR="$runtime" XDG_CONFIG_HOME="$runtime/config" \
    XDG_CACHE_HOME="$runtime/cache" XDG_DATA_HOME="$runtime/data" \
    GSETTINGS_BACKEND=memory \
    dbus-run-session -- gnome-shell --wayland --headless --no-x11 \
    --virtual-monitor 1280x720@60 --wayland-display pangu-wayland
```

## 连接 Wayland 应用

在第二个终端保留原有的 `XDG_RUNTIME_DIR`。输入第一个终端打印的 socket 路径，以及支持原生 Wayland 的应用命令名或可执行文件路径。

```bash
read -r -p 'Wayland socket 绝对路径：' wayland_socket
read -r -p '应用命令名或可执行文件路径：' app_command
if test -S "$wayland_socket"; then
    env -u DISPLAY WAYLAND_DISPLAY="$wayland_socket" "$app_command"
else
    printf 'Wayland socket 尚不可用。请检查第一个终端。\n' >&2
fi
```

`WAYLAND_DISPLAY` 只传给这次启动的应用。给应用传参时，把各个参数加在 `"$app_command"` 后面。

## 关闭虚拟显示

使用完毕后，在第一个终端按 `Ctrl+C` 关闭合成器。若要立即清理本次 `mktemp` 创建的目录，用 `findmnt --mountpoint "$runtime/doc"` 确认文档门户已释放该挂载点，再清理该目录。
