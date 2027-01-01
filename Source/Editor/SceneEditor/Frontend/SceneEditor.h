#pragma once

#include "PreviewWorker.h"
#include <ModuleIdentity.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <filesystem>
#include <optional>
#include <string_view>

namespace pg::engine
{
class EngineHost;
}

namespace pg::editor
{
class EditorAssetAccess;
struct EditorProject
{
    // 启动时确认的实体项目目录，刷新和打开期间保持不变。
    std::filesystem::path Directory;
    module::ModuleId GameModule;
    scene::FieldSchema Schema;
    renderer::RendererOpenDesc Renderer;
    // 缺省检查 Project.toml 同级的 AssetStage.json。显式指定后读取失败也保留作者态错误。
    std::optional<std::filesystem::path> AuthorPolicy;
    // 由桌面宿主编译图注入，项目策略不能选择可执行命令。
    PreviewTools Tools{ConfiguredPreviewTools()};
    // 由桌面宿主拥有，寿命覆盖整个帧循环及渲染器关闭。
    EditorAssetAccess* AssetAccess{};
};

[[nodiscard]] pg::Status RunSceneEditor(engine::EngineHost& host, const EditorProject& project,
                                        std::optional<std::string_view> initialScene);
} // namespace pg::editor
