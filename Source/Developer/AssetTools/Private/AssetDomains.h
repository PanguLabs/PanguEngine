#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace pg::asset_tools::detail
{
struct MountedReferenceTarget
{
    RegistryProduct Product;
    const AssetOwnerPolicy* Owner{};
    AssetScope Scope{AssetScope::kAll};
    const AssetMountDelivery* Delivery{};
};

struct DomainContext
{
    const AssetOwnerPolicy* SourceOwner{};
    AssetScope SourceScope{AssetScope::kAll};
    const AssetMountDelivery* SourceDelivery{};
    const AssetOwnerPolicy* SourceProvider{};
    std::span<const MountedReferenceTarget> Mounted;
    std::span<const ExternalProductDeclaration* const> External;
    std::span<const AssetOwnerPolicy* const> ExternalOwners;
    std::span<const AssetOwnerPolicy* const> ExternalProviders;
    std::span<const std::string_view> RequiredExternal;
};

// 借用解析结果的寿命由本轮快照和宿主输入决定。
using ReferenceResolution = std::variant<RegistryProduct, const ExternalProductDeclaration*>;
using ReferenceCheck = std::expected<ReferenceResolution, AssetIssue>;

[[nodiscard]] ReferenceCheck ValidateReference(const ReferenceSite& site, const DomainContext& context);

using SourceDomainIssues = std::vector<std::vector<AssetIssue>>;

class RegistryDomains
{
public:
    RegistryDomains(const RegistrySnapshot& snapshot, std::span<const AssetMount> mounts,
                    const AssetDomainInputs& inputs, std::vector<AssetIssue>& issues);

    [[nodiscard]] ReferenceCheck Resolve(const RegistrySource& source, const ReferenceSite& site) const;
    [[nodiscard]] std::optional<PlannedReference> DescribeCookReference(const GraphEdge& edge) const;
    [[nodiscard]] SourceDomainIssues Validate(const std::vector<RegistrySource>& sources) const;

private:
    struct SourceDomain
    {
        const AssetOwnerPolicy* Owner{};
        AssetScope Scope{AssetScope::kAll};
        const AssetMountDelivery* Delivery{};
        const AssetOwnerPolicy* Provider{};
    };

    [[nodiscard]] const AssetOwnerPolicy* FindUniqueOwner(std::string_view id) const;
    [[nodiscard]] SourceDomain FindDomain(const RegistrySource& source) const;

    const RegistrySnapshot* Snapshot{};
    std::span<const std::string_view> RequiredExternal;
    std::map<std::string_view, std::vector<const AssetOwnerPolicy*>, std::less<>> Owners;
    std::map<std::string_view, SourceDomain, std::less<>> Mounts;
    std::map<ProductId, std::vector<const ExternalProductDeclaration*>> External;
};
} // namespace pg::asset_tools::detail
