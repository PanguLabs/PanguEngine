#include "EditorStage.h"

#include "Deployment/AssetSourceAdapter.h"
#include "Deployment/CatalogSet.h"
#include "Deployment/Entry.h"
#include "Deployment/FileSource.h"
#include "StageStartup.h"
#include <AssetError.h>
#include <AssetIdentity.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <AssetUpdate.h>
#include <PreviewBuildQueue.h>
#include <PreviewWorker.h>
#include <Result.h>
#include <TaskError.h>
#include <expected>
#include <string_view>
#include <thread>
#include <utility>

namespace pg::project
{
namespace
{
using asset::AssetError;
using asset::MakeAssetError;
using editor::PreviewResult;

[[nodiscard]] Result<deployment::DeploymentView> OpenPreview(const PreviewResult& result)
{
    const auto invalid = std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    const auto& payload = result.Payload;
    if (!result.Diagnostic.empty() || !result.ProjectId.IsValid() || result.Stamp.Fingerprint.empty() ||
        !deployment::IsReleaseSegment(result.Stamp.Batch) || !payload.is_absolute() ||
        payload != payload.lexically_normal() || payload.filename() != "Payload" ||
        payload.parent_path().filename() != result.Stamp.Batch ||
        payload.parent_path().parent_path().filename() != "Batches")
    {
        return invalid;
    }
    auto files = deployment::OpenFiles(payload);
    if (!files)
    {
        return invalid;
    }
    auto view = deployment::OpenDeployment(
        std::move(*files), {.ProjectId = asset_tools::FormatAssetId(result.ProjectId), .Target = result.Stamp.Target},
        deployment::Layout::kBundle);
    if (!view || view->Index.Products.size() != result.Products.size())
    {
        return invalid;
    }
    const auto entry = deployment::EncodeEntry(view->Entry);
    if (!entry || !editor::VerifyPreviewPublication(result, *entry))
    {
        return invalid;
    }
    return std::move(*view);
}
} // namespace

Result<asset::UpdateReport> EditorStage::Accept(const PreviewResult& result, asset::UpdateReason reason)
{
    if (Owner != std::this_thread::get_id())
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    if (Closed || Updating)
    {
        return std::unexpected(MakeAssetError(Closed ? AssetError::kClosed : AssetError::kBusy));
    }
    Updating = true;
    auto report = Apply(result, reason);
    Updating = false;
    return report;
}

Result<asset::UpdateReport> EditorStage::Apply(const PreviewResult& result, asset::UpdateReason reason)
{
    const auto current = [&] { return IsCurrent(result); };
    if (!current())
    {
        return std::unexpected(MakeAssetError(AssetError::kCancelled));
    }
    if (Target != result.Stamp.Target || reason > asset::UpdateReason::kRollback)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
    }
    auto view = OpenPreview(result);
    if (!view)
    {
        return std::unexpected(view.error());
    }
    Sources proposal;
    for (const auto& [key, evidence] : result.Products)
    {
        const deployment::ProductKey product{.Asset = asset_tools::FormatAssetId(key.Asset), .SubId = key.SubId};
        const auto id = deployment::ToProductId(product);
        const auto found = view->Index.Products.find(product);
        const auto block = view->Index.Blocks.find({.Owner = product, .Kind = deployment::BlockKind::kMain});
        if (!id || found == view->Index.Products.end() || block == view->Index.Blocks.end() ||
            block->second.Member.Sha256 != evidence.ContentHash)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        auto& source = proposal
                           .emplace(*id,
                                    Source{
                                        .State =
                                            {
                                                .Kind = found->second.Product.Kind,
                                                .Batch = result.Stamp.Batch,
                                                .InputHash = evidence.InputHash,
                                                .ContentHash = evidence.ContentHash,
                                                .Accepted = true,
                                                .Failures = {},
                                                .Dependencies = {},
                                            },
                                    })
                           .first->second;
        for (const auto& edge : found->second.Product.Dependencies)
        {
            const auto child = asset_tools::ParseAssetId(edge.Id.Asset);
            if (!child)
            {
                return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
            }
            source.State.Dependencies.push_back({
                .Id = {.Asset = *child, .SubId = edge.Id.SubId},
                .Kind = edge.Kind,
                .Soft = edge.Load == "Soft",
                .External = edge.Location == "External",
            });
        }
    }
    asset::UpdateReport report;
    if (!Session)
    {
        std::string diagnostic;
        auto opened = OpenStageAssets(Host, std::move(*view), diagnostic);
        if (!opened)
        {
            return std::unexpected(opened.error());
        }
        if (!current())
        {
            return std::unexpected(MakeAssetError(AssetError::kCancelled));
        }
        opened->Assets->UseConservativeRenderUpdates();
        Session.emplace(std::move(*opened));
        report.ProposedBatch = Inspect().InitialBatch;
        for (auto& [id, source] : proposal)
        {
            source.RuntimeBatch = report.ProposedBatch;
        }
        Accepted = std::move(proposal);
        return report;
    }
    auto status = Session->Refresh(std::move(*view), reason, report, current);
    Record(std::move(proposal), report);
    // 没有票据时仍保存逐组失败链。提交已执行后，调用者需要全部组的实际结果。
    if (!status)
    {
        return std::unexpected(status.error());
    }
    return report;
}

void EditorStage::Record(Sources proposal, const asset::UpdateReport& report)
{
    for (const auto& group : report.Groups)
    {
        for (const auto id : group.Products)
        {
            const auto batch = group.Sources.at(id);
            if (batch == 0 && group.Accepted)
            {
                Accepted.erase(id);
                continue;
            }
            auto& source = Accepted[id];
            if (batch == report.ProposedBatch && batch != 0)
            {
                source = std::move(proposal.at(id));
                source.RuntimeBatch = batch;
            }
            else if (batch == 0)
            {
                source = {};
                if (const auto it = proposal.find(id); it != proposal.end())
                {
                    source.State.Kind = it->second.State.Kind;
                }
            }
            source.State.Accepted = batch != 0 && source.RuntimeBatch == batch;
            source.State.Failures = group.Failures;
        }
    }
}

editor::ProductState EditorStage::Check(asset_tools::ProductId product, std::string_view fingerprint) const
{
    const auto id =
        deployment::ToProductId({.Asset = asset_tools::FormatAssetId(product.Asset), .SubId = product.SubId});
    if (!id || !Accepted.contains(*id))
    {
        return {};
    }
    auto state = Accepted.at(*id).State;
    state.Accepted = state.Accepted && (fingerprint.empty() || state.InputHash == fingerprint);
    return state;
}

asset::AssetStats EditorStage::Inspect() const
{
    return Session ? Session->Assets->Manager().Inspect() : asset::AssetStats{};
}

Status EditorStage::Retry(const asset::LoadReport& failure)
{
    if (Owner != std::this_thread::get_id())
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    if (!Session || Updating)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    return Session->Assets->RetryVisibleAsset(failure);
}

Status EditorStage::Close()
{
    if (Owner != std::this_thread::get_id())
    {
        return std::unexpected(task::MakeTaskError(task::TaskError::kWrongThread));
    }
    if (Updating)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    Closed = true;
    SetCurrent({});
    Session.reset();
    Accepted.clear();
    return {};
}
} // namespace pg::project
