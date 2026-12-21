#pragma once

#include <EditorAssetIndex.h>
#include <InputManifest.h>
#include <ModuleIdentity.h>
#include <RendererTypes.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace pg::engine
{
class EngineHost;
}

namespace pg::editor
{
struct EditorProject
{
    // 启动时确认的实体项目目录，刷新和打开期间保持不变。
    std::filesystem::path Directory;
    module::ModuleId GameModule;
    scene::FieldSchema Schema;
    std::vector<DeclaredAsset> DeclaredAssets;
    renderer::RendererOpenDesc Renderer;
    input::InputManifest Input{};
};

[[nodiscard]] pg::Status RunSceneEditor(engine::EngineHost& host, const EditorProject& project,
                                        std::optional<std::string_view> initialScene);
} // namespace pg::editor
