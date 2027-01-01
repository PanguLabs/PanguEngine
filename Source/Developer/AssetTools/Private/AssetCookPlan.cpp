#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace pg::asset_tools
{
namespace
{
namespace fs = std::filesystem;
using EdgePaths = std::map<GraphNode, const GraphEdge*>;

[[nodiscard]] CookError Failure(AssetIssue issue, std::vector<GraphEdge> chain = {},
                                std::vector<AssetIssue> additionalIssues = {})
{
    return {.Issue = std::move(issue), .Chain = std::move(chain), .AdditionalIssues = std::move(additionalIssues)};
}

[[nodiscard]] CookError Error(AssetIssueCategory category, std::string_view key, std::string_view location,
                              std::string reason)
{
    return Failure({
        .Category = category,
        .Key = std::string(key),
        .Location = std::string(location),
        .RelatedIdentity = {},
        .Reason = std::move(reason),
    });
}

[[nodiscard]] bool Within(std::string_view key, std::string_view directory)
{
    return key.starts_with(directory) && key.substr(directory.size()).starts_with('/');
}

[[nodiscard]] bool IsPlugin(AssetDomain domain)
{
    return domain == AssetDomain::kEnginePlugin || domain == AssetDomain::kProjectPlugin;
}

[[nodiscard]] bool IsRuntime(AssetScope scope)
{
    return (std::to_underlying(scope) & std::to_underlying(AssetScope::kRuntime)) != 0;
}

[[nodiscard]] CookOwner Own(AssetOwner owner) { return {.Domain = owner.Domain, .Id = std::string(owner.Id)}; }

[[nodiscard]] std::string FoldDirectory(std::string_view rule)
{
    if (rule.ends_with('/'))
    {
        rule.remove_suffix(1);
    }
    if (!rule.starts_with('/') || !asset::detail::IsValidUtf8(rule))
    {
        return {};
    }
    rule.remove_prefix(1);
    if (rule.contains("//") || rule.ends_with('/') || rule.contains('\\'))
    {
        return {};
    }
    const fs::path path(std::u8string(rule.begin(), rule.end()));
    if (!HasPortableAssetPath(path) || path == "." || path.lexically_normal() != path)
    {
        return {};
    }
    return "/" + AssetPathUtf8(fs::path(FoldAssetPath(path)));
}

struct PreparedRules
{
    std::vector<std::string> Directories;
    CookRules Rules;

    [[nodiscard]] bool Matches(const SourceAnalysis& source, AssetOwner owner) const
    {
        const fs::path path(std::u8string(source.Key.begin(), source.Key.end()));
        const auto key = AssetPathUtf8(fs::path(FoldAssetPath(path)));
        return std::ranges::any_of(Directories, [&](const auto& directory) { return Within(key, directory); }) ||
               (IsPlugin(owner.Domain) && std::ranges::contains(Rules.Plugins, owner.Id)) ||
               std::ranges::any_of(Rules.Tags,
                                   [&](const CookTag& rule)
                                   {
                                       return std::ranges::any_of(
                                           source.Tags,
                                           [&](std::string_view tag)
                                           {
                                               return tag == rule.Tag ||
                                                      (rule.IncludeChildTags && tag.starts_with(rule.Tag) &&
                                                       tag.substr(rule.Tag.size()).starts_with('.'));
                                           });
                                   });
    }
};

[[nodiscard]] std::expected<PreparedRules, CookError> Prepare(const CookRules& rules, std::string_view key)
{
    PreparedRules prepared{.Directories = {}, .Rules = rules};
    for (const auto directory : rules.Directories)
    {
        auto folded = FoldDirectory(directory);
        if (folded.empty())
        {
            return std::unexpected(Error(AssetIssueCategory::kInvalidPath, key, directory, "Cook 目录规则无效"));
        }
        prepared.Directories.push_back(std::move(folded));
    }
    for (const auto& rule : rules.Tags)
    {
        if (rule.Tag.empty() || rule.Tag.contains('\0') || rule.Tag.starts_with('.') || rule.Tag.ends_with('.') ||
            rule.Tag.contains(".."))
        {
            return std::unexpected(Error(AssetIssueCategory::kInvalidField, key, rule.Tag, "Cook 标签规则无效"));
        }
    }
    return prepared;
}

struct MountedOwner
{
    const AssetMount* Mount{};
    const AssetOwnerPolicy* Policy{};
};

[[nodiscard]] MountedOwner FindOwner(const CookSelection& selection, const FileRecord& source)
{
    const auto mount = std::ranges::find(selection.Mounts, source.MountPrefix, &AssetMount::VirtualPrefix);
    if (mount == selection.Mounts.end())
    {
        return {};
    }
    const auto owner = std::ranges::find_if(selection.Domains.Owners, [&](const AssetOwnerPolicy& policy)
                                            { return policy.Owner.Id == mount->Owner; });
    return {.Mount = &*mount, .Policy = owner == selection.Domains.Owners.end() ? nullptr : &*owner};
}

[[nodiscard]] const FileRecord* FindFile(const RegistrySnapshot& snapshot, std::string_view key)
{
    const auto files = snapshot.FindFile(key);
    return files.size() == 1U ? files.front() : nullptr;
}

[[nodiscard]] std::optional<AssetIssue> BlockingSourceIssue(const RegistrySource& source)
{
    for (const auto& issue : source.Analysis.Issues)
    {
        // 授权失败的资源引用按合成后的位置检查。被覆盖的引用仍可供全项目 CI 报告。
        const bool authoredProductReference =
            source.Analysis.Scene && std::ranges::any_of(source.Analysis.References,
                                                         [&](const ReferenceSite& site)
                                                         {
                                                             return site.TargetKind == ReferenceTargetKind::kProduct &&
                                                                    site.Key == issue.Key &&
                                                                    site.Location == issue.Location;
                                                         });
        if (!authoredProductReference || issue.Category == AssetIssueCategory::kDependencyCycle)
        {
            return issue;
        }
    }
    return {};
}

[[nodiscard]] std::vector<GraphEdge> ChainTo(const EdgePaths& paths, const GraphNode& node)
{
    std::vector<GraphEdge> result;
    for (const auto* edge = paths.at(node); edge != nullptr; edge = paths.at(edge->From))
    {
        result.push_back(*edge);
    }
    std::ranges::reverse(result);
    return result;
}

[[nodiscard]] std::expected<std::vector<FileRecord>, CookError> CollectInputs(const RegistrySnapshot& snapshot,
                                                                              ProductId product)
{
    std::map<std::string, FileRecord, std::less<>> files;
    EdgePaths paths{{product, nullptr}};
    std::vector<GraphNode> pending{product};
    for (std::size_t index{}; index < pending.size(); ++index)
    {
        const auto node = pending.at(index);
        const auto* sourceNode = std::get_if<SourceNode>(&node);
        const RegistrySource* source{};
        if (sourceNode != nullptr)
        {
            const auto sources = snapshot.FindSource(sourceNode->Id);
            if (sources.size() != 1U)
            {
                auto error = Error(AssetIssueCategory::kUnresolvedReference, {}, {},
                                   "Cook 构建输入缺少唯一来源 " + FormatAssetId(sourceNode->Id));
                error.Chain = ChainTo(paths, node);
                return std::unexpected(std::move(error));
            }
            source = sources.front();
            if (auto issue = BlockingSourceIssue(*source))
            {
                return std::unexpected(Failure(std::move(*issue), ChainTo(paths, node)));
            }
        }
        for (const auto& edge : snapshot.Dependencies(node, GraphRelation::kBuild))
        {
            const auto* fileNode = std::get_if<FileNode>(&edge.To);
            if (fileNode == nullptr)
            {
                if (paths.emplace(edge.To, &edge).second)
                {
                    pending.push_back(edge.To);
                }
                continue;
            }
            const auto* file = FindFile(snapshot, fileNode->Key);
            if (source != nullptr)
            {
                const auto& auxiliary = source->Analysis.AuxiliaryInputs;
                const auto match = std::ranges::find_if(
                    auxiliary, [&](const AuxiliaryInput& input)
                    { return input.File.Key == fileNode->Key && input.Location == edge.Location.Pointer; });
                if (match != auxiliary.end())
                {
                    file = &match->File;
                }
            }
            if (file == nullptr)
            {
                auto error = Error(AssetIssueCategory::kUnreadable, fileNode->Key, edge.Location.Pointer,
                                   "Cook 构建输入缺少文件记录");
                error.Chain = ChainTo(paths, node);
                error.Chain.push_back(edge);
                return std::unexpected(std::move(error));
            }
            // 同一文件可能经多个独立作者路径读取，保留不同访问路径用于复核。
            files.try_emplace(file->AccessKey.empty() ? file->Key : file->AccessKey, *file);
        }
    }
    std::vector<FileRecord> inputs;
    inputs.reserve(files.size());
    for (auto& [key, file] : files)
    {
        inputs.push_back(std::move(file));
    }
    return inputs;
}

[[nodiscard]] CookError ReferenceError(const RegistrySnapshot& snapshot, const GraphEdge& edge, ProductId target)
{
    if (const auto* author = snapshot.FindSourceAt(edge.Location.Key))
    {
        const auto& issues = author->Analysis.Issues;
        const auto issue = std::ranges::find(issues, edge.Location.Pointer, &AssetIssue::Location);
        if (issue != issues.end())
        {
            return Failure(*issue);
        }
    }
    auto error = Error(AssetIssueCategory::kUnresolvedReference, edge.Location.Key, edge.Location.Pointer,
                       "Cook 有效引用无法解析");
    error.Issue.RelatedIdentity = target;
    return error;
}

[[nodiscard]] std::expected<std::vector<PlannedInitialMapping>, CookError>
SelectInitialMappings(const RegistrySnapshot& snapshot, const CookSelection& selection)
{
    const auto edges = snapshot.Dependencies(ProjectPolicyNode{.Key = std::string(selection.ProjectPolicyKey)},
                                             GraphRelation::kReference);
    std::vector<const GraphEdge*> policyOrder;
    policyOrder.reserve(edges.size());
    for (const auto& edge : edges)
    {
        if (edge.Kind == GraphEdgeKind::kInitialMapping)
        {
            policyOrder.push_back(&edge);
        }
    }
    // Registry 的位置使用十进制数组下标。先按长度排序，使 /10/id 排在 /9/id 之后。
    std::ranges::sort(policyOrder, {}, [](const GraphEdge* edge)
                      { return std::pair{edge->Location.Pointer.size(), std::string_view(edge->Location.Pointer)}; });
    std::set<ProductId> seen;
    std::vector<PlannedInitialMapping> mappings;
    mappings.reserve(policyOrder.size());
    for (const auto* edge : policyOrder)
    {
        const auto mapping = std::get<ProductId>(edge->To);
        if (!seen.insert(mapping).second)
        {
            return std::unexpected(Error(AssetIssueCategory::kDuplicateIdentity, edge->Location.Key,
                                         edge->Location.Pointer, "Cook 初始映射身份重复"));
        }
        const auto products = snapshot.FindProduct(mapping);
        if (products.size() != 1U || products.front().Declaration->Kind != AssetKind::kInputMapping)
        {
            auto error = Error(AssetIssueCategory::kUnresolvedReference, edge->Location.Key, edge->Location.Pointer,
                               "Cook 初始映射缺失或类型有误");
            error.Issue.RelatedIdentity = mapping;
            return std::unexpected(std::move(error));
        }
        const auto priority = products.front().Source->Analysis.InitialMappingPriority;
        if (!priority)
        {
            return std::unexpected(Error(AssetIssueCategory::kInvalidField, edge->Location.Key, edge->Location.Pointer,
                                         "Cook 初始映射缺少扫描时的项目优先级"));
        }
        mappings.push_back({.Id = mapping, .Priority = *priority});
    }
    if (!selection.InitialMappings.empty() && !std::ranges::equal(selection.InitialMappings, mappings))
    {
        return std::unexpected(Error(AssetIssueCategory::kInvalidField, selection.ProjectPolicyKey,
                                     "/input/initialMappings", "Cook 初始映射的身份、顺序或优先级与本轮扫描不符"));
    }
    return mappings;
}

[[nodiscard]] std::expected<std::set<ProductId>, CookError> SelectRoots(const RegistrySnapshot& snapshot,
                                                                        const CookSelection& selection,
                                                                        const PreparedRules& include,
                                                                        const PreparedRules& exclude)
{
    std::set<ProductId> roots(selection.Roots.begin(), selection.Roots.end());
    roots.insert(selection.DefaultResources.begin(), selection.DefaultResources.end());

    for (const auto plugin : include.Rules.Plugins)
    {
        const auto owner = std::ranges::find_if(
            selection.Domains.Owners, [&](const AssetOwnerPolicy& policy)
            { return policy.Enabled && IsPlugin(policy.Owner.Domain) && policy.Owner.Id == plugin; });
        if (owner == selection.Domains.Owners.end())
        {
            return std::unexpected(Error(AssetIssueCategory::kInvalidDomain, selection.ProjectPolicyKey, plugin,
                                         "AlwaysCook 的 Plugin ID 未启用或不存在"));
        }
    }

    for (const auto* source : snapshot.FindSources())
    {
        const auto& analysis = source->Analysis;
        const auto* file = FindFile(snapshot, analysis.Key);
        const auto owner = file == nullptr ? MountedOwner{} : FindOwner(selection, *file);
        if (owner.Policy == nullptr)
        {
            return std::unexpected(
                Error(AssetIssueCategory::kInvalidDomain, analysis.Key, {}, "无法判断 Cook 成员的挂载归属"));
        }
        if (!owner.Policy->Enabled || !IsRuntime(owner.Mount->Scope) || analysis.Kind == AssetKind::kPrefab ||
            analysis.Kind == AssetKind::kImportPreset)
        {
            continue;
        }
        const bool all = selection.Coverage == CookCoverage::kAll || selection.Mode == CookMode::kProjectCI;
        const bool included =
            include.Matches(analysis, owner.Policy->Owner) || (all && !exclude.Matches(analysis, owner.Policy->Owner));
        if (source->Status != AssetStatus::kValid && analysis.Products.empty())
        {
            const bool unknownTag =
                !include.Rules.Tags.empty() &&
                (!analysis.Id.IsValid() || std::ranges::any_of(analysis.Issues, [](const AssetIssue& issue)
                                                               { return issue.Location.starts_with("/tags"); }));
            if (included || unknownTag)
            {
                return std::unexpected(Failure(analysis.Issues.front()));
            }
        }
        if (included)
        {
            for (const auto& product : analysis.Products)
            {
                roots.insert(product.Id);
            }
        }
    }
    return roots;
}

[[nodiscard]] std::expected<PlannedProduct, CookError> SelectProduct(const RegistrySnapshot& snapshot,
                                                                     const CookSelection& selection,
                                                                     const PreparedRules& exclude, ProductId id)
{
    const auto products = snapshot.FindProduct(id);
    if (products.size() != 1U)
    {
        const auto sources = snapshot.FindSource(id.Asset);
        if (sources.size() == 1U && !sources.front()->Analysis.Issues.empty())
        {
            return std::unexpected(Failure(sources.front()->Analysis.Issues.front()));
        }
        auto error = Error(AssetIssueCategory::kUnresolvedReference, selection.ProjectPolicyKey, {},
                           "Cook 根或依赖缺少唯一产品");
        error.Issue.RelatedIdentity = id;
        return std::unexpected(std::move(error));
    }
    const auto& [source, declaration] = products.front();
    const auto* file = FindFile(snapshot, source->Analysis.Key);
    const auto owner = file == nullptr ? MountedOwner{} : FindOwner(selection, *file);
    if (owner.Policy == nullptr || !owner.Policy->Enabled || !IsRuntime(owner.Mount->Scope))
    {
        return std::unexpected(Error(AssetIssueCategory::kInvalidDomain, source->Analysis.Key, {},
                                     "Cook 产品不属于已启用的 Runtime 挂载"));
    }
    if (exclude.Matches(source->Analysis, owner.Policy->Owner))
    {
        auto error = Error(AssetIssueCategory::kForbiddenReference, source->Analysis.Key, "/cook/exclude",
                           "Cook 所需产品与 Exclude 规则冲突");
        error.Issue.RelatedIdentity = id;
        return std::unexpected(std::move(error));
    }
    auto inputs = CollectInputs(snapshot, id);
    if (!inputs)
    {
        return std::unexpected(std::move(inputs.error()));
    }
    std::vector<std::string> projectInputs;
    for (const auto& input : *inputs)
    {
        const auto inputOwner = FindOwner(selection, input);
        if (inputOwner.Policy == nullptr || inputOwner.Policy->Owner.Domain == AssetDomain::kProject ||
            inputOwner.Policy->Owner.Domain == AssetDomain::kProjectPlugin)
        {
            projectInputs.push_back(input.Key);
        }
    }
    return PlannedProduct{
        .Id = id,
        .Kind = declaration->Kind,
        .Owner = Own(owner.Policy->Owner),
        .Source = source,
        .References = {},
        .Inputs = std::move(*inputs),
        .ProjectInputs = std::move(projectInputs),
    };
}

struct ManagedFiles
{
    std::map<std::string, std::string, std::less<>> ByKey;
    std::map<std::array<std::uint64_t, 3>, std::string> ByIdentity;

    void Add(const FileRecord& file, std::string_view usedBy)
    {
        ByKey.try_emplace(file.Key, usedBy);
        if (!file.AccessKey.empty())
        {
            ByKey.try_emplace(file.AccessKey, usedBy);
        }
        if (file.PhysicalIdentity)
        {
            ByIdentity.try_emplace(*file.PhysicalIdentity, usedBy);
        }
    }

    [[nodiscard]] const std::string* Find(const FileRecord& candidate) const
    {
        if (const auto found = ByKey.find(candidate.Key); found != ByKey.end())
        {
            return &found->second;
        }
        if (candidate.PhysicalIdentity)
        {
            const auto found = ByIdentity.find(*candidate.PhysicalIdentity);
            if (found != ByIdentity.end())
            {
                return &found->second;
            }
        }
        return nullptr;
    }
};

[[nodiscard]] std::expected<void, CookError> SelectRaw(CookPlan& plan, const CookSelection& selection)
{
    const auto& snapshot = *plan.Snapshot;
    ManagedFiles managed;
    for (const auto* source : snapshot.FindSources())
    {
        const auto& key = source->Analysis.Key;
        if (const auto* file = FindFile(snapshot, key))
        {
            managed.Add(*file, key);
            if (const auto* sidecar = FindFile(snapshot, file->PairedKey))
            {
                managed.Add(*sidecar, key);
            }
        }
        for (const auto& input : source->Analysis.AuxiliaryInputs)
        {
            managed.Add(input.File, key + "#" + input.Location);
        }
    }

    std::map<std::string, FileRecord, std::less<>> members;
    for (const auto& candidate : selection.RawCandidates)
    {
        const auto& [file, rule] = candidate;
        auto& decision = plan.RawDecisions[file.Key];
        if (!rule.empty())
        {
            decision.RuleLocation = rule;
        }
        const auto* usedBy = managed.Find(file);
        if (usedBy != nullptr || !snapshot.FindFile(file.Key).empty() || file.Key.ends_with(".meta"))
        {
            const auto& location = usedBy == nullptr ? file.Key : *usedBy;
            if (!rule.empty())
            {
                auto conflict = Error(AssetIssueCategory::kForbiddenReference, file.Key, rule,
                                      "原样交付规则与受管输入冲突，输入位置 " + location);
                conflict.AdditionalIssues.push_back(Error(AssetIssueCategory::kForbiddenReference, file.Key, location,
                                                          "受管输入与原样交付规则冲突，规则位置 " + rule)
                                                        .Issue);
                return std::unexpected(std::move(conflict));
            }
            decision.Exclusion = "managed-input";
            decision.RelatedLocation = location;
            continue;
        }
        if (selection.Mode == CookMode::kShipping && rule.empty())
        {
            if (decision.RuleLocation.empty())
            {
                decision.Exclusion = "missing-explicit-rule";
            }
            continue;
        }
        const auto owner = FindOwner(selection, file);
        if (owner.Policy == nullptr || !Within(file.Key, file.MountPrefix))
        {
            return std::unexpected(
                Error(AssetIssueCategory::kInvalidDomain, file.Key, rule, "无法判断原样交付候选的挂载归属"));
        }
        if (!owner.Policy->Enabled || !IsRuntime(owner.Mount->Scope))
        {
            if (!rule.empty())
            {
                return std::unexpected(Error(AssetIssueCategory::kForbiddenReference, file.Key, rule,
                                             "原样交付规则要求已启用的 Runtime 挂载"));
            }
            decision.Exclusion = "inactive-runtime-mount";
            continue;
        }
        decision.Exclusion.clear();
        decision.RelatedLocation.clear();
        const auto [entry, inserted] = members.try_emplace(file.Key, file);
        if (!inserted && entry->second != file)
        {
            auto conflict = Error(AssetIssueCategory::kPathCollision, file.Key, AssetPathUtf8(file.OriginalPath),
                                  "原样交付候选具有重复的虚拟路径");
            conflict.AdditionalIssues.push_back(Error(AssetIssueCategory::kPathCollision, entry->second.Key,
                                                      AssetPathUtf8(entry->second.OriginalPath),
                                                      "原样交付候选具有重复的虚拟路径")
                                                    .Issue);
            return std::unexpected(std::move(conflict));
        }
        plan.RawOwners.try_emplace(file.Key, Own(owner.Policy->Owner));
    }
    plan.RawMembers.reserve(members.size());
    for (auto& [key, file] : members)
    {
        plan.RawMembers.push_back(std::move(file));
    }
    return {};
}
} // namespace

std::expected<CookPlan, CookError> PlanCook(const RefreshResult& scan, const CookSelection& selection)
{
    if (!scan.GlobalIssues.empty())
    {
        return std::unexpected(
            Failure(scan.GlobalIssues.front(), {}, {scan.GlobalIssues.begin() + 1, scan.GlobalIssues.end()}));
    }
    if (!scan.Snapshot || scan.Stale || !scan.Snapshot->ReferencesChecked())
    {
        return std::unexpected(Error(AssetIssueCategory::kInputChanged, selection.ProjectPolicyKey, {},
                                     "Cook 需要完整、新鲜且已判权的 Registry 快照"));
    }
    if (selection.Mode == CookMode::kShipping && selection.Coverage == CookCoverage::kAll)
    {
        return std::unexpected(
            Error(AssetIssueCategory::kInvalidField, selection.ProjectPolicyKey, "/cook", "Shipping 必须按闭包裁剪"));
    }
    if (selection.Mode == CookMode::kProjectCI && !scan.LocalIssues.empty())
    {
        return std::unexpected(
            Failure(scan.LocalIssues.front(), {}, {scan.LocalIssues.begin() + 1, scan.LocalIssues.end()}));
    }
    const auto include = Prepare(selection.AlwaysCook, selection.ProjectPolicyKey);
    const auto exclude = Prepare(selection.Exclude, selection.ProjectPolicyKey);
    if (!include)
    {
        return std::unexpected(include.error());
    }
    if (!exclude)
    {
        return std::unexpected(exclude.error());
    }
    const auto& snapshot = *scan.Snapshot;
    auto roots = SelectRoots(snapshot, selection, *include, *exclude);
    if (!roots)
    {
        return std::unexpected(roots.error());
    }

    auto mappings = SelectInitialMappings(snapshot, selection);
    if (!mappings)
    {
        return std::unexpected(std::move(mappings.error()));
    }
    for (const auto& mapping : *mappings)
    {
        roots->insert(mapping.Id);
    }

    CookPlan plan{
        .Snapshot = scan.Snapshot,
        .Products = {},
        .InitialMappings = std::move(*mappings),
        .RawMembers = {},
        .Diagnostics = scan.LocalIssues,
        .RawOwners = {},
        .ProjectOwner = std::nullopt,
        .RawDecisions = {},
        .Mode = selection.Mode,
    };
    EdgePaths paths;
    std::vector<ProductId> pending(roots->begin(), roots->end());
    for (const auto root : pending)
    {
        paths.emplace(root, nullptr);
    }
    for (std::size_t index{}; index < pending.size(); ++index)
    {
        const auto id = pending.at(index);
        auto product = SelectProduct(snapshot, selection, *exclude, id);
        if (!product)
        {
            auto& error = product.error();
            auto chain = ChainTo(paths, id);
            chain.append_range(error.Chain);
            error.Chain = std::move(chain);
            return std::unexpected(std::move(error));
        }
        auto references = snapshot.AuthorizedCookReferences(id);
        for (const auto& edge : snapshot.EffectiveReferences(id))
        {
            const auto* target = std::get_if<ProductId>(&edge.To);
            if (target == nullptr || references.empty() || references.front().Edge != edge)
            {
                auto error = target == nullptr ? Error(AssetIssueCategory::kInvalidDocument, edge.Location.Key,
                                                       edge.Location.Pointer, "Cook 有效边缺少产品身份")
                                               : ReferenceError(snapshot, edge, *target);
                error.Chain = ChainTo(paths, id);
                error.Chain.push_back(edge);
                return std::unexpected(std::move(error));
            }
            if (edge.Policy.Location == ReferenceLocation::kLocal && paths.emplace(*target, &edge).second)
            {
                pending.push_back(*target);
            }
            product->References.push_back(references.front());
            references = references.subspan(1);
        }

        plan.Products.push_back(std::move(*product));
    }
    std::ranges::sort(plan.Products, {},
                      [](const PlannedProduct& product) { return std::tie(product.Owner, product.Id); });
    if (auto raw = SelectRaw(plan, selection); !raw)
    {
        return std::unexpected(std::move(raw.error()));
    }
    for (const auto& policy : selection.Domains.Owners)
    {
        if (policy.Owner.Domain == AssetDomain::kProject)
        {
            plan.ProjectOwner = Own(policy.Owner);
            break;
        }
    }
    return plan;
}
std::expected<std::vector<std::string>, CookError>
MatchingCookRules(const CookSelection& selection, const FileRecord& file, const SourceAnalysis& source)
{
    const auto owner = FindOwner(selection, file);
    if (owner.Policy == nullptr)
    {
        return std::unexpected(Error(AssetIssueCategory::kInvalidDomain, file.Key, {}, "找不到来源 Owner"));
    }
    std::vector<std::string> matches;
    for (const bool include : {true, false})
    {
        const auto& rules = include ? selection.AlwaysCook : selection.Exclude;
        const auto prepared = Prepare(rules, selection.ProjectPolicyKey);
        if (!prepared)
        {
            return std::unexpected(prepared.error());
        }
        const std::string prefix = include ? "/cook/alwaysCook" : "/cook/exclude";
        const auto check = [&](const PreparedRules& rule, const std::string& location, std::size_t index)
        {
            if (rule.Matches(source, owner.Policy->Owner))
            {
                matches.push_back(location + "/" + std::to_string(index));
            }
        };
        for (std::size_t i = 0; i < prepared->Directories.size(); ++i)
        {
            check({.Directories = {prepared->Directories.at(i)}, .Rules = {}}, prefix + "Directories", i);
        }
        for (std::size_t i = 0; i < rules.Tags.size(); ++i)
        {
            check({.Directories = {}, .Rules = {.Directories = {}, .Tags = rules.Tags.subspan(i, 1), .Plugins = {}}},
                  prefix + "Tags", i);
        }
        for (std::size_t i = 0; i < rules.Plugins.size(); ++i)
        {
            check({.Directories = {}, .Rules = {.Directories = {}, .Tags = {}, .Plugins = rules.Plugins.subspan(i, 1)}},
                  include ? "/cook/plugins" : "/cook/excludePlugins", i);
        }
    }
    return matches;
}
} // namespace pg::asset_tools
