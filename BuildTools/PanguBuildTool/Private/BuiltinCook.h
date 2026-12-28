#pragma once

#include "BuiltinBuilder.h"
#include "CookCandidate.h"
#include "ForgeCook.h"

#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetCookSession.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>

namespace pg::asset_tools
{
class CookSession;
}

namespace pg::build
{
struct BuiltinCookRequest
{
    asset_tools::ScanRequest Scan;
    asset_tools::CookSelection Selection;
    asset_tools::BuildSettings Settings;
    ForgeTools Forge;
    ddc::CacheOptions Cache;
    std::filesystem::path EngineRoot;
    std::filesystem::path ProjectRoot;
    std::filesystem::path BuildRoot;
    std::filesystem::path Destination;
    // 非空时使用 BuildRoot 内独立的暂存根。传统 Cook 可以留空。
    std::filesystem::path ScratchRoot;
    std::span<const asset_tools::FileRecord> PolicyInputs;
    bool RetainCandidate{};
    asset_tools::PublicationIdentity Publication;
};

struct CookTaskId
{
    std::string SourceKey;
    std::string Generator;
    auto operator<=>(const CookTaskId&) const = default;
};

struct CookReport
{
    std::map<CookTaskId, ddc::BuildKey> TaskKeys;
    std::map<CookTaskId, std::map<std::string, ddc::ContentHash>> TaskChunks;
    Candidate::MemberTable Products;
    std::map<std::string, ddc::ContentHash> ChunkHashes;
    std::set<CookTaskId> Encoded;
    ddc::ContentHash ContentHash;
    ddc::ContentHash InputManifestHash;
    asset_tools::RegistryStatistics ScanStatistics;
    asset_tools::RegistryScanCosts ScanCosts;
    asset_tools::AssetCacheReport AnalysisCache;
    std::optional<std::uint64_t> AnalysisDatabaseBytes;
    // 宿主进程的驻留内存高水位，包含本轮以前的工作，排除子进程。
    std::optional<std::uint64_t> PeakProcessResidentBytes;
    std::uint64_t TaskHits{};
    // 使用过的 DDC 域中各自去重的内容对象数之和。
    std::optional<std::uint64_t> UniqueObjects{0};
    std::uint64_t CasBytesWritten{};
    std::uint64_t CasBytesReused{};
    std::uint64_t CacheDegradations{};
    std::optional<std::uint64_t> EngineDomainOccupiedBytes{0};
    std::optional<std::uint64_t> ProjectDomainOccupiedBytes{0};
    std::optional<ddc::Error> EngineInventoryFailure;
    std::optional<ddc::Error> ProjectInventoryFailure;
    // 候选成员内容的字节总和，输入清单和元数据另行交付。
    std::uint64_t CandidateMemberBytes{};
    std::chrono::nanoseconds EncodingTime{};
    // 包含校验与接收方回调。
    std::chrono::nanoseconds TotalTime{};
    std::size_t ConverterStarts{};
    std::size_t Validations{};
};

struct CookDifference
{
    CookTaskId Task;
    ddc::BuildKey Key;
    std::string Value;
};

using CandidateSink = std::function<ddc::Result<void>(const Candidate&)>;

// 仅在同步接收回调期间有效。会话继续持有数据库锁与部署根锁。
struct StageView
{
    // 借用必需对象，禁止将视图保存到回调以外。
    // NOLINTBEGIN(cppcoreguidelines-avoid-const-or-ref-data-members)
    asset_tools::CookSession& Session;
    const asset_tools::CookPlan& Plan;
    const pg::build::Candidate& Candidate;
    // NOLINTEND(cppcoreguidelines-avoid-const-or-ref-data-members)
    std::span<const BoundProduct> Products;
    // 包含策略文件和活跃 Forge 的原件，借用期内继续参与复核。
    std::span<const asset_tools::FileRecord> PolicyInputs;
    std::span<const asset_tools::AssetMount> Mounts;
    std::span<const asset_tools::RawCookCandidate> RawCandidates;
};

using StageSink = std::function<ddc::Result<void>(const StageView&)>;

[[nodiscard]] ddc::Result<CookReport> CookBuiltin(const BuiltinCookRequest& request, const CandidateSink& accept);
[[nodiscard]] ddc::Result<CookReport> CookForStage(const BuiltinCookRequest& request, const StageSink& accept);
[[nodiscard]] std::optional<CookDifference> FirstCookDifference(const CookReport& before, const CookReport& after);

namespace detail
{
[[nodiscard]] bool IsBuiltinCookTarget(std::string_view target);

#ifdef __APPLE__
[[nodiscard]] bool EqualMacVolumeName(const std::filesystem::path& first, const std::filesystem::path& second,
                                      std::string_view volumeType, bool caseSensitive);
#endif

// 仅在禁用 DDC 时注入已生成的值，随后仍执行正式校验和候选交接。
using GeneratedValueEdit = std::function<void(const CookTaskId&, ddc::Value&)>;
[[nodiscard]] ddc::Result<CookReport> CookBuiltinWithGeneratedValueEdit(const BuiltinCookRequest& request,
                                                                        const CandidateSink& accept,
                                                                        const GeneratedValueEdit& edit);
} // namespace detail
} // namespace pg::build
