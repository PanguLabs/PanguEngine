#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::asset_tools
{
enum class CookMode : std::uint8_t
{
    kDevelopment,
    kShipping,
    kProjectCI,
};

enum class CookCoverage : std::uint8_t
{
    kClosure,
    kAll,
};

struct CookTag
{
    std::string_view Tag;
    bool IncludeChildTags{true};
};

struct CookRules
{
    std::span<const std::string_view> Directories;
    std::span<const CookTag> Tags;
    std::span<const std::string_view> Plugins;
};

struct RawCookCandidate
{
    FileRecord File;
    // 非空表示清单明确要求原样交付，值为规则所在的位置。
    std::string RuleLocation;
};

struct RawCookDecision
{
    std::string RuleLocation;
    // 已准入的原件没有排除原因。
    std::string Exclusion;
    std::string RelatedLocation;
};

struct PlannedInitialMapping
{
    ProductId Id;
    std::int32_t Priority{};

    bool operator==(const PlannedInitialMapping&) const = default;
};

struct CookSelection
{
    std::span<const AssetMount> Mounts;
    // 与刷新 Registry 使用相同的挂载和判权输入。
    AssetDomainInputs Domains{};
    std::span<const ProductId> Roots;
    // 非空时须与同轮扫描中的项目激活顺序和优先级一致。
    std::span<const PlannedInitialMapping> InitialMappings;
    std::span<const ProductId> DefaultResources;
    std::string_view ProjectPolicyKey{"/Project.toml"};
    CookRules AlwaysCook{};
    CookRules Exclude{};
    std::span<const RawCookCandidate> RawCandidates;
    CookMode Mode{};
    CookCoverage Coverage{};
};

struct PlannedProduct
{
    ProductId Id;
    AssetKind Kind{};
    CookOwner Owner;
    const RegistrySource* Source{};
    std::vector<PlannedReference> References;
    std::vector<FileRecord> Inputs;
    // 记录项目拥有或归属未确认的读取项，由生成器判断其设置是否生效。
    std::vector<std::string> ProjectInputs;
};

struct CookPlan
{
    // 保持产品借用的来源及图数据有效。
    std::shared_ptr<const RegistrySnapshot> Snapshot;
    std::vector<PlannedProduct> Products;
    std::vector<PlannedInitialMapping> InitialMappings;
    std::vector<FileRecord> RawMembers;
    std::vector<AssetIssue> Diagnostics;
    std::map<std::string, CookOwner, std::less<>> RawOwners;
    std::optional<CookOwner> ProjectOwner;
    std::map<std::string, RawCookDecision, std::less<>> RawDecisions;
    CookMode Mode{};
};

struct CookError
{
    AssetIssue Issue;
    // 从本次交付根到诊断位置，保留每条边的实际位置。
    std::vector<GraphEdge> Chain;
    std::vector<AssetIssue> AdditionalIssues;
};

[[nodiscard]] std::expected<CookPlan, CookError> PlanCook(const RefreshResult& scan, const CookSelection& selection);
// 返回命中此来源的目录、标签和 Plugin 规则在作者策略中的位置。
[[nodiscard]] std::expected<std::vector<std::string>, CookError>
MatchingCookRules(const CookSelection& selection, const FileRecord& file, const SourceAnalysis& source);
} // namespace pg::asset_tools
