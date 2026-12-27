#include "AssetAnalysis.h"
#include "AssetDatabase.h"
#include "AssetDomains.h"
#include "AssetGraphs.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace pg::asset_tools
{
namespace
{
using Clock = std::chrono::steady_clock;

template <typename Index, typename Key>
[[nodiscard]] std::span<const typename Index::mapped_type::value_type> FindMatches(const Index& index, const Key& key)
{
    const auto entry = index.find(key);
    return entry == index.end() ? std::span<const typename Index::mapped_type::value_type>{} : std::span{entry->second};
}

[[nodiscard]] bool IsSource(const FileRecord& file)
{
    return file.Role == FileRole::kNativeSource || file.Role == FileRole::kExternalSource;
}

[[nodiscard]] bool IsPreset(const FileRecord& file)
{
    return file.Role == FileRole::kNativeSource && file.Key.ends_with(".importpreset");
}

[[nodiscard]] std::vector<SourceAnalysis> AnalyzeSources(std::span<const FileRecord> files, AnalysisContext context,
                                                         detail::AssetDatabase* database,
                                                         const detail::CacheRead& cache, AssetCacheReport& report)
{
    context.Files = files;
    context.Presets = {};
    const auto analyze = [&](const FileRecord& file)
    {
        auto reused = database != nullptr ? database->Reuse(cache, file, context) : std::nullopt;
        if (reused)
        {
            report.HitKeys.push_back(file.Key);
        }
        auto analysis = reused ? std::move(*reused) : AnalyzeSource(file, context);
        if (database != nullptr)
        {
            database->Record(file, analysis, context);
        }
        return analysis;
    };
    std::vector<SourceAnalysis> presets;
    for (const auto& file : files)
    {
        if (IsPreset(file))
        {
            presets.push_back(analyze(file));
        }
    }
    context.Presets = presets;
    std::vector<SourceAnalysis> analyses;
    analyses.reserve(files.size());
    for (const auto& file : files)
    {
        if (IsSource(file) && !IsPreset(file))
        {
            analyses.push_back(analyze(file));
        }
    }
    for (auto& preset : presets)
    {
        analyses.push_back(std::move(preset));
    }
    std::ranges::sort(analyses, {}, &SourceAnalysis::Key);
    std::ranges::sort(report.HitKeys);
    ValidateAnalysisInputs(files, analyses);
    return analyses;
}

[[nodiscard]] bool MatchesTag(std::string_view tag, const SourceFilter& filter)
{
    return tag == filter.Tag ||
           (filter.IncludeChildTags && tag.starts_with(filter.Tag) && tag.substr(filter.Tag.size()).starts_with('.'));
}

[[nodiscard]] bool Matches(const RegistrySource& source, const SourceFilter& filter)
{
    const auto& analysis = source.Analysis;
    const std::string_view key = analysis.Key;
    const auto name = key.substr(key.find_last_of('/') + 1U);
    return (!filter.Kind || analysis.Kind == *filter.Kind) && name.contains(filter.Name) &&
           (!filter.Status || source.Status == *filter.Status) &&
           (filter.Tag.empty() ||
            std::ranges::any_of(analysis.Tags, [&](std::string_view tag) { return MatchesTag(tag, filter); }));
}

void SortIssues(std::vector<AssetIssue>& issues)
{
    std::ranges::sort(
        issues, {}, [](const AssetIssue& issue)
        { return std::tie(issue.Key, issue.Location, issue.Category, issue.RelatedIdentity, issue.Reason); });
    const auto duplicates = std::ranges::unique(issues);
    issues.erase(duplicates.begin(), duplicates.end());
}

[[nodiscard]] bool IsGlobalIssue(const AssetIssue& issue)
{
    return issue.Category == AssetIssueCategory::kDuplicateIdentity ||
           issue.Category == AssetIssueCategory::kPathCollision || issue.Category == AssetIssueCategory::kPhysicalAlias;
}

void MarkInvalid(RegistrySource& source)
{
    if (source.Status == AssetStatus::kValid)
    {
        source.Status = AssetStatus::kInvalid;
    }
}

[[nodiscard]] const ReferenceSite* UsedPreset(const SourceAnalysis& analysis)
{
    const auto preset = std::ranges::find(analysis.References, AssetKind::kImportPreset, &ReferenceSite::ExpectedKind);
    return preset != analysis.References.end() &&
                   std::ranges::contains(analysis.AuxiliaryInputs, "/preset", &AuxiliaryInput::Location)
               ? &*preset
               : nullptr;
}

void RejectPreset(RegistrySource& source, AssetIssue issue)
{
    auto& analysis = source.Analysis;
    analysis.Issues.push_back(std::move(issue));
    analysis.Products.clear();
    auto& size = analysis.EffectiveSettings.MaxSize;
    if (size && (size->Layer == SettingLayer::kPreset || size->Layer == SettingLayer::kPresetTarget))
    {
        size.reset();
    }
    MarkInvalid(source);
}
} // namespace

RegistrySnapshot::RegistrySnapshot() = default;
RegistrySnapshot::~RegistrySnapshot() = default;

RefreshResult AssetRegistry::Refresh(const ScanRequest& request) { return RefreshWithCacheObserver(request, nullptr); }

RefreshResult AssetRegistry::RefreshWithCacheObserver(const ScanRequest& request,
                                                      const std::function<void()>* beforeReplace)
{
    std::optional<detail::AssetDatabase> database;
    if (request.Cache.Access != AssetCacheAccess::kDisabled && !request.Cache.Directory.empty())
    {
        database.emplace(request, beforeReplace);
    }
    return RefreshWithDatabase(request, database ? &*database : nullptr);
}

RefreshResult AssetRegistry::RefreshWithDatabase(const ScanRequest& request, detail::AssetDatabase* database)
{
    if (database != nullptr)
    {
        database->BeginRefresh();
    }
    const auto enumerationStart = Clock::now();
    auto scan = ScanAssets(request.Mounts);
    const auto enumeration = Clock::now() - enumerationStart;
    auto result = RefreshScanned(std::move(scan), request.Analysis, request.Mounts, database);
    result.Costs.Enumeration = enumeration;
    return result;
}

RefreshResult AssetRegistry::RefreshScanned(ScanResult scan, const AnalysisContext& context,
                                            std::span<const AssetMount> mounts, detail::AssetDatabase* database)
{
    RefreshResult result{.Snapshot = Current, .Stale = true, .GlobalIssues = std::move(scan.Issues)};
    const auto store = [&](bool complete)
    {
        if (database != nullptr)
        {
            const auto start = Clock::now();
            auto written = database->StoreAnalysis(complete);
            result.Costs.CacheWrite = Clock::now() - start;
            result.Cache.Write = written.Status;
            result.Cache.WriteReason = std::move(written.Reason);
        }
    };
    result.Statistics.FileCount = scan.Files.size();
    for (const auto& file : scan.Files)
    {
        result.Costs.EnumeratedDigestBytes += file.Length;
    }
    if (!scan.Complete)
    {
        result.Issues = result.GlobalIssues;
        result.Statistics.IssueCount = result.Issues.size();
        store(false);
        return result;
    }

    detail::CacheRead cache;
    if (database != nullptr)
    {
        const auto start = Clock::now();
        cache = database->ReadAnalysis();
        result.Costs.CacheRead = Clock::now() - start;
        result.Cache.Read = cache.Status;
    }
    const auto analysisStart = Clock::now();
    auto analyses = AnalyzeSources(scan.Files, context, database, cache, result.Cache);
    const auto graphStart = Clock::now();
    result.Costs.Analysis = graphStart - analysisStart;
    auto next = std::shared_ptr<RegistrySnapshot>(new RegistrySnapshot());
    next->Target = context.Target;
    next->Files = std::move(scan.Files);
    next->Members = std::move(scan.Members);
    next->Sources.reserve(analyses.size());
    for (auto& analysis : analyses)
    {
        const auto status = analysis.Issues.empty() ? AssetStatus::kValid : AssetStatus::kInvalid;
        next->Sources.push_back({.Analysis = std::move(analysis), .Status = status});
    }
    next->CheckSourceIdentities();
    next->BuildIndexes();
    std::optional<detail::RegistryDomains> domains;
    if (context.Domains != nullptr)
    {
        domains.emplace(*next, mounts, *context.Domains, result.GlobalIssues);
        for (auto& source : next->Sources)
        {
            if (const auto* preset = UsedPreset(source.Analysis); preset != nullptr)
            {
                if (auto checked = domains->Resolve(source, *preset); !checked)
                {
                    RejectPreset(source, std::move(checked.error()));
                }
            }
        }
    }
    next->IndexProducts();
    auto issues = domains ? domains->Validate(next->Sources) : detail::SourceDomainIssues{};
    // 直接分析命中后仍复查当前图的全部引用者，包含因目标移除而失去解析的旧边。
    auto graphs =
        detail::BuildGraphs(detail::AnalyzeGraphInputs(next->Sources, context, domains ? &*domains : nullptr, issues));
    for (auto& issue : graphs.TakeIssues())
    {
        const auto source =
            std::ranges::lower_bound(next->Sources, issue.Key, {}, [](const RegistrySource& entry) -> std::string_view
                                     { return entry.Analysis.Key; });
        if (source != next->Sources.end() && source->Analysis.Key == issue.Key)
        {
            source->Analysis.Issues.push_back(std::move(issue));
            MarkInvalid(*source);
        }
        else
        {
            result.LocalIssues.push_back(std::move(issue));
        }
    }
    next->Graphs = std::make_unique<detail::GraphSet>(std::move(graphs));
    for (std::size_t index = 0; index < issues.size(); ++index)
    {
        auto& source = next->Sources.at(index);
        auto& found = issues.at(index);
        source.Analysis.Issues.insert(source.Analysis.Issues.end(), std::make_move_iterator(found.begin()),
                                      std::make_move_iterator(found.end()));
        if (!found.empty())
        {
            MarkInvalid(source);
        }
    }
    next->CheckedReferences = domains.has_value();
    if (domains)
    {
        for (const auto& [id, products] : next->ProductsById)
        {
            for (const auto& edge : next->EffectiveReferences(id))
            {
                if (auto reference = domains->DescribeCookReference(edge))
                {
                    next->CookReferences[id].push_back(std::move(*reference));
                }
            }
        }
    }
    result.Statistics.SourceCount = next->Sources.size();
    for (auto& source : next->Sources)
    {
        auto& analysis = source.Analysis;
        SortIssues(analysis.Issues);
        for (const auto& issue : analysis.Issues)
        {
            (IsGlobalIssue(issue) ? result.GlobalIssues : result.LocalIssues).push_back(issue);
        }
        result.Statistics.ProductCount += analysis.Products.size();
    }
    SortIssues(result.GlobalIssues);
    SortIssues(result.LocalIssues);
    result.Issues = result.GlobalIssues;
    result.Issues.append_range(result.LocalIssues);
    SortIssues(result.Issues);
    result.Statistics.IssueCount = result.Issues.size();
    result.Costs.Graph = Clock::now() - graphStart;
    if (std::ranges::contains(result.Issues, AssetIssueCategory::kInputChanged, &AssetIssue::Category))
    {
        store(false);
        return result;
    }

    store(true);
    // 只发布已定型的记录和借用索引。
    Current = std::move(next);
    result.Snapshot = Current;
    result.Stale = false;
    return result;
}

void RegistrySnapshot::CheckSourceIdentities()
{
    for (const auto& source : Sources)
    {
        if (source.Analysis.Id.IsValid())
        {
            SourcesById[source.Analysis.Id].push_back(&source);
        }
    }
    for (auto& source : Sources)
    {
        auto& analysis = source.Analysis;
        if (FindSource(analysis.Id).size() < 2U)
        {
            continue;
        }
        const auto sidecar = std::ranges::find_if(
            analysis.AuxiliaryInputs, [&](const AuxiliaryInput& input)
            { return input.File.Role == FileRole::kSidecar && input.File.PairedKey == analysis.Key; });
        analysis.Issues.push_back({
            .Category = AssetIssueCategory::kDuplicateIdentity,
            .Key = sidecar == analysis.AuxiliaryInputs.end() ? analysis.Key : sidecar->File.Key,
            .Location = "/asset",
            .RelatedIdentity = analysis.Id,
            .Reason = "多个源资产声明同一 ID",
        });
        source.Status = AssetStatus::kConflict;
    }
    for (auto& source : Sources)
    {
        const auto* preset = UsedPreset(source.Analysis);
        if (preset == nullptr)
        {
            continue;
        }
        // 跨来源校验可能让已取用的预设失效，保留引用点并撤销其派生结果。
        const auto target = FindSource(preset->Target.Asset);
        if (target.size() != 1U || target.front()->Status != AssetStatus::kValid)
        {
            RejectPreset(source, {
                                     .Category = AssetIssueCategory::kInvalidSettings,
                                     .Key = preset->Key,
                                     .Location = preset->Location,
                                     .RelatedIdentity = preset->Target.Asset,
                                     .Reason = "本轮导入预设无效或有歧义",
                                 });
        }
    }
}

void RegistrySnapshot::IndexProducts()
{
    for (const auto& source : Sources)
    {
        for (const auto& product : source.Analysis.Products)
        {
            ProductsById[product.Id].push_back({.Source = &source, .Declaration = &product});
        }
    }
}

void RegistrySnapshot::BuildIndexes()
{
    for (const auto& file : Files)
    {
        FilesByKey[file.Key].push_back(&file);
    }
    for (const auto& source : Sources)
    {
        for (const auto& site : source.Analysis.References)
        {
            const RegistryReference reference{.Source = &source, .Site = &site};
            if (site.TargetKind == ReferenceTargetKind::kSource)
            {
                SourceReferencers[site.Target.Asset].push_back(reference);
            }
            else
            {
                ProductReferencers[site.Target].push_back(reference);
            }
        }
        for (const auto& input : source.Analysis.AuxiliaryInputs)
        {
            auto& matches = FilesByKey[input.File.Key];
            const auto sameObservation = [&](const FileRecord* file)
            {
                if (input.File.PhysicalIdentity)
                {
                    return file->PhysicalIdentity == input.File.PhysicalIdentity && file->Length == input.File.Length &&
                           file->Digest == input.File.Digest;
                }
                return *file == input.File;
            };
            if (!std::ranges::any_of(matches, sameObservation))
            {
                matches.push_back(&input.File);
            }
            FileUsers[input.File.Key].push_back({.Source = &source, .Input = &input});
        }
    }
    const auto sortReferences = [](auto& index)
    {
        for (auto& [target, references] : index)
        {
            std::ranges::stable_sort(
                references, {}, [](const RegistryReference& reference)
                { return std::tie(reference.Source->Analysis.Key, reference.Site->Key, reference.Site->Location); });
        }
    };
    sortReferences(SourceReferencers);
    sortReferences(ProductReferencers);
    for (auto& [key, uses] : FileUsers)
    {
        std::ranges::stable_sort(uses, {}, [](const RegistryInputUse& use)
                                 { return std::tie(use.Source->Analysis.Key, use.Input->Location); });
    }
}

std::span<const FileRecord* const> RegistrySnapshot::FindFile(std::string_view key) const
{
    return FindMatches(FilesByKey, key);
}

const RegistrySource* RegistrySnapshot::FindSourceAt(std::string_view key) const
{
    const auto it = std::ranges::lower_bound(Sources, key, {}, [](const RegistrySource& source) -> std::string_view
                                             { return source.Analysis.Key; });
    return it != Sources.end() && it->Analysis.Key == key ? &*it : nullptr;
}

std::span<const RegistrySource* const> RegistrySnapshot::FindSource(AssetId id) const
{
    return FindMatches(SourcesById, id);
}

std::span<const RegistryProduct> RegistrySnapshot::FindProduct(ProductId id) const
{
    return FindMatches(ProductsById, id);
}

std::vector<const RegistrySource*> RegistrySnapshot::FindSources(const SourceFilter& filter) const
{
    std::vector<const RegistrySource*> results;
    for (const auto& source : Sources)
    {
        if (Matches(source, filter))
        {
            results.push_back(&source);
        }
    }
    return results;
}

std::span<const RegistryReference> RegistrySnapshot::FindSourceReferencers(AssetId id) const
{
    return FindMatches(SourceReferencers, id);
}

std::span<const RegistryReference> RegistrySnapshot::FindProductReferencers(ProductId id) const
{
    return FindMatches(ProductReferencers, id);
}

std::span<const RegistryInputUse> RegistrySnapshot::FindFileUsers(std::string_view key) const
{
    return FindMatches(FileUsers, key);
}

std::span<const GraphEdge> RegistrySnapshot::Dependencies(const GraphNode& node, GraphRelation relation) const
{
    return Graphs->Dependencies(node, relation);
}

std::span<const GraphEdge> RegistrySnapshot::Referencers(const GraphNode& node, GraphRelation relation) const
{
    return Graphs->Referencers(node, relation);
}

std::vector<GraphImpact> RegistrySnapshot::Impact(const GraphNode& node, GraphRelation relation) const
{
    return Graphs->Impact(node, relation);
}

std::span<const GraphEdge> RegistrySnapshot::EffectiveReferences(ProductId id) const
{
    return Graphs->EffectiveReferences(id);
}

std::span<const PlannedReference> RegistrySnapshot::AuthorizedCookReferences(ProductId id) const
{
    const auto found = CookReferences.find(id);
    return found == CookReferences.end() ? std::span<const PlannedReference>{} : std::span{found->second};
}

bool RegistrySnapshot::MatchesCookReferences(ProductId id, std::span<const PlannedReference> references) const
{
    const auto authorized = AuthorizedCookReferences(id);
    return CheckedReferences && authorized.size() == EffectiveReferences(id).size() &&
           std::ranges::equal(authorized, references);
}
} // namespace pg::asset_tools
