#include "BuiltinCook.h"

#include "BuiltinBuilder.h"
#include "BuiltinRecipes.h"
#include "CookCandidate.h"
#include "ForgeCook.h"
#include "MappingIdentity.h"

#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetCookSession.h>
#include <AssetFileSystem.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <InputMapping.h>
#include <SceneContentIdentity.h>
#include <SceneIssueFormat.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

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

#ifdef __APPLE__
#include <CoreFoundation/CFString.h>
#include <memory>
#include <sys/mount.h>
#include <unistd.h>
#endif

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using namespace asset_tools;
using ddc::ErrorStage;
using CookClock = std::chrono::steady_clock;

[[nodiscard]] std::optional<std::uint64_t> PeakProcessResidentBytes()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) == 0)
    {
        return std::nullopt;
    }
    return counters.PeakWorkingSetSize;
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
    {
        return std::nullopt;
    }
#ifdef __APPLE__
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    constexpr std::uint64_t kBytesPerKiB = 1024;
    return static_cast<std::uint64_t>(usage.ru_maxrss) * kBytesPerKiB;
#endif
#endif
}

[[nodiscard]] std::optional<std::uint64_t> AnalysisDatabaseBytes(const AssetCacheOptions& cache)
{
    if (cache.Access == AssetCacheAccess::kDisabled)
    {
        return 0;
    }
    std::error_code error;
    const auto bytes = fs::file_size(cache.Directory / "index.cbor", error);
    if (error)
    {
        return std::nullopt;
    }
    return bytes;
}

[[nodiscard]] std::unexpected<ddc::Error> Fail(ErrorStage stage, std::string key, std::string reason,
                                               const fs::path& path = {})
{
    return std::unexpected(
        ddc::Error{.Stage = stage, .Path = path, .Key = std::move(key), .Reason = std::move(reason)});
}

[[nodiscard]] std::unexpected<ddc::Error> Fail(ErrorStage stage, const AssetIssue& issue)
{
    return Fail(stage, issue.Key, issue.Location.empty() ? issue.Reason : issue.Location + " " + issue.Reason);
}

[[nodiscard]] std::unexpected<ddc::Error> Fail(const CookError& failure)
{
    auto error = Fail(ErrorStage::kValidate, failure.Issue);
    for (const auto& edge : failure.Chain)
    {
        error.error().Reason += "\n  " + edge.Location.Key + " " + edge.Location.Pointer;
        if (!edge.Location.Field.Object.Placements.empty())
        {
            error.error().Reason += " " + scene::detail::FormatPlacements(edge.Location.Field.Object.Placements) +
                                    scene::detail::WriteId(edge.Location.Field.Object.Node);
        }
    }
    for (const auto& issue : failure.AdditionalIssues)
    {
        error.error().Reason += "\n  " + issue.Key + " " + issue.Location + " " + issue.Reason;
    }
    return error;
}

#ifdef __APPLE__
} // namespace

bool detail::EqualMacVolumeName(const fs::path& first, const fs::path& second, std::string_view volumeType,
                                bool caseSensitive)
{
    // APFS 和 HFS 按规范等价匹配文件名。SMB 和 NFS 只标识协议，无法据此排除规范等价的别名。
    const bool compareCanonicalEquivalence =
        volumeType == "apfs" || volumeType == "hfs" || volumeType == "smbfs" || volumeType == "nfs";
    if (first == second || (caseSensitive && !compareCanonicalEquivalence))
    {
        return first == second;
    }
    const auto makeString = [](const fs::path& name)
    {
        const auto release = [](CFStringRef value) { CFRelease(value); };
        return std::unique_ptr<std::remove_pointer_t<CFStringRef>, decltype(release)>{
            CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingUTF8), release};
    };
    const auto lhs = makeString(first);
    const auto rhs = makeString(second);
    CFStringCompareFlags flags{};
    if (compareCanonicalEquivalence)
    {
        flags |= kCFCompareNonliteral;
    }
    if (!caseSensitive)
    {
        flags |= kCFCompareCaseInsensitive;
    }
    return lhs && rhs && CFStringCompare(lhs.get(), rhs.get(), flags) == kCFCompareEqualTo;
}

namespace
{
[[nodiscard]] bool WithinMac(fs::path child, fs::path root)
{
    auto depth = std::ranges::distance(child) - std::ranges::distance(root);
    if (depth < 0)
    {
        return false;
    }
    for (; depth > 0; --depth)
    {
        child = child.parent_path();
    }
    std::vector<std::pair<fs::path, fs::path>> missing;
    for (;;)
    {
        std::error_code error;
        if (fs::equivalent(child, root, error))
        {
            // 已有前缀按文件身份比较，未存在的名称按其所在卷的规则比较。
            struct statfs volume{};
            const auto volumeType =
                ::statfs(root.c_str(), &volume) == 0 ? std::string_view(volume.f_fstypename) : std::string_view{};
            const bool caseSensitive = ::pathconf(root.c_str(), _PC_CASE_SENSITIVE) == 1;
            return std::ranges::all_of(
                missing, [&](const auto& names)
                { return detail::EqualMacVolumeName(names.first, names.second, volumeType, caseSensitive); });
        }
        if (fs::exists(child, error) || error || fs::exists(root, error) || error || !child.has_filename() ||
            !root.has_filename())
        {
            return false;
        }
        missing.emplace_back(child.filename(), root.filename());
        child = child.parent_path();
        root = root.parent_path();
    }
}
#endif

[[nodiscard]] bool Within(const fs::path& child, const fs::path& root)
{
#ifdef _WIN32
    // Windows 的常见文件系统以不区分大小写的方式解析路径组件。
    return std::ranges::mismatch(child, root, [](const auto& lhs, const auto& rhs)
                                 { return FoldAssetPath(lhs) == FoldAssetPath(rhs); })
               .in2 == root.end();
#elif defined(__APPLE__)
    return WithinMac(child, root);
#else
    return std::ranges::mismatch(child, root).in2 == root.end();
#endif
}

[[nodiscard]] ddc::Result<fs::path> CheckWriteRoots(const BuiltinCookRequest& request)
{
    const auto resolve = [](const fs::path& path) -> ddc::Result<fs::path>
    {
        std::error_code error;
        const auto absolute = fs::absolute(path, error);
        if (error)
        {
            return Fail(ErrorStage::kResolveDomain, {}, "无法定位 Cook 路径", path);
        }
        auto result = fs::weakly_canonical(absolute, error);
        if (path.empty() || error || !result.is_absolute())
        {
            return Fail(ErrorStage::kResolveDomain, {}, "无法规范化 Cook 路径", path);
        }
        if (!result.has_filename() && result.has_relative_path())
        {
            result = result.parent_path();
        }
        return result;
    };
    std::vector paths{request.BuildRoot / "DerivedDataCache", request.Destination, request.Scan.Cache.Directory};
    if (!request.ScratchRoot.empty())
    {
        paths.push_back(request.ScratchRoot);
    }
    std::vector<fs::path> roots;
    roots.reserve(paths.size());
    const auto overlaps = [](const fs::path& first, const fs::path& second)
    { return Within(first, second) || Within(second, first); };
    for (const auto& path : paths)
    {
        auto root = resolve(path);
        if (!root)
        {
            return std::unexpected(std::move(root.error()));
        }
        if (std::ranges::any_of(roots, [&](const auto& other) { return overlaps(*root, other); }))
        {
            return Fail(ErrorStage::kResolveDomain, {}, "Cook 的缓存、部署、分析存储和暂存根必须独立", path);
        }
        roots.push_back(std::move(*root));
    }
    for (const auto& mount : request.Scan.Mounts)
    {
        const auto author = resolve(mount.PhysicalRoot);
        if (!author)
        {
            return std::unexpected(author.error());
        }
        for (const auto& root : roots)
        {
            if (overlaps(root, *author))
            {
                return Fail(ErrorStage::kResolveDomain, mount.VirtualPrefix, "Cook 可写目录与作者挂载根重叠", root);
            }
        }
    }
    if (request.ScratchRoot.empty())
    {
        return fs::path{};
    }
    const auto build = resolve(request.BuildRoot);
    if (!build)
    {
        return std::unexpected(build.error());
    }
    auto& scratch = roots.back();
    if (!Within(scratch, *build) || Within(*build, scratch))
    {
        return Fail(ErrorStage::kResolveDomain, {}, "Cook 暂存根必须是 BuildRoot 的子目录", request.ScratchRoot);
    }
    return std::move(scratch);
}

[[nodiscard]] bool IsForge(const BuildTask& task)
{
    return task.Kind == BuildTaskKind::kMesh || task.Kind == BuildTaskKind::kTexture;
}

[[nodiscard]] ddc::Result<std::vector<std::size_t>> BuildOrder(std::span<const BuildTask> tasks)
{
    std::map<ProductId, std::size_t> producers;
    for (const auto [index, task] : std::views::enumerate(tasks))
    {
        for (const auto& output : task.Outputs)
        {
            producers.emplace(output.Id, static_cast<std::size_t>(index));
        }
    }
    std::vector<std::size_t> pending(tasks.size());
    std::vector<std::vector<std::size_t>> consumers(tasks.size());
    std::set<std::pair<CookTaskId, std::size_t>> ready;
    for (std::size_t index{}; index < tasks.size(); ++index)
    {
        const auto& task = tasks.subspan(index, 1U).front();
        std::set<std::size_t> prerequisites;
        std::set<GraphNode> visited;
        std::vector<GraphNode> frontier;
        frontier.reserve(task.Outputs.size());
        for (const auto& output : task.Outputs)
        {
            frontier.emplace_back(output.Id);
        }
        for (std::size_t next{}; next < frontier.size(); ++next)
        {
            const auto node = frontier.at(next);
            if (!visited.insert(node).second)
            {
                continue;
            }
            for (const auto& edge : task.Registry()->Dependencies(node, GraphRelation::kBuild))
            {
                if (const auto* product = std::get_if<ProductId>(&edge.To))
                {
                    const auto producer = producers.find(*product);
                    if (producer != producers.end() && producer->second != index)
                    {
                        prerequisites.insert(producer->second);
                        continue;
                    }
                }
                frontier.push_back(edge.To);
            }
        }
        pending.at(index) = prerequisites.size();
        for (const auto producer : prerequisites)
        {
            consumers.at(producer).push_back(index);
        }
        if (prerequisites.empty())
        {
            ready.emplace(CookTaskId{.SourceKey = task.SourceKey, .Generator = task.Generator}, index);
        }
    }
    std::vector<std::size_t> order;
    order.reserve(tasks.size());
    while (!ready.empty())
    {
        const auto index = ready.extract(ready.begin()).value().second;
        order.push_back(index);
        for (const auto consumer : consumers.at(index))
        {
            if (--pending.at(consumer) == 0)
            {
                ready.emplace(CookTaskId{tasks.subspan(consumer, 1U).front().SourceKey,
                                         tasks.subspan(consumer, 1U).front().Generator},
                              consumer);
            }
        }
    }
    if (order.size() != tasks.size())
    {
        return Fail(ErrorStage::kMakeBuildKey, {}, "构建任务依赖有环");
    }
    return order;
}

[[nodiscard]] ddc::Result<ddc::Bytes> Encode(const BuildTask& task, const ForgeTools& forge)
{
    if (IsForge(task))
    {
        return RunForge(task, forge, forge.ValidationScratch);
    }
    const auto encoder = [&] -> asset_tools::Result<ddc::Bytes>
    {
        switch (task.Kind)
        {
        case BuildTaskKind::kScene:
            return EncodeSceneAsset(task);
        case BuildTaskKind::kMaterial:
            return EncodeMaterial(task);
        case BuildTaskKind::kInputMapping:
            return EncodeMapping(task);
        case BuildTaskKind::kInputIndex:
            return EncodeMappingIndex(task);
        case BuildTaskKind::kMesh:
        case BuildTaskKind::kTexture:
            return detail::RecipeError(task.SourceKey, "生成器类型不受支持");
        }
        return detail::RecipeError(task.SourceKey, "生成器类型不受支持");
    };
    auto bytes = encoder();
    if (!bytes)
    {
        return Fail(ErrorStage::kGenerate, bytes.error());
    }
    return std::move(*bytes);
}

[[nodiscard]] ddc::Result<ddc::Lease> BuildOne(const BuildTask& task, ddc::Cache& cache, const ForgeTools& forge,
                                               CookReport& report, const detail::GeneratedValueEdit& edit = {})
{
    if (task.Outputs.size() != 1U)
    {
        return Fail(ErrorStage::kGenerate, task.SourceKey, "首版内建生成器需要唯一的输出槽");
    }
    if (auto inputs = VerifyBuildInputs(task); !inputs)
    {
        return std::unexpected(std::move(inputs.error()));
    }
    auto request = DescribeTask(task);
    if (!request)
    {
        return std::unexpected(std::move(request.error()));
    }
    const CookTaskId id{.SourceKey = task.SourceKey, .Generator = task.Generator};
    report.TaskKeys.emplace(id, request->Key);
    auto recipe = std::move(request->Validate);
    request->Validate = [&](std::span<const ddc::Value> values) -> ddc::Result<void>
    {
        if (auto valid = recipe(values); !valid)
        {
            return valid;
        }
        const auto& bytes = values.front().Data;
        if (IsForge(task))
        {
            return ValidateForge(task, bytes, forge);
        }
        if (auto valid = ValidateRecipe(task, bytes); !valid)
        {
            return Fail(ErrorStage::kValidate, valid.error());
        }
        return {};
    };
    auto lease =
        cache.GetOrBuild(*request,
                         [&] -> ddc::Result<std::vector<ddc::Value>>
                         {
                             report.Encoded.insert(id);
                             const auto started = CookClock::now();
                             auto bytes = Encode(task, forge);
                             report.EncodingTime += CookClock::now() - started;
                             if (!bytes)
                             {
                                 return std::unexpected(std::move(bytes.error()));
                             }
                             std::vector<ddc::Value> values;
                             values.push_back({.Spec = request->ExpectedValues.front(), .Data = std::move(*bytes)});
                             if (edit)
                             {
                                 edit(id, values.front());
                             }
                             return values;
                         });
    if (!lease)
    {
        auto error = std::move(lease.error());
        error.Key = request->Key.ToHex();
        error.Reason = task.Generator + " " + task.SourceKey + " " + error.Reason;
        return std::unexpected(std::move(error));
    }
    auto& hashes = report.TaskChunks[id];
    for (const auto& value : lease->Values())
    {
        hashes.emplace(value.Spec.Name, ddc::HashBytes(value.Data));
    }
    return lease;
}

[[nodiscard]] ddc::Result<void> AddPolicyEvidence(std::span<const FileRecord> inputs,
                                                  std::vector<ddc::InputDigest>& evidence)
{
    for (const auto& input : inputs)
    {
        const auto bytes = ReadAssetInput(input);
        if (!bytes)
        {
            return Fail(ErrorStage::kValidate, bytes.error());
        }
        const auto key = std::string_view(input.Key);
        evidence.push_back({.Name = "Policy/" + std::string(key.starts_with('/') ? key.substr(1) : key),
                            .Hash = ddc::HashBytes(std::as_bytes(std::span(*bytes)))});
    }
    return {};
}

[[nodiscard]] ddc::Result<void> AddToolEvidence(std::string_view fingerprint, std::vector<ddc::InputDigest>& evidence)
{
    // LoadForgeTools 在算法版本后依次追加这三个原件的完整内容摘要。
    constexpr std::array<std::string_view, 3> kNames{"Tools/assetTool", "Tools/converter", "Tools/patch"};
    for (const auto name : kNames | std::views::reverse)
    {
        const auto delimiter = fingerprint.rfind('/');
        ddc::ContentHash hash;
        if (delimiter == std::string_view::npos || fingerprint.size() - delimiter - 1U != hash.Bytes.size() * 2U)
        {
            return Fail(ErrorStage::kValidate, std::string(name), "Forge 指纹缺少原件内容摘要");
        }
        auto hex = fingerprint.substr(delimiter + 1U);
        for (auto& byte : hash.Bytes)
        {
            const auto pair = hex.substr(0, 2);
            unsigned value{};
            const auto [end, error] = std::from_chars(pair.data(), pair.data() + pair.size(), value, 16);
            if (error != std::errc{} || end != pair.data() + pair.size())
            {
                return Fail(ErrorStage::kValidate, std::string(name), "Forge 原件内容摘要不是十六进制");
            }
            byte = static_cast<std::byte>(value);
            hex.remove_prefix(pair.size());
        }
        evidence.push_back({.Name = std::string(name), .Hash = hash});
        fingerprint = fingerprint.substr(0, delimiter);
    }
    return {};
}

[[nodiscard]] ddc::Result<std::optional<ddc::Bytes>>
BuildIndex(const CookPlan& plan, std::span<const BoundProduct> products, ddc::Cache& cache, const ForgeTools& forge,
           CookReport& report, CandidateInputs& evidence, const detail::GeneratedValueEdit& edit)
{
    std::vector<BoundProduct> mappings;
    for (const auto& product : products)
    {
        if (product.Kind == AssetKind::kInputMapping)
        {
            mappings.push_back(product);
        }
    }
    if (mappings.empty() && plan.InitialMappings.empty())
    {
        return std::nullopt;
    }
    std::vector<input::MappingActivation> initial;
    for (const auto& mapping : plan.InitialMappings)
    {
        const auto id = input::content::ParseMappingId(FormatAssetId(mapping.Id.Asset));
        if (!id || mapping.Id.SubId != 0)
        {
            return Fail(ErrorStage::kValidate, {}, "无效的初始输入映射");
        }
        initial.push_back({.Id = *id, .Priority = mapping.Priority});
    }
    const auto task = MakeIndexTask(mappings, initial);
    if (!task)
    {
        return Fail(ErrorStage::kMakeBuildKey, task.error());
    }
    auto lease = BuildOne(*task, cache, forge, report, edit);
    if (!lease)
    {
        return std::unexpected(std::move(lease.error()));
    }
    evidence.IndexKey = lease->Key();
    return lease->Values().front().Data;
}

[[nodiscard]] ddc::Result<ddc::Cache*> UseCache(const BuiltinCookRequest& request, bool shared,
                                                std::optional<ddc::Cache>& cache)
{
    if (!cache)
    {
        const auto domain = ddc::ResolveDomain({
            .Type = shared ? ddc::DomainType::kEngine : ddc::DomainType::kNativeProject,
            .BuildRoot = request.BuildRoot,
            .Checkout = shared ? request.EngineRoot : request.ProjectRoot,
        });
        if (!domain)
        {
            return std::unexpected(domain.error());
        }
        auto opened = ddc::OpenCache(*domain, request.Cache);
        if (!opened)
        {
            return std::unexpected(std::move(opened.error()));
        }
        cache.emplace(std::move(*opened));
    }
    return &*cache;
}

void ReadStats(const std::optional<ddc::Cache>& cache, CookReport& report,
               std::optional<std::uint64_t>& domainOccupiedBytes, std::optional<ddc::Error>& inventoryFailure)
{
    if (!cache)
    {
        return;
    }
    auto inventory = cache->Statistics();
    const auto stats = inventory ? *inventory : cache->Counters();
    report.TaskHits += stats.TaskHits;
    report.CasBytesWritten += stats.NewObjectBytes;
    report.CasBytesReused += stats.ReusedObjectBytes;
    report.CacheDegradations += stats.Degradations;
    if (!inventory)
    {
        ++report.CacheDegradations;
        report.UniqueObjects.reset();
        domainOccupiedBytes.reset();
        inventoryFailure = std::move(inventory.error());
        return;
    }
    if (report.UniqueObjects)
    {
        *report.UniqueObjects += stats.UniqueObjects;
    }
    domainOccupiedBytes = stats.OccupiedBytes;
}

[[nodiscard]] ddc::Result<void> BindForge(const BuiltinCookRequest& request, ForgeTools& forge)
{
    if (request.Forge.Fingerprint.empty() || request.Forge.AssetTool.empty() || request.Forge.Converter.empty() ||
        request.Forge.Patch.empty())
    {
        return Fail(ErrorStage::kMakeBuildKey, {}, "所选网格或纹理需要已加载的 Forge 工具");
    }
    const auto actual = LoadForgeTools(request.Forge.AssetTool, request.Forge.Converter, request.Forge.Patch);
    if (!actual)
    {
        return std::unexpected(actual.error());
    }
    if (actual->Fingerprint != request.Forge.Fingerprint)
    {
        return Fail(ErrorStage::kValidate, {}, "Forge 工具原件与加载的指纹不一致");
    }
    forge = request.Forge;
    forge.AssetTool = actual->AssetTool;
    forge.Converter = actual->Converter;
    forge.Patch = actual->Patch;
    return {};
}

[[nodiscard]] ddc::Result<void> CaptureForgeInputs(ForgeTools& forge, std::span<const ddc::InputDigest> evidence,
                                                   std::vector<FileRecord>& inputs)
{
    const std::array tools{
        std::pair{"assetTool", &forge.AssetTool},
        std::pair{"converter", &forge.Converter},
        std::pair{"patch", &forge.Patch},
    };
    for (const auto& [role, tool] : tools)
    {
        const auto key = std::string{"Tools/"} + role;
        std::error_code error;
        auto path = fs::canonical(*tool, error);
        if (error)
        {
            return Fail(ErrorStage::kValidate, key, error.message(), *tool);
        }
        const auto root = asset_tools::detail::OpenRoot(path.parent_path());
        if (!root)
        {
            return Fail(ErrorStage::kValidate, key, root.error().message(), path);
        }
        const FileRecord parent{
            .MountPrefix = "/StageTools",
            .Root = path.parent_path(),
            .RootIdentity = (*root)->Identity,
        };
        auto file = ReadAssetInput(parent, path.filename());
        if (!file)
        {
            return Fail(ErrorStage::kValidate, file.error());
        }
        constexpr std::uint64_t kMaxToolBytes = std::uint64_t{2} * 1024U * 1024U * 1024U;
        const auto bytes = ReadAssetInput(*file, kMaxToolBytes);
        if (!bytes)
        {
            return Fail(ErrorStage::kValidate, bytes.error());
        }
        const auto expected = std::ranges::find(evidence, key, &ddc::InputDigest::Name);
        if (expected == evidence.end() || ddc::HashBytes(std::as_bytes(std::span(*bytes))) != expected->Hash)
        {
            return Fail(ErrorStage::kValidate, key, "记录的 Forge 原件与本轮指纹不一致", path);
        }
        file->Key = "/Stage" + key;
        inputs.push_back(std::move(*file));
        *tool = std::move(path);
    }
    return {};
}

[[nodiscard]] std::string MemberName(const CookOwner& owner, std::string_view path)
{
    return std::to_string(std::to_underlying(owner.Domain)) + "/" + owner.Id + "/" + std::string(path);
}
} // namespace

bool detail::IsBuiltinCookTarget(std::string_view target)
{
    constexpr std::array<std::string_view, 5> kTargets{"Windows", "Linux", "macOS", "Android", "iOS"};
    return std::ranges::find(kTargets, target) != kTargets.end();
}

namespace
{
enum class CookHandoff : std::uint8_t
{
    kCandidate,
    kStage,
};

[[nodiscard]] ddc::Result<CookReport> CookWithStageView(const BuiltinCookRequest& request, const StageSink& accept,
                                                        const detail::GeneratedValueEdit& edit, CookHandoff handoff)
{
    const auto started = CookClock::now();
    if (edit && request.Cache.Mode != ddc::CacheMode::kDisabled)
    {
        return Fail(ErrorStage::kGenerate, {}, "注入生成值要求禁用 DDC");
    }
    if (!accept || !detail::IsBuiltinCookTarget(request.Settings.Target) || request.BuildRoot.empty() ||
        request.EngineRoot.empty() || request.ProjectRoot.empty() ||
        request.Settings.Target != request.Scan.Analysis.Target)
    {
        return Fail(ErrorStage::kResolveDomain, {}, "Cook 需要接收方、有效工作区及一致的目标");
    }
    const auto scratchRoot = CheckWriteRoots(request);
    if (!scratchRoot)
    {
        return std::unexpected(scratchRoot.error());
    }
    auto session = BeginCook(request.Scan, request.Destination, request.Publication);
    if (!session)
    {
        return Fail(ErrorStage::kValidate, session.error());
    }
    const auto& scratch = scratchRoot->empty() ? session->Destination() : *scratchRoot;
    const auto refreshed = session->Refresh();
    const auto plan = session->Plan(refreshed, request.Selection);
    if (!plan)
    {
        return Fail(plan.error());
    }

    const bool needsForge =
        std::ranges::any_of(plan->Products, [](const PlannedProduct& product)
                            { return product.Kind == AssetKind::kMesh || product.Kind == AssetKind::kTexture; });
    ForgeTools forge;
    ForgeStatistics localForgeStats;
    const ForgeStatistics startStats =
        request.Forge.Statistics == nullptr ? ForgeStatistics{} : *request.Forge.Statistics;
    auto settings = request.Settings;
    std::vector<ddc::InputDigest> additional;
    auto inputs = request.PolicyInputs;
    std::vector<FileRecord> stageInputs;
    if (auto recorded = AddPolicyEvidence(request.PolicyInputs, additional); !recorded)
    {
        return std::unexpected(std::move(recorded.error()));
    }
    if (needsForge)
    {
        if (auto loaded = BindForge(request, forge); !loaded)
        {
            return std::unexpected(std::move(loaded.error()));
        }
        forge.ValidationScratch = scratch;
        forge.Statistics = request.Forge.Statistics == nullptr ? &localForgeStats : request.Forge.Statistics;
        settings.MeshFingerprint = forge.Fingerprint;
        settings.TextureFingerprint = forge.Fingerprint;
        if (auto recorded = AddToolEvidence(forge.Fingerprint, additional); !recorded)
        {
            return std::unexpected(std::move(recorded.error()));
        }
        if (handoff == CookHandoff::kStage)
        {
            stageInputs.assign_range(inputs);
            if (auto captured = CaptureForgeInputs(forge, additional, stageInputs); !captured)
            {
                return std::unexpected(std::move(captured.error()));
            }
            inputs = stageInputs;
        }
    }
    const auto tasks = PlanTasks(*plan, settings);
    if (!tasks)
    {
        return Fail(ErrorStage::kMakeBuildKey, tasks.error());
    }
    const auto order = BuildOrder(*tasks);
    if (!order)
    {
        return std::unexpected(order.error());
    }

    CookReport report{
        .ScanStatistics = refreshed.Statistics,
        .ScanCosts = refreshed.Costs,
        .AnalysisCache = refreshed.Cache,
        .AnalysisDatabaseBytes = AnalysisDatabaseBytes(request.Scan.Cache),
    };
    std::vector<BoundProduct> products;
    std::optional<ddc::Cache> engine;
    std::optional<ddc::Cache> project;
    for (const auto index : *order)
    {
        const auto& task = tasks->at(index);
        const auto cache = UseCache(request, task.SharedEngine, task.SharedEngine ? engine : project);
        if (!cache)
        {
            return std::unexpected(cache.error());
        }
        const auto lease = BuildOne(task, **cache, forge, report, edit);
        if (!lease)
        {
            return std::unexpected(lease.error());
        }
        auto bound = BindProducts(task, *lease);
        if (!bound)
        {
            return std::unexpected(std::move(bound.error()));
        }
        products.append_range(*bound | std::views::as_rvalue);
    }
    CandidateInputs evidence{.Additional = additional};
    std::optional<ddc::Bytes> inputIndex;
    if (std::ranges::any_of(products,
                            [](const BoundProduct& product) { return product.Kind == AssetKind::kInputMapping; }))
    {
        const auto cache = UseCache(request, false, project);
        if (!cache)
        {
            return std::unexpected(cache.error());
        }
        auto index = BuildIndex(*plan, products, **cache, forge, report, evidence, edit);
        if (!index)
        {
            return std::unexpected(std::move(index.error()));
        }
        inputIndex = std::move(*index);
    }
    ReadStats(engine, report, report.EngineDomainOccupiedBytes, report.EngineInventoryFailure);
    ReadStats(project, report, report.ProjectDomainOccupiedBytes, report.ProjectInventoryFailure);
    if (forge.Statistics != nullptr)
    {
        report.ConverterStarts = forge.Statistics->ConverterStarts - startStats.ConverterStarts;
        report.Validations = forge.Statistics->Validations - startStats.Validations;
    }

    auto candidate = Materialize(*plan, products, inputIndex, scratch, evidence);
    if (!candidate)
    {
        return std::unexpected(std::move(candidate.error()));
    }
    if (auto verified = session->Revalidate(*plan, inputs); !verified)
    {
        return Fail(ErrorStage::kValidate, verified.error());
    }
    for (const auto& task : *tasks)
    {
        if (auto verified = VerifyBuildInputs(task); !verified)
        {
            return std::unexpected(std::move(verified.error()));
        }
    }
    if (needsForge)
    {
        const auto actual = LoadForgeTools(forge.AssetTool, forge.Converter, forge.Patch);
        if (!actual)
        {
            return std::unexpected(actual.error());
        }
        if (actual->Fingerprint != forge.Fingerprint)
        {
            return Fail(ErrorStage::kValidate, {}, "Cook 期间 Forge 工具原件发生变化");
        }
    }
    report.Products = candidate->Members();
    report.ContentHash = candidate->ContentHash();
    report.InputManifestHash = candidate->InputManifestHash();
    for (const auto& [owner, members] : report.Products)
    {
        for (const auto& member : members)
        {
            report.ChunkHashes.emplace(MemberName(owner, member.Path), member.Hash);
            report.CandidateMemberBytes += member.Length;
        }
    }
    if (auto verified = candidate->Verify(); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    if (auto accepted = accept(StageView{
            .Session = *session,
            .Plan = *plan,
            .Candidate = *candidate,
            .Products = products,
            .PolicyInputs = inputs,
            .Mounts = request.Scan.Mounts,
            .RawCandidates = request.Selection.RawCandidates,
        });
        !accepted)
    {
        return std::unexpected(std::move(accepted.error()));
    }
    if (request.RetainCandidate)
    {
        candidate->Release();
    }
    report.PeakProcessResidentBytes = PeakProcessResidentBytes();
    report.TotalTime = CookClock::now() - started;
    return report;
}
} // namespace

ddc::Result<CookReport> CookBuiltin(const BuiltinCookRequest& request, const CandidateSink& accept)
{
    return detail::CookBuiltinWithGeneratedValueEdit(request, accept, {});
}

ddc::Result<CookReport> detail::CookBuiltinWithGeneratedValueEdit(const BuiltinCookRequest& request,
                                                                  const CandidateSink& accept,
                                                                  const GeneratedValueEdit& edit)
{
    const StageSink adapter =
        accept ? StageSink{[&](const StageView& view) { return accept(view.Candidate); }} : StageSink{};
    return CookWithStageView(request, adapter, edit, CookHandoff::kCandidate);
}

ddc::Result<CookReport> CookForStage(const BuiltinCookRequest& request, const StageSink& accept)
{
    if (request.ScratchRoot.empty())
    {
        return Fail(ErrorStage::kResolveDomain, {}, "Stage 需要独立的 Cook 暂存根");
    }
    auto stageRequest = request;
    stageRequest.RetainCandidate = false;
    return CookWithStageView(stageRequest, accept, {}, CookHandoff::kStage);
}

std::optional<CookDifference> FirstCookDifference(const CookReport& before, const CookReport& after)
{
    const auto mismatch = [](const auto& lhs, const auto& rhs)
    {
        for (const auto& [id, key] : lhs.TaskKeys)
        {
            const auto other = rhs.TaskKeys.find(id);
            if (other == rhs.TaskKeys.end() || key != other->second)
            {
                return std::optional<CookDifference>{{id, key, {}}};
            }
            const auto& left = lhs.TaskChunks.at(id);
            const auto& right = rhs.TaskChunks.at(id);
            for (const auto& [name, hash] : left)
            {
                const auto found = right.find(name);
                if (found == right.end() || found->second != hash)
                {
                    return std::optional<CookDifference>{{id, key, name}};
                }
            }
        }
        return std::optional<CookDifference>{};
    };
    if (auto difference = mismatch(before, after))
    {
        return difference;
    }
    return mismatch(after, before);
}
} // namespace pg::build
