#pragma once

#include "Deployment/Entry.h"

#include <AssetHandle.h>
#include <AssetUpdate.h>
#include <HostAssets.h>
#include <InputAssets.h>
#include <MappingAsset.h>
#include <Result.h>
#include <SceneAsset.h>
#include <SceneContentTypes.h>
#include <WindowTypes.h>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace pg::project
{
struct DeploymentRequest;

struct LoadedStage
{
    asset::AssetHandle<ecs::SceneAsset> Scene;
    std::vector<asset::AssetHandle<input::MappingProduct>> MappingHandles;
    std::optional<scene::SceneRecipe> Recipe;
    input::MappingBundle Mappings;
};

// 按声明逆序释放。游戏和输入会话先归还借用，再释放句柄、管理器和固定来源。
struct StageSession
{
    StageSession() = default;
    ~StageSession() = default;
    StageSession(const StageSession&) = delete;
    StageSession& operator=(const StageSession&) = delete;
    StageSession(StageSession&&) noexcept = default;
    // 逐成员赋值会先销毁旧管理器，此时 Loaded 还持有旧句柄。
    StageSession& operator=(StageSession&&) = delete;
    // 宿主帧间显式刷新。View 表示最近有组提交的提案目录，部分拒绝时不能用于设备恢复。
    [[nodiscard]] bool RequiresSceneShaders() const noexcept;
    [[nodiscard]] Status Refresh(deployment::DeploymentView view, asset::UpdateReason reason);
    // 作者文档独立于已发布的 Scene 和 Mapping 实例。提交前最后一次复核当前交付权。
    [[nodiscard]] Status Refresh(deployment::DeploymentView view, asset::UpdateReason reason,
                                 asset::UpdateReport& report, const std::function<bool()>& current);
    std::thread::id Owner = std::this_thread::get_id();
    bool Authoring{};
    std::string SelectedScene;
    std::shared_ptr<const deployment::DeploymentView> View;
    std::unique_ptr<app::HostAssets> Assets;
    LoadedStage Loaded;
    std::string AssetRoot;
    std::map<std::string, std::string> AssetFiles;
};

[[nodiscard]] Result<deployment::DeploymentView> OpenStageView(const std::filesystem::path& root,
                                                               const DeploymentRequest& request,
                                                               deployment::Layout layout, std::string& diagnostic);
// 成功返回后，所选默认资源由 HostAssets 持有到所有场景退出。
[[nodiscard]] Result<LoadedStage> LoadStageStartup(app::HostAssets& assets, const deployment::Startup& startup,
                                                   std::string_view scene, std::string& diagnostic);
// 空根表示 Android 包回调。文件部署使用打开视图时的同一目录。
[[nodiscard]] Result<StageSession> StartStageSession(engine::EngineHost& host, deployment::DeploymentView view,
                                                     std::string_view scene, const std::filesystem::path& root,
                                                     std::string& diagnostic);
// 装配默认资源，不加载启动场景或创建输入实例。
[[nodiscard]] Result<StageSession> OpenStageAssets(engine::EngineHost& host, deployment::DeploymentView view,
                                                   std::string& diagnostic);

struct StageStartup
{
    deployment::DeploymentView View;
    std::optional<scene::SceneRecipe> Recipe;
    input::MappingBundle Mappings;
    window::Settings Window;
    std::string AssetRoot;
    std::map<std::string, std::string> AssetFiles;
};

// 包读取保留相对根。文件部署通过 OpenStageStartup 提供 Forge 实际路径。
[[nodiscard]] Result<StageStartup> ReadStageStartup(deployment::DeploymentView view, std::string_view scene,
                                                    std::string& diagnostic);
[[nodiscard]] Result<StageStartup> OpenStageStartup(const std::filesystem::path& root, const DeploymentRequest& request,
                                                    deployment::Layout layout, std::string_view scene,
                                                    std::string& diagnostic);
} // namespace pg::project
