#include "AssetInspector.h"
#include "EditorAssetAccess.h"
#include "PlaySnapshot.h"
#include <AssetBudget.h>
#include <AssetIdentity.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetUpdate.h>
#include <AuthorScene.h>
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <string>
#include <utility>

namespace pg::editor
{
namespace
{
[[nodiscard]] asset_tools::ProductId ToAuthor(asset::ProductId id)
{
    return AuthorProduct({.Asset = id.Asset.Bytes, .SubId = id.SubId, .Kind = {}});
}

[[nodiscard]] std::string Label(asset_tools::ProductId id)
{
    return std::format("{}:{}", asset_tools::FormatAssetId(id.Asset), id.SubId);
}
} // namespace

AssetInspection InspectAsset(const EditorAssetAccess& access, asset_tools::ProductId id)
{
    AssetInspection result;
    result.Source = access.Check(id, {});
    const auto stats = access.Inspect();
    result.Resident = stats.ResidentBytes;
    result.Peak = stats.PeakBytes;
    const auto product = RuntimeProduct(id);
    for (const auto& holder : stats.Holders)
    {
        if (holder.Id == product)
        {
            result.Holders.push_back(holder);
            for (const auto child : holder.Children)
            {
                result.Related.push_back(ToAuthor(child));
            }
        }
        if (std::ranges::contains(holder.Children, product))
        {
            result.Related.push_back(ToAuthor(holder.Id));
        }
    }
    for (const auto& failure : result.Source.Failures)
    {
        for (const auto step : failure.Chain)
        {
            result.Related.push_back(ToAuthor(step));
        }
    }
    for (const auto& failure : stats.Failures)
    {
        if (failure.Id != product && failure.Requested.Id != product &&
            !std::ranges::contains(failure.Chain, product, &asset::LoadLocation::Parent))
        {
            continue;
        }
        result.LoadFailures.push_back(failure);
        result.Related.push_back(ToAuthor(failure.Id));
        for (const auto& link : failure.Chain)
        {
            result.Related.push_back(ToAuthor(link.Parent));
        }
    }
    std::ranges::sort(result.Related);
    const auto unique = std::ranges::unique(result.Related);
    result.Related.erase(unique.begin(), unique.end());
    return result;
}

InspectorAction DrawAssetInspection(const EditorAssetAccess& access, asset_tools::ProductId id)
{
    static constexpr std::array kStates{"Unloaded", "Loading", "Ready", "Idle", "Failed", "Retiring"};
    static constexpr std::array kStages{"Prepare", "Validate", "Commit", "Notify"};
    static constexpr std::array kLoadStages{
        "Queued",       "Resolve",  "Loader", "Budget", "Read",      "Decode",
        "Dependencies", "Finalize", "Commit", "Ready",  "Cancelled",
    };
    InspectorAction action;
    const auto view = InspectAsset(access, id);
    const auto& state = view.Source;
    const auto text = [](const std::string& line)
    {
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(line.c_str());
        ImGui::PopTextWrapPos();
    };
    text(Label(id));
    text(state.Accepted ? std::format("{} accepted from {}", state.Kind, state.Batch) : "No accepted source");
    text(std::format("Manager bytes {} / peak {}", view.Resident, view.Peak));
    if (view.Holders.empty())
    {
        text("Not resident");
    }
    for (const auto& holder : view.Holders)
    {
        text(std::format("{} G{} R{} / {} bytes", kStates.at(std::to_underlying(holder.State)), holder.Generation,
                         holder.Revision, holder.Bytes));
        text(std::format("External {} / requests {} / dependencies {} / borrows {} / in flight {}", holder.External,
                         holder.Requests, holder.Dependencies, holder.Borrows, holder.InFlight));
        for (const auto& child : holder.Children)
        {
            text("Holds " + Label(ToAuthor(child)));
        }
    }
    for (const auto& failure : view.LoadFailures)
    {
        auto line =
            std::format("Load failed at {} / {} / {} / {}", kLoadStages.at(std::to_underlying(failure.Stage)),
                        failure.Member, failure.Failure ? failure.Failure->Code() : 0, failure.Requested.Origin);
        for (const auto& link : failure.Chain)
        {
            line += " -> " + Label(ToAuthor(link.Parent));
        }
        text(line + " -> " + Label(ToAuthor(failure.Id)));
    }
    for (const auto& failure : state.Failures)
    {
        auto line = std::format("Update failed at {} / {}", kStages.at(std::to_underlying(failure.Stage)),
                                failure.Cause.Code());
        for (const auto step : failure.Chain)
        {
            line += " -> " + Label(ToAuthor(step));
        }
        text(line);
    }
    for (const auto related : view.Related)
    {
        if (related.Asset != id.Asset && ImGui::SmallButton(("Locate " + Label(related)).c_str()))
        {
            action.Locate = related.Asset;
        }
    }
    if (ImGui::SmallButton("Retry"))
    {
        action.Retry = true;
        if (!view.LoadFailures.empty())
        {
            action.Failure = view.LoadFailures.front();
        }
    }
    return action;
}
} // namespace pg::editor
