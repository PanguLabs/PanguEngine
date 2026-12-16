# Dear ImGui

Windows 桌面编辑器使用 [Dear ImGui](https://github.com/ocornut/imgui) 的 `v1.93.1-docking`，
固定提交为 `144727fad6ded3055d388dadc4072c9c25ee1891`。许可证为 MIT，完整文本见
[`Repo/LICENSE.txt`](Repo/LICENSE.txt)。初始化源码使用 `git submodule update --init --recursive`。

`ThirdParty::ImGui` 编译核心与同版本 Win32 平台后端。编辑器通过 Pangu RendererSession 呈现，
构建不引入 Dear ImGui 渲染后端或示例程序。Windows EditorHost 测试校验核心版本和 docking 分支。
