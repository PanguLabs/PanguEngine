#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace pg::scene
{
template <typename Tag>
struct PersistentId
{
    std::uint64_t High{};
    std::uint64_t Low{};

    [[nodiscard]] constexpr bool IsValid() const noexcept { return High != 0 || Low != 0; }
    auto operator<=>(const PersistentId&) const = default;
};

using AssetId = PersistentId<struct AssetIdTag>;
using NodeId = PersistentId<struct NodeIdTag>;
using PlacementId = PersistentId<struct PlacementIdTag>;
using ComponentId = PersistentId<struct ComponentIdTag>;
using FieldId = PersistentId<struct FieldIdTag>;
using ValueTypeId = PersistentId<struct ValueTypeIdTag>;

struct ObjectKey
{
    // 路径相对于当前文档或外层选定的顶层放置。
    std::vector<PlacementId> Placements;
    NodeId Node;

    auto operator<=>(const ObjectKey&) const = default;
};

struct FieldKey
{
    ObjectKey Object;
    ComponentId Component;
    FieldId Field;

    auto operator<=>(const FieldKey&) const = default;
};

enum class ReferenceKind : std::uint8_t
{
    kNullable,
    kRequired,
    kExternal,
};

struct ReferenceTarget
{
    std::optional<PlacementId> TopPlacement;
    ObjectKey Object;

    auto operator<=>(const ReferenceTarget&) const = default;
};

struct ReferenceValue
{
    ReferenceKind Kind{};
    std::optional<ReferenceTarget> Target;
    std::string ExternalBinding;

    bool operator==(const ReferenceValue&) const = default;
};

struct FieldValue
{
    ValueTypeId Type;
    // 原始 JSON 值保留作者数据及数字精度，具体值类型由组件 Schema 解释。
    std::variant<std::string, ReferenceValue> Data = std::string{"null"};

    bool operator==(const FieldValue&) const = default;
};

struct DocumentField
{
    FieldId Id;
    FieldValue Value;

    bool operator==(const DocumentField&) const = default;
};

struct DocumentComponent
{
    ComponentId Id;
    std::vector<DocumentField> Fields;

    bool operator==(const DocumentComponent&) const = default;
};

struct DocumentNode
{
    NodeId Id;
    std::string Name;
    std::optional<NodeId> Parent;
    std::vector<DocumentComponent> Components;

    bool operator==(const DocumentNode&) const = default;
};

enum class DocumentKind : std::uint8_t
{
    kScene,
    kPrefab,
};

enum class PlacementKind : std::uint8_t
{
    kPrefab,
    kScene,
};

struct DocumentPlacement
{
    PlacementId Id;
    AssetId Asset;
    PlacementKind Kind{};
    std::optional<NodeId> Parent;

    bool operator==(const DocumentPlacement&) const = default;
};

struct OverrideRecord
{
    PlacementId TopPlacement;
    FieldKey Key;
    FieldValue OriginalValue;

    bool operator==(const OverrideRecord&) const = default;
};

struct SceneDocument
{
    AssetId Asset;
    DocumentKind Kind{};
    std::vector<DocumentNode> Nodes;
    std::vector<DocumentPlacement> Placements;
    std::vector<OverrideRecord> Overrides;
    // v2 原生文档区分省略标签与显式空数组，Recipe 不携带作者标签。
    std::optional<std::vector<std::string>> Tags = std::nullopt;

    bool operator==(const SceneDocument&) const = default;
};

enum class FieldKind : std::uint8_t
{
    kValue,
    kNullableReference,
    kRequiredReference,
    kResource,
};

struct FieldDescription
{
    ValueTypeId Type;
    FieldKind Kind{};
    std::optional<ComponentId> TargetComponent;
    bool MustBePresent{};
};

using FieldSchema = std::map<ComponentId, std::map<FieldId, FieldDescription>>;

struct ResolvedTarget
{
    // 实例放置路径从组合根开始，对象键相对于目标实例。
    std::vector<PlacementId> Instance;
    ObjectKey Object;

    auto operator<=>(const ResolvedTarget&) const = default;
};

struct ReferenceRecipe
{
    bool Required{};
    std::optional<ResolvedTarget> Target;
    std::string ExternalBinding;
    std::optional<ComponentId> TargetComponent;

    bool operator==(const ReferenceRecipe&) const = default;
};

enum class ResourceLoad : std::uint8_t
{
    kSoft,
    kHard,
};
enum class ResourceLocation : std::uint8_t
{
    kLocal,
    kExternal,
};

// 仅用于运行时投影，SceneContent 工具无需链接 Asset。
struct ResourceProduct
{
    std::array<std::byte, 16> Asset{};
    std::uint32_t SubId{};
    std::string Kind;
    ResourceLoad Load{};
    ResourceLocation Location{};
    bool operator==(const ResourceProduct&) const = default;
};

struct ResourceKey
{
    std::string Value;
    std::optional<ResourceProduct> Product = std::nullopt;

    bool operator==(const ResourceKey&) const = default;
};

struct FieldRecipe
{
    FieldId Id;
    ValueTypeId Type;
    std::variant<std::string, ReferenceRecipe, ResourceKey> Data;

    bool operator==(const FieldRecipe&) const = default;
};

struct ComponentRecipe
{
    ComponentId Id;
    std::vector<FieldRecipe> Fields;

    bool operator==(const ComponentRecipe&) const = default;
};

struct NodeRecipe
{
    ObjectKey Key;
    AssetId SourceAsset;
    std::string Name;
    std::optional<ObjectKey> Parent;
    std::vector<ComponentRecipe> Components;

    bool operator==(const NodeRecipe&) const = default;
};

struct InstanceRecipe
{
    std::vector<PlacementId> Placement;
    AssetId Asset;
    // 放置的空间参照可以在另一实例中，节点归属仍由本实例的 Parent 表达。
    std::optional<ResolvedTarget> Anchor;
    std::vector<NodeRecipe> Nodes;

    bool operator==(const InstanceRecipe&) const = default;
};

struct PlacementAnchor
{
    auto operator<=>(const PlacementAnchor&) const = default;
};

struct StartupDependency
{
    std::vector<PlacementId> Instance;
    // 字段边使用实例内字段键，Anchor 边来自实例放置本身。
    std::variant<FieldKey, PlacementAnchor> Cause;
    ResolvedTarget Target;

    auto operator<=>(const StartupDependency&) const = default;
};

struct SceneRecipe
{
    // 以必需启动依赖的拓扑顺序排列，彼此独立时按放置身份排列。
    std::vector<InstanceRecipe> Instances;
    std::vector<StartupDependency> Dependencies;

    bool operator==(const SceneRecipe&) const = default;
};

inline constexpr std::size_t kMaxSceneSourceBytes = std::size_t{16} * 1024 * 1024;
inline constexpr std::size_t kMaxSceneRecipeBytes = std::size_t{16} * 1024 * 1024;

enum class ContentIssueReason : std::uint8_t
{
    kInvalidSyntax,
    kUnsupportedVersion,
    kInvalidKind,
    kInvalidStructure,
    kInvalidIdentity,
    kDuplicateIdentity,
    kInvalidValue,
    kDuplicateKey,
    kMissingAsset,
    kAssetMismatch,
    kPlacementCycle,
    kMissingParent,
    kParentCycle,
    kUnknownComponent,
    kUnknownField,
    kIncompatibleField,
    kMissingOverrideTarget,
    kDuplicateOverride,
    kUnresolvedReference,
    kReferenceTypeMismatch,
    kStartupCycle,
    kComponentPreparationFailed,
    kMissingField,
};

struct ContentIssue
{
    ContentIssueReason Reason{};
    AssetId Document;
    AssetId SourceAsset;
    std::vector<PlacementId> Placements;
    NodeId Node;
    ComponentId Component;
    FieldId Field;
    std::optional<ReferenceTarget> Target;
    // 文档编码中的结构位置使用 JSON Pointer。
    std::string Path;
    // 启动依赖成环时，依次保存每条边以及形成该边的字段。
    std::vector<StartupDependency> DependencyCycle;

    bool operator==(const ContentIssue&) const = default;
};

class ContentSource
{
public:
    virtual ~ContentSource() = default;
    [[nodiscard]] virtual std::expected<SceneDocument, ContentIssue> Read(AssetId asset) = 0;

protected:
    ContentSource() = default;
    ContentSource(const ContentSource&) = default;
    ContentSource(ContentSource&&) = default;
    ContentSource& operator=(const ContentSource&) = default;
    ContentSource& operator=(ContentSource&&) = default;
};

struct Composition
{
    SceneRecipe Recipe;
    std::vector<ContentIssue> Issues;
};
} // namespace pg::scene
