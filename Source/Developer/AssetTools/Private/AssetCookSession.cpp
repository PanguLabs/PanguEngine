#include <AssetCookSession.h>

#include "AssetDatabase.h"
#include "PublishedState.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>

#include <algorithm>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace pg::asset_tools
{
namespace
{
[[nodiscard]] std::unexpected<AssetIssue> CookIssue(AssetIssueCategory category, std::string key, std::string location,
                                                    std::string reason)
{
    return std::unexpected(AssetIssue{
        .Category = category,
        .Key = std::move(key),
        .Location = std::move(location),
        .Reason = std::move(reason),
    });
}
} // namespace

struct CookSession::State
{
    explicit State(ScanRequest request, PublicationIdentity identity)
        : Request(std::move(request))
        , Database(Request, nullptr)
        , Identity(std::move(identity))
    {
    }

    ScanRequest Request;
    detail::AssetDatabase Database;
    PublicationIdentity Identity;
    AssetRegistry Registry;
    std::shared_ptr<const RegistrySnapshot> Snapshot;
};

CookSession::CookSession(std::unique_ptr<State> state)
    : Session(std::move(state))
{
}
CookSession::CookSession(CookSession&&) noexcept = default;
CookSession& CookSession::operator=(CookSession&&) noexcept = default;
CookSession::~CookSession() = default;

Result<CookSession> BeginCook(const ScanRequest& scan, const std::filesystem::path& destination,
                              PublicationIdentity identity)
{
    if (scan.Cache.Access != AssetCacheAccess::kBuildToolWrite || scan.Cache.Directory.empty() || destination.empty())
    {
        return CookIssue(AssetIssueCategory::kInvalidPath, {}, "BeginCook", "Cook 会话需要数据库写入目录及交付根");
    }
    auto state = std::make_unique<CookSession::State>(scan, std::move(identity));
    const auto& database = state->Database.WriteAccess();
    if (database.Status != AssetCacheWrite::kSkipped)
    {
        return CookIssue(AssetIssueCategory::kUnreadable, {}, "writer.lock", database.Reason);
    }
    auto target = state->Database.LockDestination(destination);
    if (target.Status != AssetCacheWrite::kSkipped)
    {
        return CookIssue(AssetIssueCategory::kUnreadable, {}, ".pangu-cook.lock", std::move(target.Reason));
    }
    return CookSession(std::move(state));
}

RefreshResult CookSession::Refresh()
{
    if (!Session)
    {
        return {.Stale = true};
    }
    auto result = Session->Registry.RefreshWithDatabase(Session->Request, &Session->Database);
    Session->Snapshot = result.Stale ? nullptr : result.Snapshot;
    return result;
}

const std::filesystem::path& CookSession::Destination() const { return Session->Database.Destination(); }

Result<void> CookSession::LockPublicationDestination(const std::filesystem::path& destination)
{
    const auto access = Session->Database.LockDestination(destination);
    if (access.Status != AssetCacheWrite::kSkipped)
    {
        return CookIssue(AssetIssueCategory::kUnreadable, {}, ".pangu-cook.lock", access.Reason);
    }
    return {};
}

Result<void> CookSession::RecordPublication(const PublishedPair& pair)
{
    return detail::WritePublishedState(Session->Database.CacheDirectory(), Destination(), Session->Identity, pair);
}

Result<std::optional<PublishedPair>> CookSession::ReadPublication(const PublishedPair& actual) const
{
    return detail::ReadPublishedState(Session->Database.CacheDirectory(), Destination(), Session->Identity, actual);
}

std::expected<CookPlan, CookError> CookSession::Plan(const RefreshResult& refreshed, CookSelection selection) const
{
    if (!Session || !refreshed.Snapshot || refreshed.Snapshot != Session->Snapshot)
    {
        return std::unexpected(CookError{
            .Issue =
                {
                    .Category = AssetIssueCategory::kInputChanged,
                    .Reason = "必须使用本轮会话刷新结果规划 Cook",
                },
        });
    }
    const auto& request = Session->Request;
    selection.Mounts = request.Mounts;
    selection.Domains = request.Analysis.Domains == nullptr ? AssetDomainInputs{} : *request.Analysis.Domains;
    selection.ProjectPolicyKey = request.Analysis.ProjectPolicyKey;
    return PlanCook(refreshed, selection);
}

Result<void> CookSession::Revalidate(const CookPlan& plan) const { return Revalidate(plan, {}); }

Result<void> CookSession::Revalidate(const CookPlan& plan, std::span<const FileRecord> extraInputs) const
{
    if (!Session || !plan.Snapshot || plan.Snapshot != Session->Snapshot)
    {
        return CookIssue(AssetIssueCategory::kInputChanged, {}, "Revalidate", "计划不属于会话最近一次完整扫描");
    }
    const auto scan = ScanAssets(Session->Request.Mounts);
    if (!scan.Complete)
    {
        return CookIssue(AssetIssueCategory::kInputChanged, {}, "Revalidate", "无法重新完整枚举挂载");
    }
    const auto& members = plan.Snapshot->Members;
    const auto membership = std::ranges::mismatch(members, scan.Members);
    if (membership.in1 != members.end() || membership.in2 != scan.Members.end())
    {
        const auto& key = membership.in2 != scan.Members.end() ? membership.in2->Key : membership.in1->Key;
        return CookIssue(AssetIssueCategory::kInputChanged, key, "Revalidate", "挂载成员集合发生变化，请重试 Cook");
    }
    const auto& original = plan.Snapshot->Files;
    const auto changed = std::ranges::mismatch(original, scan.Files);
    if (changed.in1 != original.end() || changed.in2 != scan.Files.end())
    {
        const auto& key = changed.in2 != scan.Files.end() ? changed.in2->Key : changed.in1->Key;
        return CookIssue(AssetIssueCategory::kInputChanged, key, "Revalidate", "扫描成员或内容发生变化，请重试 Cook");
    }
    if (const auto* schema = Session->Request.Analysis.SceneSchemaInput)
    {
        if (auto verified = VerifyAssetInput(*schema); !verified)
        {
            return verified;
        }
    }
    for (const auto& product : plan.Products)
    {
        for (const auto& file : product.Inputs)
        {
            if (auto verified = VerifyAssetInput(file); !verified)
            {
                return verified;
            }
        }
    }
    for (const auto& file : plan.RawMembers)
    {
        if (auto verified = VerifyAssetInput(file); !verified)
        {
            return verified;
        }
    }
    for (const auto& file : extraInputs)
    {
        if (auto verified = VerifyAssetInput(file); !verified)
        {
            return verified;
        }
    }
    return {};
}
} // namespace pg::asset_tools
