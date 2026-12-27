#include "AssetInspection.h"
#include "AssetRegistryFixture.h"
#include <AssetAnalysisTypes.h>
#include <AssetCookSession.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <InputMapping.h>
#include <SceneContentTypes.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <nlohmann/json.hpp>
#include <span>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <processthreadsapi.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace pg::asset_tools::detail
{
struct RegistryCacheTestAccess
{
    static RefreshResult Refresh(AssetRegistry& registry, const ScanRequest& request,
                                 const std::function<void()>& beforeReplace)
    {
        return registry.RefreshWithCacheObserver(request, &beforeReplace);
    }
};
} // namespace pg::asset_tools::detail

namespace
{
namespace fs = std::filesystem;
using namespace pg::asset_tools;
using Json = nlohmann::json;

Json Identify(ProductId product) { return {FormatAssetId(product.Asset), product.SubId}; }

Json Identify(const GraphNode& node)
{
    if (const auto* product = std::get_if<ProductId>(&node))
    {
        return Identify(*product);
    }
    if (const auto* task = std::get_if<BuildTaskNode>(&node))
    {
        return {"build", Identify(task->Product)};
    }
    if (const auto* file = std::get_if<FileNode>(&node))
    {
        return {"file", file->Key};
    }
    if (const auto* source = std::get_if<SourceNode>(&node))
    {
        return {"source", FormatAssetId(source->Id)};
    }
    return {"policy", std::get<ProjectPolicyNode>(node).Key};
}

Json Describe(const FileRecord& file)
{
    return {
        file.Key,
        file.Role,
        file.PairedKey,
        file.Length,
        file.Digest,
        file.OriginalPath.generic_string(),
        file.ResolvedPath.generic_string(),
        file.AccessKey,
    };
}

Json Describe(std::span<const GraphEdge> edges)
{
    auto output = Json::array();
    for (const auto& edge : edges)
    {
        output.push_back({
            Identify(edge.From),
            Identify(edge.To),
            edge.Kind,
            edge.Location.Key,
            edge.Location.Pointer,
            edge.Policy.Load,
            edge.Policy.Location,
            edge.Policy.Scope,
            edge.Resolution,
        });
    }
    return output;
}

Json Describe(std::span<const AssetIssue> issues)
{
    auto output = Json::array();
    for (const auto& issue : issues)
    {
        Json identity;
        if (const auto* product = std::get_if<ProductId>(&issue.RelatedIdentity); product != nullptr)
        {
            identity = Identify(*product);
        }
        else if (const auto* source = std::get_if<AssetId>(&issue.RelatedIdentity); source != nullptr)
        {
            identity = FormatAssetId(*source);
        }
        output.push_back({issue.Category, issue.Key, issue.Location, issue.Reason, std::move(identity)});
    }
    return output;
}

Json Canonical(const RegistrySnapshot& snapshot, std::span<const AssetIssue> issues)
{
    auto sources = Json::array();
    for (const auto* source : snapshot.FindSources())
    {
        const auto& analysis = source->Analysis;
        auto inputs = Json::array();
        for (const auto& input : analysis.AuxiliaryInputs)
        {
            inputs.push_back({Describe(input.File), input.Location});
        }
        auto products = Json::array();
        for (const auto& product : analysis.Products)
        {
            products.push_back({
                Identify(product.Id),
                product.Kind,
                product.SourceKey,
                Describe(snapshot.Dependencies(product.Id, GraphRelation::kReference)),
                Describe(snapshot.Dependencies(BuildTaskNode{.Product = product.Id}, GraphRelation::kBuild)),
                Describe(snapshot.Dependencies(product.Id, GraphRelation::kLoad)),
                Describe(snapshot.Dependencies(product.Id, GraphRelation::kOwnership)),
                Describe(snapshot.EffectiveReferences(product.Id)),
            });
        }
        auto files = Json::array();
        for (const auto* file : snapshot.FindFile(analysis.Key))
        {
            files.push_back(Describe(*file));
        }
        const auto& size = analysis.EffectiveSettings.MaxSize;
        const auto settings = size ? Json::array({size->Value, size->Layer, size->Key, size->Location}) : Json(nullptr);
        sources.push_back({
            analysis.Key,
            FormatAssetId(analysis.Id),
            analysis.Kind,
            analysis.Version,
            source->Status,
            analysis.Tags,
            analysis.Importer,
            settings,
            files,
            products,
            inputs,
            analysis.NextSubId,
            analysis.InitialMappingPriority,
            Describe(snapshot.Dependencies(SourceNode{.Id = analysis.Id}, GraphRelation::kReference)),
            Describe(analysis.Issues),
        });
    }
    constexpr std::array<std::string_view, 6> kFixtureFiles{
        "/Game/orphan.png.meta",     "/Game/readme.bin",     "/Game/models/wall-data.bin",
        "/Game/moved/wall-data.bin", "/Game/controls.input", "/Game/panel.prefab",
    };
    auto files = Json::array();
    for (const auto key : kFixtureFiles)
    {
        for (const auto* file : snapshot.FindFile(key))
        {
            files.push_back(Describe(*file));
        }
    }
    return {
        {"sources", sources},
        {"files", files},
        {"issues", Describe(issues)},
        {"checked", snapshot.ReferencesChecked()},
    };
}

bool AwaitReplacement(const fs::path& output)
{
    using namespace std::chrono_literals;
    auto signal = output;
    signal += ".staged";
    std::ofstream marker(signal);
    marker << "ready";
    marker.close();
    if (!marker)
    {
        return false;
    }
    auto release = output;
    release += ".resume";
    const auto deadline = std::chrono::steady_clock::now() + 20s;
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::error_code error;
        if (fs::exists(release, error))
        {
            return true;
        }
        std::this_thread::sleep_for(5ms);
    }
    return false;
}

[[nodiscard]] std::uint64_t PeakResidentBytes()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    const bool available = K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) != 0;
    return available ? counters.PeakWorkingSetSize : 0;
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
    {
        return 0;
    }
#ifdef __APPLE__
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    constexpr std::uint64_t kBytesPerKiB = 1024;
    return static_cast<std::uint64_t>(usage.ru_maxrss) * kBytesPerKiB;
#endif
#endif
}
} // namespace

#ifdef _WIN32
// Windows CRT 宽字符入口保留用例路径。
// NOLINTNEXTLINE(readability-identifier-naming,misc-use-internal-linkage)
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    if (argc != 6)
    {
        return 1;
    }
    const std::span arguments(argv, static_cast<std::size_t>(argc));
    const fs::path project = arguments.subspan<1>().front();
    const fs::path cache = arguments.subspan<2>().front();
    const fs::path output = arguments.subspan<3>().front();
    const fs::path mode = arguments.subspan<4>().front();
    const fs::path configuration = arguments.subspan<5>().front();
    auto access = AssetCacheAccess::kDisabled;
    if (mode == "write" || mode == "pause-write" || mode == "abandon-cook")
    {
        access = AssetCacheAccess::kBuildToolWrite;
    }
    else if (mode == "read")
    {
        access = AssetCacheAccess::kReadOnly;
    }
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = project, .Owner = "game"}};
    constexpr AssetOwner kProvider{.Domain = AssetDomain::kProjectPlugin, .Id = "provider"};
    const std::array owners{
        AssetOwnerPolicy{.Owner = {.Domain = AssetDomain::kProject, .Id = "game"}},
        AssetOwnerPolicy{.Owner = kProvider, .Enabled = false},
    };
    const std::array external{
        ExternalProductDeclaration{
            .Id = {.Asset = {.Low = 0x7000}},
            .Owner = kProvider,
            .ProviderPluginId = kProvider.Id,
            .Kind = configuration == "external-kind" ? AssetKind::kMesh : AssetKind::kTexture,
            .DeclarationKey = "/Release/materials.catalog",
            .Digest = configuration == "external-kind" ? 2U : 1U,
        },
    };
    const AssetDomainInputs domains{.Owners = owners, .TrustedExternalProducts = external};
    const std::array mappings{
        pg::input::MappingActivation{
            .Id = {.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}},
            .Priority = configuration == "mapping-priority" ? 20 : 10,
        },
    };
    const bool hasMapping = configuration == "mapping" || configuration == "mapping-priority";
    const pg::scene::FieldSchema emptySchema;
    AssetRegistry registry;
    const ScanRequest request{
        .Mounts = mounts,
        .Analysis =
            {
                .SceneSchema = configuration == "schema" ? &emptySchema : nullptr,
                .InitialMappings = hasMapping ? std::span{mappings} : std::span<const pg::input::MappingActivation>{},
                .Target = configuration == "target" ? "other" : "original",
                .Domains = &domains,
            },
        .Cache = {.Directory = cache, .Access = access, .ParserRevision = configuration == "parser" ? 1U : 0U},
    };
    if (mode == "abandon-cook")
    {
        auto session = BeginCook(request, output);
        if (!session || session->Refresh().Stale)
        {
            return 4;
        }
        // 模拟无栈展开的进程退出，内核仍须释放两个文件锁。
        std::_Exit(0);
    }
    bool synchronized = true;
    const std::function<void()> beforeReplace = [&] { synchronized = AwaitReplacement(output); };
    const auto result = [&]
    {
        if (configuration == "inspection")
        {
            const test::RegistryFixtureInputs inputs(project);
            return pg::build::InspectAssets(inputs.Request({.Directory = cache, .Access = access}));
        }
        return mode == "pause-write"
                   ? pg::asset_tools::detail::RegistryCacheTestAccess::Refresh(registry, request, beforeReplace)
                   : registry.Refresh(request);
    }();
    if (result.Stale || !result.Snapshot || !synchronized)
    {
        return 2;
    }
    // 在生成诊断输出前取得独立刷新进程的峰值常驻内存。
    const auto peakResidentBytes = PeakResidentBytes();
    std::error_code sizeError;
    const auto cacheBytes = fs::file_size(cache / "index.cbor", sizeError);
    std::ofstream stream(output, std::ios::binary);
    auto snapshot = Canonical(*result.Snapshot, result.Issues);
    snapshot.emplace("counts", Json::array({
                                   result.Statistics.FileCount,
                                   result.Statistics.SourceCount,
                                   result.Statistics.ProductCount,
                                   result.Statistics.IssueCount,
                               }));
    Json costs{
        {"digestBytes", result.Costs.EnumeratedDigestBytes}, {"enumerationNs", result.Costs.Enumeration.count()},
        {"analysisNs", result.Costs.Analysis.count()},       {"graphNs", result.Costs.Graph.count()},
        {"cacheReadNs", result.Costs.CacheRead.count()},     {"cacheWriteNs", result.Costs.CacheWrite.count()},
        {"cacheBytes", sizeError ? 0 : cacheBytes},          {"peakResidentBytes", peakResidentBytes},
    };
    stream << Json{
        {"snapshot", std::move(snapshot)},
        {"hits", result.Cache.HitKeys},
        {"read", result.Cache.Read},
        {"write", result.Cache.Write},
        {"writeReason", result.Cache.WriteReason},
        {"costs", std::move(costs)},
    };
    stream.close();
    return stream ? 0 : 3;
}
