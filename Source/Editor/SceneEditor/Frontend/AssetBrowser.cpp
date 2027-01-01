#include "AssetBrowser.h"
#include "EditorPanels.h"
#include "EditorRuntime.h"
#include "SceneEditor.h"
#include <AssetDrop.h>
#include <AssetEdits.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <Error.h>
#include <PanguPlatform.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
[[nodiscard]] const std::string& Key(const AssetEdit& edit) { return edit.Source.empty() ? edit.Target : edit.Source; }
[[nodiscard]] std::vector<asset_tools::FileRecord> Observe(const AssetEdit& edit, const EditorAssetIndex& index)
{
    std::vector<asset_tools::FileRecord> files;
    if (const auto& disk = index.Disk().Snapshot)
    {
        for (const auto* file : disk->FindFile(Key(edit)))
        {
            files.push_back(*file);
            if (!file->PairedKey.empty())
            {
                for (const auto* pair : disk->FindFile(file->PairedKey))
                {
                    files.push_back(*pair);
                }
            }
        }
    }
    return files;
}
[[nodiscard]] std::string FailureReason(const AssetEdit& edit, pg::Error error)
{
    using Failure = AssetEditFailure;
    if (error.Domain() != MakeAssetEditError(Failure::kInvalidRequest).Domain() ||
        error.Code() > std::to_underlying(Failure::kPaths))
    {
        return "Unknown asset edit error.";
    }
    switch (static_cast<Failure>(error.Code()))
    {
    case Failure::kTargetOccupied:
        return "Target or sidecar occupied: " + (edit.Target.empty() ? edit.Source : edit.Target);
    case Failure::kTargetPath:
        return "Cannot resolve a unique writable destination: " + edit.Target;
    case Failure::kIdentityMismatch:
        return "ID mismatch. Expected " + asset_tools::FormatAssetId(edit.Expected);
    case Failure::kDuplicateIdentity:
        return "ID already declared by another asset or orphan sidecar.";
    case Failure::kMetadata:
        return "Cannot verify the .meta file, importer or version.";
    case Failure::kMetadataPresent:
        return "Sidecar already present. Cannot replace an existing identity.";
    case Failure::kKnownSource:
        return "Known source. Restore or pair the original ID.";
    case Failure::kReferences:
        return "Unresolved or blocking references. Check References in the inspector.";
    case Failure::kWorkspace:
        return "Cannot verify the current workspace, project roots or write authorization.";
    case Failure::kSource:
        return "Source is unavailable or invalid for this operation.";
    case Failure::kDirty:
        return "Unsaved changes. Save the document first.";
    case Failure::kStaging:
        return "Failed to stage the file transaction.";
    case Failure::kPublish:
        return "Exclusive transfer failed. Transaction rolled back.";
    case Failure::kRefresh:
        return "Post-write validation failed. Transaction rolled back.";
    case Failure::kInputsChanged:
        return "Project, workspace or file changed during commit. Refresh and review again.";
    case Failure::kRecovery:
        return "Rollback incomplete. Review the reported recovery files.";
    case Failure::kTexture:
        return "No unique primary texture product.";
    case Failure::kPaths:
        return "Path references still need review.";
    case Failure::kInvalidRequest:
        return "Invalid edit request.";
    }
    return "Unknown asset edit error.";
}
} // namespace

void AssetBrowser::ArmDrag(std::optional<AssetDrag> drag)
{
    Drag = std::move(drag);
    if (Drag)
    {
        static std::atomic<std::uint64_t> nextToken{1};
        Token = nextToken.fetch_add(1, std::memory_order_relaxed);
    }
}

std::optional<AssetDrag> AssetBrowser::TakeDrag(std::uint64_t token)
{
    return token == Token ? std::exchange(Drag, std::nullopt) : std::nullopt;
}

void RefreshEditorAssets(const EditorProject& project, EditorAssetIndex& assets, EditorPanels& panels)
{
    const auto policy = project.Directory / project.AuthorPolicy.value_or("AssetStage.json");
    std::error_code error;
    if (!project.AuthorPolicy && assets.Author() == nullptr && !assets.Disk().Stale &&
        std::filesystem::symlink_status(policy, error).type() == std::filesystem::file_type::not_found)
    {
        panels.ShowRefreshResult();
        return;
    }
#if PG_PLATFORM_WINDOWS
    constexpr std::string_view kTarget = "Windows";
#elif PG_PLATFORM_MACOS
    constexpr std::string_view kTarget = "macOS";
#else
    constexpr std::string_view kTarget = "Linux";
#endif
    const auto author = asset_tools::ReadAuthorProject(project.Directory / "Project.toml", policy, kTarget);
    if (!author)
    {
        assets.Invalidate();
        panels.ShowAuthorError(author.error().Key + " " + author.error().Location + " " + author.error().Reason);
        return;
    }
    if (!assets.RefreshAuthor(*author))
    {
        panels.ShowAuthorError("Asset scan failed. Check project mounts and refresh.");
        return;
    }
    panels.ShowRefreshResult();
}

void AssetSelection::Refresh(const EditorAssetIndex& index)
{
    if (Key.empty() || index.Disk().Stale)
    {
        return;
    }
    const auto* current = index.FindEntry(Key);
    if (index.Author() != nullptr && Id.IsValid())
    {
        const auto sources = index.Disk().Snapshot->FindSource(Id);
        if (sources.size() == 1)
        {
            Key = sources.front()->Analysis.Key;
            return;
        }
        // 冲突行仍可查看诊断，但不能猜测已消失的源对应哪一个副本。
        if (current == nullptr || current->Id != Id)
        {
            *this = {};
        }
        return;
    }
    if (current == nullptr)
    {
        *this = {};
    }
    else
    {
        Id = current->Id;
    }
}

void AssetBrowser::Queue(std::span<const AssetEdit> entries) { Enqueue(entries, nullptr); }

void AssetBrowser::Queue(std::span<const AssetEdit> entries, const EditorAssetIndex& index)
{
    if (index.Author() != nullptr)
    {
        Enqueue(entries, &index);
    }
}

void AssetBrowser::Enqueue(std::span<const AssetEdit> entries, const EditorAssetIndex* index)
{
    const auto project = index != nullptr ? index->Author()->ProjectId() : asset_tools::AssetId{};
    if (entries.empty() || (State != Phase::kIdle && (State != Phase::kQueued || Project != project)))
    {
        return;
    }
    if (State == Phase::kIdle)
    {
        Entries.clear();
        Sources.clear();
        Completed.clear();
        Project = project;
        Next = 0;
        State = Phase::kQueued;
    }
    for (const auto& edit : entries)
    {
        if (edit.Operation == AssetEditOperation::kImport && !edit.Source.empty())
        {
            const auto found = std::ranges::find_if(
                Entries, [&](const auto& item)
                { return item.Operation == AssetEditOperation::kImport && item.Source == edit.Source; });
            if (found != Entries.end())
            {
                // 保留最初确认的源版本。重新筛选加入的未决定项也不能覆盖已有决定。
                if (edit.Decision != AssetIdentityDecision::kUnknown)
                {
                    *found = edit;
                }
                continue;
            }
        }
        Entries.push_back(edit);
        if (index != nullptr)
        {
            Sources.push_back({Observe(edit, *index)});
        }
    }
}

bool AssetBrowser::ReadyToConfirm() const
{
    return State == Phase::kQueued && std::ranges::none_of(Entries,
                                                           [](const auto& edit)
                                                           {
                                                               return edit.Operation == AssetEditOperation::kImport &&
                                                                      edit.Decision == AssetIdentityDecision::kUnknown;
                                                           });
}

void AssetBrowser::Confirm()
{
    if (ReadyToConfirm())
    {
        State = Phase::kRunning;
    }
}
bool AssetBrowser::ConfirmPaths(std::span<const AssetPathUse> reviewed)
{
    if (State != Phase::kReview || !std::ranges::equal(Paths, reviewed))
    {
        return false;
    }
    State = Phase::kRunning;
    return true;
}
void AssetBrowser::Cancel()
{
    for (const auto& edit : Pending())
    {
        Completed.push_back(
            {.Key = Key(edit), .Outcome = AssetEditOutcome::kCancelled, .Reason = "Cancelled before starting"});
    }
    Next = Entries.size();
    State = Phase::kIdle;
    Paths.clear();
}
void AssetBrowser::Pump(EditorAssetIndex& index, SceneWorkspace& workspace)
{
    if (State != Phase::kRunning)
    {
        return;
    }
    const auto& edit = Entries.at(Next);
    const auto finish = [&](AssetEditOutcome outcome, std::string reason, asset_tools::AssetId id = {})
    {
        Completed.push_back({.Key = Key(edit), .Outcome = outcome, .Id = id, .Reason = std::move(reason)});
        Paths.clear();
        if (++Next == Entries.size())
        {
            State = Phase::kIdle;
        }
    };
    if (!Sources.empty() && (index.Author() == nullptr || index.Author()->ProjectId() != Project ||
                             Observe(edit, index) != Sources.at(Next).Files))
    {
        finish(AssetEditOutcome::kFailed, "Reviewed source or project changed. Refresh and review again.");
        return;
    }
    auto plan = edit.Operation == AssetEditOperation::kCreateMaterial
                    ? PlanBaseColorMaterial(index, workspace, {.Asset = edit.Expected}, edit.Target)
                    : PlanAssetEdit(index, workspace, edit);
    if (!plan)
    {
        finish(AssetEditOutcome::kFailed, FailureReason(edit, plan.error()));
        return;
    }
    if (!Paths.empty())
    {
        if (ReviewEpoch != index.Epoch() || ReviewRevision != workspace.Revision() || !plan->ConfirmPaths(Paths))
        {
            finish(AssetEditOutcome::kFailed, "Paths or workspace changed during review.");
            return;
        }
    }
    else if (!plan->PathUses().empty())
    {
        Paths.assign_range(plan->PathUses());
        ReviewEpoch = index.Epoch();
        ReviewRevision = workspace.Revision();
        State = Phase::kReview;
        return;
    }
    if (const auto applied = ApplyAssetEdit(index, workspace, *plan); !applied)
    {
        finish(AssetEditOutcome::kFailed, FailureReason(edit, applied.error()));
        return;
    }
    finish(AssetEditOutcome::kCommitted, std::format("Committed {}", plan->Key()), plan->Id());
}
} // namespace pg::editor
