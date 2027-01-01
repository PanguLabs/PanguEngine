#pragma once

#include "StageStartup.h"
#include <EditorAssetAccess.h>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <utility>

namespace pg::project
{
class EditorStage final : public editor::EditorAssetAccess
{
public:
    EditorStage(engine::EngineHost& host, std::string target)
        : Host(host)
        , Target(std::move(target))
    {
    }
    [[nodiscard]] Result<asset::UpdateReport> Accept(const editor::PreviewResult& result,
                                                     asset::UpdateReason reason) override;
    [[nodiscard]] editor::ProductState Check(asset_tools::ProductId product,
                                             std::string_view fingerprint) const override;
    [[nodiscard]] asset::AssetStats Inspect() const override;
    [[nodiscard]] Status Retry(const asset::LoadReport& failure) override;
    [[nodiscard]] Status Close() override;
    [[nodiscard]] app::HostAssets* Assets() const noexcept { return Session ? Session->Assets.get() : nullptr; }

private:
    struct Source
    {
        editor::ProductState State;
        std::uint64_t RuntimeBatch{};
    };
    using Sources = std::map<asset::ProductId, Source>;
    [[nodiscard]] Result<asset::UpdateReport> Apply(const editor::PreviewResult& result, asset::UpdateReason reason);
    void Record(Sources proposal, const asset::UpdateReport& report);
    engine::EngineHost& Host;
    std::string Target;
    std::thread::id Owner = std::this_thread::get_id();
    std::optional<StageSession> Session;
    Sources Accepted;
    bool Closed{};
    bool Updating{};
};
} // namespace pg::project
