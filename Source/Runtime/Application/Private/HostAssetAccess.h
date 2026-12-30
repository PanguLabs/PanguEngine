#pragma once
#include "RenderDefaults.h"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace pg::engine
{
class EngineHost;
}
namespace pg::asset
{
class AssetManager;
}

namespace pg::app::detail
{
class RenderAssetBinding;
class RenderAssetUpdates;

// 仅在宿主安全点访问。每次装配创建新的控制块，关闭前先撤销访问。
class HostAssetAccess final
{
public:
    HostAssetAccess(asset::AssetManager& manager, std::uint64_t instance,
                    std::shared_ptr<RenderAssetUpdates> updates) noexcept
        : Instance(instance)
        , Updates(std::move(updates))
        , Current(&manager)
    {
    }
    [[nodiscard]] asset::AssetManager* Manager() const noexcept { return Current; }
    void Revoke() noexcept
    {
        Current = nullptr;
        Defaults.Reset();
    }
    [[nodiscard]] const RenderDefaults& GetDefaults() const noexcept { return Defaults; }

private:
    friend class pg::app::HostAssets;
    friend class RenderAssetBinding;
    RenderDefaults Defaults;
    std::uint64_t Instance;
    // 仅在宿主安全点借用。绑定的地址稳定，停止或析构前移除。
    std::vector<RenderAssetBinding*> Bindings;
    std::shared_ptr<RenderAssetUpdates> Updates;

    asset::AssetManager* Current;
};

[[nodiscard]] std::weak_ptr<HostAssetAccess> FindHostAssets(const engine::EngineHost& host);
} // namespace pg::app::detail
