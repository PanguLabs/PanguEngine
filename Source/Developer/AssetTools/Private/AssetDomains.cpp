#include "AssetDomains.h"

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools::detail
{
namespace
{
[[nodiscard]] bool IsPlugin(AssetDomain domain)
{
    return domain == AssetDomain::kEnginePlugin || domain == AssetDomain::kProjectPlugin;
}

[[nodiscard]] AssetIssue AtSite(const ReferenceSite& site, AssetIssueCategory category, std::string reason)
{
    AssetIssue issue{
        .Category = category,
        .Key = site.Key,
        .Location = site.Location,
        .Reason = std::move(reason),
    };
    if (site.TargetKind == ReferenceTargetKind::kSource)
    {
        issue.RelatedIdentity = site.Target.Asset;
    }
    else
    {
        issue.RelatedIdentity = site.Target;
    }
    return issue;
}

[[nodiscard]] bool AllowsOriginalOwner(const AssetOwnerPolicy& from, const AssetOwner& to, bool direct)
{
    switch (from.Owner.Domain)
    {
    case AssetDomain::kEngine:
        return false;
    case AssetDomain::kEnginePlugin:
        return to.Domain == AssetDomain::kEngine || (to.Domain == AssetDomain::kEnginePlugin && direct);
    case AssetDomain::kProject:
        return to.Domain != AssetDomain::kProject;
    case AssetDomain::kProjectPlugin:
        return to.Domain == AssetDomain::kEngine || (to.Domain == AssetDomain::kProject && !from.Reusable) ||
               (IsPlugin(to.Domain) && direct);
    }
    return false;
}

[[nodiscard]] unsigned ScopeBits(AssetScope scope) { return static_cast<unsigned>(scope); }

[[nodiscard]] unsigned AvailableScopes(AssetScope scope)
{
    const auto bits = ScopeBits(scope);
    // Runtime 内容也可以供编辑器和工具使用。
    return (bits & ScopeBits(AssetScope::kRuntime)) != 0 ? ScopeBits(AssetScope::kAll) : bits;
}

[[nodiscard]] bool AllowsScope(const ReferenceSite& site, AssetScope from, AssetScope to)
{
    const auto runtime = ScopeBits(AssetScope::kRuntime);
    const auto editor = ScopeBits(AssetScope::kEditor);
    const auto available = AvailableScopes(to);
    if (site.Policy.Scope == ReferenceScope::kEditorOnly)
    {
        return (ScopeBits(from) & (runtime | editor)) != 0 && (available & editor) != 0;
    }
    return (available & ScopeBits(from)) == ScopeBits(from);
}

struct DeliveryDomain
{
    std::string_view Provider;
    bool Dlc{};

    bool operator==(const DeliveryDomain&) const = default;
};

[[nodiscard]] DeliveryDomain MountedDelivery(const AssetOwnerPolicy& owner, const AssetMountDelivery* delivery)
{
    return {
        .Provider =
            delivery == nullptr || delivery->ProviderPluginId.empty() ? owner.Owner.Id : delivery->ProviderPluginId,
        .Dlc = delivery == nullptr ? owner.Dlc : delivery->Dlc,
    };
}

struct TargetDomain
{
    AssetOwner Owner;
    DeliveryDomain Delivery;
    AssetKind Kind{};
    AssetScope Scope{AssetScope::kAll};
    bool Enabled{};
    bool ProviderEnabled{};
};

struct DirectDependencies
{
    const AssetDomainDependency* Owner{};
    const AssetDomainDependency* Provider{};
};

[[nodiscard]] bool AllowsDlc(const AssetOwner& from, const DeliveryDomain& delivery, const TargetDomain& to,
                             bool providerDirect, ReferenceLocation location)
{
    if (delivery == to.Delivery)
    {
        return true;
    }
    if (delivery.Dlc)
    {
        return (!to.Delivery.Dlc && (from == to.Owner || !IsPlugin(to.Owner.Domain))) || providerDirect;
    }
    return !to.Delivery.Dlc ||
           (location == ReferenceLocation::kExternal &&
            (from.Domain == AssetDomain::kProject || (from.Domain == AssetDomain::kProjectPlugin && providerDirect)));
}

[[nodiscard]] std::optional<AssetIssue> CheckDependency(const ReferenceSite& site,
                                                        const AssetDomainDependency* dependency, bool enabled)
{
    if (dependency == nullptr)
    {
        return {};
    }
    if (dependency->Requirement == AssetDependencyRequirement::kRequired && !enabled)
    {
        return AtSite(site, AssetIssueCategory::kForbiddenReference,
                      "必需资产依赖缺失或未启用 " + std::string(dependency->Target.Id));
    }
    if (dependency->Requirement == AssetDependencyRequirement::kOptional && site.Policy.Load == ReferenceLoad::kHard &&
        site.Policy.Location == ReferenceLocation::kLocal)
    {
        return AtSite(site, AssetIssueCategory::kForbiddenReference, "可选资产依赖不能用于 Hard + Local");
    }
    return {};
}

[[nodiscard]] ReferenceCheck CheckTarget(const ReferenceSite& site, const DomainContext& context,
                                         const TargetDomain& target, ReferenceResolution resolution)
{
    const auto& from = *context.SourceOwner;
    const auto delivery = MountedDelivery(from, context.SourceDelivery);
    const bool sameOwner = from.Owner == target.Owner;
    DirectDependencies dependencies;
    for (const auto& dependency : from.Dependencies)
    {
        if (!sameOwner && dependency.Target == target.Owner)
        {
            if (dependencies.Owner != nullptr)
            {
                return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidDomain, "直接资产依赖声明有歧义"));
            }
            dependencies.Owner = &dependency;
        }
    }
    if (!sameOwner && !AllowsOriginalOwner(from, target.Owner, dependencies.Owner != nullptr))
    {
        return std::unexpected(
            AtSite(site, AssetIssueCategory::kForbiddenReference,
                   "资产域未授权引用 " + std::string(from.Owner.Id) + " -> " + std::string(target.Owner.Id)));
    }
    const bool usesProviderDependency =
        delivery != target.Delivery &&
        (target.Delivery.Dlc || (delivery.Dlc && !sameOwner && IsPlugin(target.Owner.Domain)));
    const auto* provider = delivery.Provider == from.Owner.Id ? &from : context.SourceProvider;
    if (usesProviderDependency && provider != nullptr && provider->Enabled && provider->Owner.Id == delivery.Provider &&
        (provider == &from || IsPlugin(provider->Owner.Domain)))
    {
        for (const auto& dependency : provider->Dependencies)
        {
            if (dependency.Target.Id == target.Delivery.Provider &&
                (dependency.Target == target.Owner || IsPlugin(dependency.Target.Domain)))
            {
                if (dependencies.Provider != nullptr)
                {
                    return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidDomain, "直接交付依赖声明有歧义"));
                }
                dependencies.Provider = &dependency;
            }
        }
    }
    if (!AllowsDlc(from.Owner, delivery, target, dependencies.Provider != nullptr, site.Policy.Location))
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kForbiddenReference,
                                      "交付单元未授权引用 " + std::string(delivery.Provider) + " -> " +
                                          std::string(target.Delivery.Provider)));
    }
    if (auto issue = CheckDependency(site, dependencies.Owner, target.Enabled))
    {
        return std::unexpected(std::move(*issue));
    }
    if (auto issue = CheckDependency(site, dependencies.Provider, target.ProviderEnabled))
    {
        return std::unexpected(std::move(*issue));
    }
    if (site.Policy.Location == ReferenceLocation::kExternal && site.Policy.Load == ReferenceLoad::kHard &&
        !std::ranges::contains(context.RequiredExternal, target.Delivery.Provider))
    {
        return std::unexpected(
            AtSite(site, AssetIssueCategory::kForbiddenReference,
                   "Hard + External 缺少已声明的必需外部前提 " + std::string(target.Delivery.Provider)));
    }
    if (site.ExpectedKind != target.Kind)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kReferenceKindMismatch, "目标 Kind 与字段要求不符"));
    }
    if (!AllowsScope(site, context.SourceScope, target.Scope))
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kReferenceScopeMismatch, "目标不覆盖引用位置的作用域"));
    }
    return resolution;
}

[[nodiscard]] std::expected<TargetDomain, AssetIssue>
ReadExternalTarget(const ReferenceSite& site, const DomainContext& context, const ExternalProductDeclaration& external)
{
    const auto* provider = context.ExternalProviders.size() == 1U ? context.ExternalProviders.front() : nullptr;
    const auto* owner = context.ExternalOwners.size() == 1U ? context.ExternalOwners.front() : nullptr;
    if (external.ProviderPluginId == external.Owner.Id && owner == nullptr)
    {
        owner = provider;
    }
    if (external.Id != site.Target || external.Owner.Id.empty() || external.ProviderPluginId.empty() ||
        external.Kind == AssetKind::kUnknown || external.DeclarationKey.empty() || context.ExternalOwners.size() > 1U ||
        context.ExternalProviders.size() > 1U || (owner != nullptr && external.Owner != owner->Owner) ||
        (provider != nullptr &&
         (!IsPlugin(provider->Owner.Domain) || provider->Owner.Id != external.ProviderPluginId)) ||
        (external.ProviderPluginId == external.Owner.Id && !IsPlugin(external.Owner.Domain)))
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidExternalDeclaration,
                                      "外部产品声明与提供者不符 " + std::string(external.DeclarationKey)));
    }
    return TargetDomain{
        .Owner = external.Owner,
        .Delivery = {.Provider = external.ProviderPluginId, .Dlc = external.Dlc},
        .Kind = external.Kind,
        .Scope = external.Scope,
        .Enabled = owner != nullptr && owner->Enabled,
        .ProviderEnabled = provider != nullptr && provider->Enabled,
    };
}

[[nodiscard]] std::expected<TargetDomain, AssetIssue> ReadMountedTarget(const ReferenceSite& site,
                                                                        const MountedReferenceTarget& mounted)
{
    const auto* source = mounted.Product.Source;
    const auto* product = mounted.Product.Declaration;
    if (source == nullptr || source->Status != AssetStatus::kValid || source->Analysis.Id != site.Target.Asset ||
        (site.TargetKind == ReferenceTargetKind::kProduct && (product == nullptr || product->Id != site.Target)))
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kUnresolvedReference, "已挂载目标缺失、无效或有歧义"));
    }
    if (mounted.Owner == nullptr)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidDomain, "目标缺少唯一的资产 Owner"));
    }
    return TargetDomain{
        .Owner = mounted.Owner->Owner,
        .Delivery = MountedDelivery(*mounted.Owner, mounted.Delivery),
        .Kind = site.TargetKind == ReferenceTargetKind::kSource ? source->Analysis.Kind : product->Kind,
        .Scope = mounted.Scope,
        .Enabled = mounted.Owner->Enabled,
        .ProviderEnabled = true,
    };
}

[[nodiscard]] std::string_view OwnerKey(const AssetOwnerPolicy& policy)
{
    return policy.DeclarationKey.empty() ? policy.Owner.Id : policy.DeclarationKey;
}

[[nodiscard]] AssetIssue OwnerIssue(std::string_view key, std::string location, std::string reason)
{
    return {
        .Category = AssetIssueCategory::kInvalidDomain,
        .Key = std::string(key),
        .Location = std::move(location),
        .Reason = std::move(reason),
    };
}

struct ReferenceEdge
{
    std::size_t Source{};
    const ReferenceSite* Site{};
    const RegistrySource* Target{};
    const ExternalProductDeclaration* External{};
};

using IncomingReferences = std::map<const RegistrySource*, std::vector<ReferenceEdge>>;
using ProjectPaths = std::map<const RegistrySource*, const ReferenceEdge*>;

[[nodiscard]] ProjectPaths FindProjectPaths(const IncomingReferences& incoming,
                                            std::span<const RegistrySource* const> projectSources,
                                            std::span<const ReferenceEdge> externalProject,
                                            const std::vector<RegistrySource>& sources)
{
    ProjectPaths paths;
    std::vector<const RegistrySource*> pending(projectSources.begin(), projectSources.end());
    for (const auto* source : projectSources)
    {
        paths.emplace(source, nullptr);
    }
    for (const auto& edge : externalProject)
    {
        const auto* from = &sources.at(edge.Source);
        if (paths.emplace(from, &edge).second)
        {
            pending.push_back(from);
        }
    }
    // 从项目内容反向遍历。每个资产只记录一条最短链，循环会在已访问节点终止。
    for (std::size_t index = 0; index < pending.size(); ++index)
    {
        if (const auto entry = incoming.find(pending.at(index)); entry != incoming.end())
        {
            for (const auto& edge : entry->second)
            {
                const auto* from = &sources.at(edge.Source);
                if (paths.emplace(from, &edge).second)
                {
                    pending.push_back(from);
                }
            }
        }
    }
    return paths;
}

[[nodiscard]] std::string DescribeProjectPath(const ReferenceEdge& first, const ProjectPaths& paths)
{
    std::string description = "可复用插件引用链引入项目内容 ";
    const auto* edge = &first;
    while (edge != nullptr)
    {
        description += edge->Site->Key + "#" + edge->Site->Location + " -> ";
        if (edge->External != nullptr)
        {
            description += edge->External->DeclarationKey;
            break;
        }
        const auto* next = paths.at(edge->Target);
        if (next == nullptr)
        {
            description += edge->Target->Analysis.Key;
        }
        edge = next;
    }
    return description;
}
} // namespace

ReferenceCheck ValidateReference(const ReferenceSite& site, const DomainContext& context)
{
    if (context.SourceOwner == nullptr || !context.SourceOwner->Enabled)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidDomain, "引用源缺少唯一且已启用的资产 Owner"));
    }
    if (context.Mounted.size() > 1U)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kUnresolvedReference, "多个已挂载声明匹配引用目标"));
    }

    const bool externalSite = site.Policy.Location == ReferenceLocation::kExternal;
    if (externalSite && site.TargetKind == ReferenceTargetKind::kSource)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kForbiddenReference, "源资产引用必须指向本地目标"));
    }
    if (externalSite && context.External.size() > 1U)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidExternalDeclaration, "外部产品声明有歧义"));
    }
    const auto* declaration = externalSite && !context.External.empty() ? context.External.front() : nullptr;
    std::optional<TargetDomain> external;
    if (declaration != nullptr)
    {
        auto observed = ReadExternalTarget(site, context, *declaration);
        if (!observed)
        {
            return std::unexpected(std::move(observed.error()));
        }
        external = *observed;
    }

    if (!context.Mounted.empty())
    {
        const auto& mounted = context.Mounted.front();
        auto target = ReadMountedTarget(site, mounted);
        if (!target)
        {
            return std::unexpected(std::move(target.error()));
        }
        if (external &&
            (external->Owner != target->Owner || external->Kind != target->Kind ||
             (AvailableScopes(external->Scope) & AvailableScopes(target->Scope)) != AvailableScopes(external->Scope) ||
             external->Delivery != target->Delivery))
        {
            return std::unexpected(AtSite(site, AssetIssueCategory::kInvalidExternalDeclaration,
                                          "已挂载产品与外部声明不符 " + std::string(declaration->DeclarationKey)));
        }
        if (target->Enabled)
        {
            if (external)
            {
                target->Scope = external->Scope;
            }
            return CheckTarget(site, context, *target, mounted.Product);
        }
    }
    if (external)
    {
        return CheckTarget(site, context, *external, declaration);
    }
    return std::unexpected(
        AtSite(site, AssetIssueCategory::kUnresolvedReference, "找不到已启用的挂载目标或可用的外部产品声明"));
}

RegistryDomains::RegistryDomains(const RegistrySnapshot& snapshot, std::span<const AssetMount> mounts,
                                 const AssetDomainInputs& inputs, std::vector<AssetIssue>& issues)
    : Snapshot(&snapshot)
    , RequiredExternal(inputs.RequiredExternal)
{
    for (const auto& policy : inputs.Owners)
    {
        Owners[policy.Owner.Id].push_back(&policy);
    }
    for (const auto& policy : inputs.Owners)
    {
        if (policy.Owner.Id.empty() || Owners.at(policy.Owner.Id).size() != 1U)
        {
            issues.push_back(OwnerIssue(OwnerKey(policy), "/id", "资产 Owner ID 缺失或重复"));
        }
        if (!policy.Enabled)
        {
            continue;
        }
        for (const auto& dependency : policy.Dependencies)
        {
            const auto entry = Owners.find(dependency.Target.Id);
            if (dependency.Requirement == AssetDependencyRequirement::kRequired &&
                (entry == Owners.end() || entry->second.size() != 1U || !entry->second.front()->Enabled ||
                 entry->second.front()->Owner != dependency.Target))
            {
                issues.push_back(
                    OwnerIssue(OwnerKey(policy), "/assets/dependencies",
                               "必需资产依赖缺失、未启用或 Owner 不符 " + std::string(dependency.Target.Id)));
            }
        }
    }
    for (const auto& mount : mounts)
    {
        const auto* owner = FindUniqueOwner(mount.Owner);
        const auto* delivery = mount.Delivery ? &*mount.Delivery : nullptr;
        if (owner == nullptr)
        {
            issues.push_back(OwnerIssue(mount.VirtualPrefix, "/owner", "挂载根缺少唯一的资产 Owner " + mount.Owner));
        }
        Mounts.emplace(mount.VirtualPrefix,
                       SourceDomain{
                           .Owner = owner,
                           .Scope = mount.Scope,
                           .Delivery = delivery,
                           .Provider = delivery == nullptr ? nullptr : FindUniqueOwner(delivery->ProviderPluginId),
                       });
    }
    for (const auto& declaration : inputs.TrustedExternalProducts)
    {
        External[declaration.Id].push_back(&declaration);
    }
}

const AssetOwnerPolicy* RegistryDomains::FindUniqueOwner(std::string_view id) const
{
    const auto entry = Owners.find(id);
    return !id.empty() && entry != Owners.end() && entry->second.size() == 1U ? entry->second.front() : nullptr;
}

RegistryDomains::SourceDomain RegistryDomains::FindDomain(const RegistrySource& source) const
{
    const auto files = Snapshot->FindFile(source.Analysis.Key);
    if (files.size() == 1U)
    {
        if (const auto entry = Mounts.find(files.front()->MountPrefix); entry != Mounts.end())
        {
            return entry->second;
        }
    }
    return {};
}

ReferenceCheck RegistryDomains::Resolve(const RegistrySource& source, const ReferenceSite& site) const
{
    const auto from = FindDomain(source);
    const auto sources = Snapshot->FindSource(site.Target.Asset);
    if (sources.size() > 1U)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kUnresolvedReference, "目标源资产 ID 有歧义"));
    }
    const auto products = site.TargetKind == ReferenceTargetKind::kProduct ? Snapshot->FindProduct(site.Target)
                                                                           : std::span<const RegistryProduct>{};
    if (products.size() > 1U)
    {
        return std::unexpected(AtSite(site, AssetIssueCategory::kUnresolvedReference, "产品 ID 有歧义"));
    }
    MountedReferenceTarget mounted;
    DomainContext context{
        .SourceOwner = from.Owner,
        .SourceScope = from.Scope,
        .SourceDelivery = from.Delivery,
        .SourceProvider = from.Provider,
        .RequiredExternal = RequiredExternal,
    };
    if (!sources.empty())
    {
        const auto to = FindDomain(*sources.front());
        // 已观察到本地资产时，不允许用外部声明补造缺失的 SubId。
        mounted = {
            .Product = products.empty() ? RegistryProduct{.Source = sources.front()} : products.front(),
            .Owner = to.Owner,
            .Scope = to.Scope,
            .Delivery = to.Delivery,
        };
        context.Mounted = {&mounted, 1};
    }
    if (const auto declarations = External.find(site.Target); declarations != External.end())
    {
        context.External = declarations->second;
        if (const auto owner = Owners.find(context.External.front()->Owner.Id); owner != Owners.end())
        {
            context.ExternalOwners = owner->second;
        }
        if (const auto provider = Owners.find(context.External.front()->ProviderPluginId); provider != Owners.end())
        {
            context.ExternalProviders = provider->second;
        }
    }
    return ValidateReference(site, context);
}

std::optional<PlannedReference> RegistryDomains::DescribeCookReference(const GraphEdge& edge) const
{
    const auto* id = std::get_if<ProductId>(&edge.To);
    if (id == nullptr ||
        (edge.Resolution != GraphResolution::kMounted && edge.Resolution != GraphResolution::kExternal))
    {
        return {};
    }
    PlannedReference reference{.Edge = edge, .Provider = {}};
    if (edge.Resolution == GraphResolution::kMounted)
    {
        const auto products = Snapshot->FindProduct(*id);
        if (products.size() != 1U)
        {
            return {};
        }
        const auto& product = products.front();
        reference.Kind = product.Declaration->Kind;
        if (edge.Policy.Location == ReferenceLocation::kLocal)
        {
            return reference;
        }
        const auto domain = FindDomain(*product.Source);
        if (domain.Owner == nullptr)
        {
            return {};
        }
        reference.Provider = CookProvider{
            .Owner = {.Domain = domain.Owner->Owner.Domain, .Id = std::string(domain.Owner->Owner.Id)},
            .Id = std::string(MountedDelivery(*domain.Owner, domain.Delivery).Provider),
            .DeclarationKey = {},
            .Required = edge.Policy.Load == ReferenceLoad::kHard,
        };
    }
    const auto external = External.find(*id);
    if (external != External.end() && external->second.size() == 1U)
    {
        const auto& declaration = *external->second.front();
        reference.Kind = declaration.Kind;
        reference.Provider = CookProvider{
            .Owner = {.Domain = declaration.Owner.Domain, .Id = std::string(declaration.Owner.Id)},
            .Id = std::string(declaration.ProviderPluginId),
            .DeclarationKey = std::string(declaration.DeclarationKey),
            .Digest = declaration.Digest,
            .Required = edge.Policy.Load == ReferenceLoad::kHard,
        };
    }
    if (!reference.Provider)
    {
        return {};
    }
    return reference;
}

SourceDomainIssues RegistryDomains::Validate(const std::vector<RegistrySource>& sources) const
{
    SourceDomainIssues issues(sources.size());
    IncomingReferences incoming;
    std::vector<const RegistrySource*> project;
    std::vector<ReferenceEdge> externalProject;
    std::vector<ReferenceEdge> reusable;
    const bool findProjectPaths = std::ranges::any_of(
        Owners, [](const auto& entry) { return entry.second.size() == 1U && entry.second.front()->Reusable; });
    for (std::size_t index = 0; index < sources.size(); ++index)
    {
        const auto& source = sources.at(index);
        const auto* owner = FindDomain(source).Owner;
        if (findProjectPaths && owner != nullptr && owner->Owner.Domain == AssetDomain::kProject)
        {
            project.push_back(&source);
        }
        for (const auto& site : source.Analysis.References)
        {
            auto result = Resolve(source, site);
            if (!result)
            {
                issues.at(index).push_back(std::move(result.error()));
                continue;
            }
            if (!findProjectPaths)
            {
                continue;
            }

            ReferenceEdge edge{.Source = index, .Site = &site};
            if (const auto* resolved = std::get_if<RegistryProduct>(&*result); resolved != nullptr)
            {
                edge.Target = resolved->Source;
                incoming[edge.Target].push_back(edge);
            }
            else
            {
                const auto* external = std::get<const ExternalProductDeclaration*>(*result);
                if (external->Owner.Domain != AssetDomain::kProject)
                {
                    continue;
                }
                edge.External = external;
                externalProject.push_back(edge);
            }
            if (owner != nullptr && owner->Reusable)
            {
                reusable.push_back(edge);
            }
        }
    }
    if (!reusable.empty())
    {
        const auto paths = FindProjectPaths(incoming, project, externalProject, sources);
        for (const auto& edge : reusable)
        {
            if (edge.External != nullptr || paths.contains(edge.Target))
            {
                issues.at(edge.Source)
                    .push_back(
                        AtSite(*edge.Site, AssetIssueCategory::kForbiddenReference, DescribeProjectPath(edge, paths)));
            }
        }
    }
    return issues;
}
} // namespace pg::asset_tools::detail
