#pragma once

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetScan.h>
#include <SceneContentTypes.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace pg::asset_tools
{
namespace detail
{
struct RegistryRefreshAccess;
struct RegistryCacheTestAccess;
class GraphSet;
class AssetDatabase;
} // namespace detail

enum class AssetCacheAccess : std::uint8_t
{
    kDisabled,
    kReadOnly,
    kBuildToolWrite,
};

struct AssetCacheOptions
{
    // 由宿主提供隔离在作者挂载根外的 AssetDatabase 目录。
    std::filesystem::path Directory;
    AssetCacheAccess Access{AssetCacheAccess::kDisabled};
    // 宿主额外交付的导入器或分析器规则版本。
    std::uint64_t ParserRevision{};
};

struct ScanRequest
{
    std::span<const AssetMount> Mounts;
    // 项目默认设置、初始映射及目标由宿主提供。Files 和 Presets 由 Registry 填充。
    AnalysisContext Analysis;
    AssetCacheOptions Cache{};
};

enum class AssetStatus : std::uint8_t
{
    kValid,
    kInvalid,
    kConflict,
};

struct RegistrySource
{
    SourceAnalysis Analysis;
    AssetStatus Status{};
};

struct RegistryProduct
{
    const RegistrySource* Source{};
    const ProductDeclaration* Declaration{};
};

struct SourceFilter
{
    std::optional<AssetKind> Kind;
    // 对规范键的末段做子串匹配。
    std::string_view Name;
    std::optional<AssetStatus> Status;
    std::string_view Tag;
    bool IncludeChildTags{true};
};

struct RegistryReference
{
    const RegistrySource* Source{};
    const ReferenceSite* Site{};
};

struct RegistryInputUse
{
    const RegistrySource* Source{};
    const AuxiliaryInput* Input{};
};

enum class GraphRelation : std::uint8_t
{
    kReference,
    kBuild,
    kLoad,
    kOwnership,
};

struct FileNode
{
    std::string Key;
    auto operator<=>(const FileNode&) const = default;
};

struct SourceNode
{
    AssetId Id;
    auto operator<=>(const SourceNode&) const = default;
};

struct ProjectPolicyNode
{
    std::string Key;
    auto operator<=>(const ProjectPolicyNode&) const = default;
};

struct BuildTaskNode
{
    ProductId Product;
    auto operator<=>(const BuildTaskNode&) const = default;
};

using GraphNode = std::variant<FileNode, SourceNode, ProjectPolicyNode, ProductId, BuildTaskNode>;

enum class GraphEdgeKind : std::uint8_t
{
    kReference,
    kPrefabPlacement,
    kScenePlacement,
    kInitialMapping,
    kReadInput,
    kBuildPrerequisite,
    kLoadWait,
    kStrongOwnership,
    kWeakObservation,
    kProductDeclaration,
};

enum class GraphResolution : std::uint8_t
{
    kUnchecked,
    kRejected,
    kMounted,
    kExternal,
};

struct GraphLocation
{
    std::string Key;
    std::string Pointer;
    scene::FieldKey Field;
    auto operator<=>(const GraphLocation&) const = default;
};

struct GraphEdge
{
    GraphNode From;
    GraphNode To;
    GraphEdgeKind Kind{};
    GraphLocation Location;
    AssetReferencePolicy Policy{};
    GraphResolution Resolution{};

    bool operator==(const GraphEdge&) const = default;
};

struct CookOwner
{
    AssetDomain Domain{};
    std::string Id;

    auto operator<=>(const CookOwner&) const = default;
};

struct CookProvider
{
    CookOwner Owner;
    std::string Id;
    std::string DeclarationKey;
    std::uint64_t Digest{};
    bool Required{};
    bool operator==(const CookProvider&) const = default;
};

struct PlannedReference
{
    GraphEdge Edge;
    AssetKind Kind{};
    std::optional<CookProvider> Provider;
    bool operator==(const PlannedReference&) const = default;
};

struct GraphImpact
{
    GraphNode Node;
    // 从被查询节点沿反向边到达 Node 的最短路径。每条边保留原方向。
    std::vector<GraphEdge> Path;
};

class RegistrySnapshot
{
public:
    RegistrySnapshot(const RegistrySnapshot&) = delete;
    RegistrySnapshot& operator=(const RegistrySnapshot&) = delete;
    RegistrySnapshot(RegistrySnapshot&&) = delete;
    RegistrySnapshot& operator=(RegistrySnapshot&&) = delete;
    ~RegistrySnapshot();

    // 所有借用均在持有本快照期间有效。重复身份保留全部声明，
    // 产品的可用性仍须检查归属源的状态。
    [[nodiscard]] std::span<const FileRecord* const> FindFile(std::string_view key) const;
    [[nodiscard]] std::span<const FileRecord> ObservedFiles() const { return Files; }
    // 包括没有资产记录的挂载成员，供交付边界复核本次扫描的完整集合。
    [[nodiscard]] std::span<const ScanMember> ObservedMembers() const { return Members; }
    [[nodiscard]] const RegistrySource* FindSourceAt(std::string_view key) const;
    [[nodiscard]] std::span<const RegistrySource* const> FindSource(AssetId id) const;
    [[nodiscard]] std::span<const RegistryProduct> FindProduct(ProductId id) const;
    [[nodiscard]] std::vector<const RegistrySource*> FindSources(const SourceFilter& filter = {}) const;
    [[nodiscard]] std::span<const RegistryReference> FindSourceReferencers(AssetId id) const;
    [[nodiscard]] std::span<const RegistryReference> FindProductReferencers(ProductId id) const;
    [[nodiscard]] std::span<const RegistryInputUse> FindFileUsers(std::string_view key) const;
    [[nodiscard]] std::span<const GraphEdge> Dependencies(const GraphNode& node, GraphRelation relation) const;
    [[nodiscard]] std::span<const GraphEdge> Referencers(const GraphNode& node, GraphRelation relation) const;
    [[nodiscard]] std::vector<GraphImpact> Impact(const GraphNode& node, GraphRelation relation) const;
    // 合成后的 Runtime 产品位置，包含 Soft 及待修复的目标。逐位置读取 Resolution。
    [[nodiscard]] std::span<const GraphEdge> EffectiveReferences(ProductId id) const;
    [[nodiscard]] std::span<const PlannedReference> AuthorizedCookReferences(ProductId id) const;
    [[nodiscard]] bool MatchesCookReferences(ProductId id, std::span<const PlannedReference> references) const;
    // 权限检查已运行，检查结果仍须结合诊断与源状态。
    [[nodiscard]] bool ReferencesChecked() const { return CheckedReferences; }
    [[nodiscard]] std::string_view AnalysisTarget() const { return Target; }

private:
    friend class AssetRegistry;
    friend class CookSession;
    RegistrySnapshot();

    void BuildIndexes();
    void CheckSourceIdentities();
    void IndexProducts();

    std::vector<FileRecord> Files;
    std::vector<ScanMember> Members;
    std::string Target;
    std::vector<RegistrySource> Sources;
    std::map<std::string_view, std::vector<const FileRecord*>, std::less<>> FilesByKey;
    std::map<AssetId, std::vector<const RegistrySource*>> SourcesById;
    std::map<ProductId, std::vector<RegistryProduct>> ProductsById;
    std::map<AssetId, std::vector<RegistryReference>> SourceReferencers;
    std::map<ProductId, std::vector<RegistryReference>> ProductReferencers;
    std::map<ProductId, std::vector<PlannedReference>> CookReferences;
    std::map<std::string_view, std::vector<RegistryInputUse>, std::less<>> FileUsers;
    std::unique_ptr<const detail::GraphSet> Graphs;
    bool CheckedReferences{};
};

struct RegistryStatistics
{
    // 枚举得到的文件数。按需输入由快照的文件及反查表提供。
    std::size_t FileCount{};
    std::size_t SourceCount{};
    std::size_t ProductCount{};
    std::size_t IssueCount{};
};

enum class AssetCacheRead : std::uint8_t
{
    kDisabled,
    kMissing,
    kReady,
    kUnreadable,
    kTooLarge,
    kMalformed,
    kVersionMismatch,
    kContextMismatch,
    kDigestMismatch,
    kInvalidRecord,
};

enum class AssetCacheWrite : std::uint8_t
{
    kDisabled,
    kReadOnly,
    kSkipped,
    kWritten,
    kUnchanged,
    kBusy,
    kFailed,
};

struct AssetCacheReport
{
    AssetCacheRead Read{};
    AssetCacheWrite Write{};
    std::string WriteReason;
    // 只统计实际省去来源解析的记录。目标权限与图仍从当前输入校验。
    std::vector<std::string> HitKeys;
};

struct RegistryScanCosts
{
    // 完成枚举并形成文件记录的摘要总字节数。解析和按需输入的复核读计入分析耗时。
    std::uint64_t EnumeratedDigestBytes{};
    std::chrono::nanoseconds Enumeration{};
    std::chrono::nanoseconds Analysis{};
    std::chrono::nanoseconds Graph{};
    std::chrono::nanoseconds CacheRead{};
    std::chrono::nanoseconds CacheWrite{};
};

struct RefreshResult
{
    std::shared_ptr<const RegistrySnapshot> Snapshot;
    bool Stale{};
    std::vector<AssetIssue> Issues;
    RegistryStatistics Statistics;
    // 全局冲突或集合错误影响整个项目。局部问题的 Key 保留来源供闭包决策。
    std::vector<AssetIssue> GlobalIssues;
    std::vector<AssetIssue> LocalIssues;
    AssetCacheReport Cache{};
    RegistryScanCosts Costs{};

    // 删除操作还须核对引用者及当前磁盘和编辑版本。
    [[nodiscard]] bool CanCheckDeletion() const { return Snapshot && !Stale && Issues.empty(); }
};

class AssetRegistry
{
public:
    // 同一 Registry 的 Refresh 由宿主串行调用。快照可以独立跨线程读取。
    [[nodiscard]] RefreshResult Refresh(const ScanRequest& request);

private:
    friend struct detail::RegistryRefreshAccess;
    friend struct detail::RegistryCacheTestAccess;
    friend class CookSession;
    [[nodiscard]] RefreshResult RefreshWithDatabase(const ScanRequest& request, detail::AssetDatabase* database);
    [[nodiscard]] RefreshResult RefreshWithCacheObserver(const ScanRequest& request,
                                                         const std::function<void()>* beforeReplace);
    [[nodiscard]] RefreshResult RefreshScanned(ScanResult scan, const AnalysisContext& context,
                                               std::span<const AssetMount> mounts = {},
                                               detail::AssetDatabase* database = nullptr);

    std::shared_ptr<const RegistrySnapshot> Current;
};
} // namespace pg::asset_tools
