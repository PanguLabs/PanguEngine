#pragma once

#include <AssetScan.h>
#include <InputMapping.h>
#include <SceneContentTypes.h>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::asset_tools
{
enum class AssetKind : std::uint8_t
{
    kUnknown,
    kScene,
    kPrefab,
    kInputMapping,
    kMaterial,
    kImportPreset,
    kMesh,
    kTexture,
};

enum class ReferenceTargetKind : std::uint8_t
{
    kProduct,
    kSource,
};

enum class ReferenceLoad : std::uint8_t
{
    kHard,
    kSoft,
};
enum class ReferenceLocation : std::uint8_t
{
    kLocal,
    kExternal,
};
enum class ReferenceScope : std::uint8_t
{
    kRuntime,
    kEditorOnly,
};

struct AssetReferencePolicy
{
    ReferenceLoad Load{ReferenceLoad::kHard};
    ReferenceLocation Location{ReferenceLocation::kLocal};
    ReferenceScope Scope{ReferenceScope::kRuntime};

    bool operator==(const AssetReferencePolicy&) const = default;
};

struct ReferencePolicyOverrides
{
    std::optional<ReferenceLoad> Load;
    std::optional<ReferenceLocation> Location;
    std::optional<ReferenceScope> Scope;

    bool operator==(const ReferencePolicyOverrides&) const = default;
};

struct ReferenceSite
{
    ProductId Target;
    AssetKind ExpectedKind{};
    ReferenceTargetKind TargetKind{};
    std::string Key;
    std::string Location;
    scene::FieldKey Field{};
    AssetReferencePolicy Policy{};
    ReferencePolicyOverrides Overrides{};

    bool operator==(const ReferenceSite&) const = default;
};

struct ResourceFieldSchema
{
    scene::ComponentId Component;
    scene::FieldId Field;
    AssetKind ExpectedKind{};
    AssetReferencePolicy Defaults{};
    // 为每个位置声明允许覆盖后的值。
    ReferencePolicyOverrides AllowedOverrides;
};

struct ProductDeclaration
{
    ProductId Id;
    AssetKind Kind{};
    std::string SourceKey;

    bool operator==(const ProductDeclaration&) const = default;
};

struct AuxiliaryInput
{
    FileRecord File;
    std::string Location;

    bool operator==(const AuxiliaryInput&) const = default;
};

enum class SettingLayer : std::uint8_t
{
    kImporter,
    kProject,
    kPreset,
    kPresetTarget,
    kAsset,
    kAssetTarget,
};

struct TextureSizeSetting
{
    std::uint32_t Value{};
    SettingLayer Layer{};
    std::string Key;
    std::string Location;
};

struct ImportSettings
{
    std::optional<TextureSizeSetting> MaxSize;
};

struct ImporterDescription
{
    std::string_view Name;
    std::string_view SourceSuffix;
    AssetKind Kind{};
    bool HasPrimary{};
    bool UsesProductMap{};
    std::optional<std::uint32_t> DefaultMaxSize;
};

struct ProjectImportSettings
{
    std::string_view Importer;
    ImportSettings Settings;
};

struct ImportedSourceProduct
{
    std::string_view Key;
    AssetKind Kind{};
};

struct ImportedSourceProducts
{
    std::string_view File;
    std::span<const ImportedSourceProduct> Products;
};

struct PresetObservation
{
    FileRecord File;
    std::string Target;
};

struct SourceAnalysis
{
    std::string Key;
    AssetId Id;
    AssetKind Kind{};
    std::uint32_t Version{};
    std::vector<std::string> Tags;
    std::string Importer;
    ImportSettings EffectiveSettings;
    // 按求值顺序保留当前目标的有效输入，包括后来被覆盖的层。
    std::vector<TextureSizeSetting> SettingsTrace;
    std::optional<PresetObservation> Preset;
    std::optional<std::uint64_t> NextSubId;
    std::vector<ProductDeclaration> Products;
    std::vector<ReferenceSite> References;
    std::vector<AuxiliaryInput> AuxiliaryInputs;
    std::vector<AssetIssue> Issues;
    std::optional<input::MappingContext> Mapping;
    std::optional<std::int32_t> InitialMappingPriority;
    // 依赖合成所需的对象、放置、覆盖和字段形状。作者值已校验，资源使用 References 中的身份。
    std::optional<scene::SceneDocument> Scene;
};

enum class AssetDomain : std::uint8_t
{
    kEngine,
    kEnginePlugin,
    kProject,
    kProjectPlugin,
};

struct AssetOwner
{
    AssetDomain Domain{};
    std::string_view Id;

    bool operator==(const AssetOwner&) const = default;
};

enum class AssetDependencyRequirement : std::uint8_t
{
    kRequired,
    kOptional,
};

struct AssetDomainDependency
{
    AssetOwner Target;
    AssetDependencyRequirement Requirement{};
};

struct AssetOwnerPolicy
{
    AssetOwner Owner;
    std::string_view DeclarationKey;
    std::span<const AssetDomainDependency> Dependencies;
    bool Enabled{true};
    bool Reusable{};
    bool Dlc{};
};

struct ExternalProductDeclaration
{
    ProductId Id;
    AssetOwner Owner;
    std::string_view ProviderPluginId;
    AssetKind Kind{};
    AssetScope Scope{AssetScope::kAll};
    bool Dlc{};
    std::string_view DeclarationKey;
    std::uint64_t Digest{};
};

struct AssetDomainInputs
{
    std::span<const AssetOwnerPolicy> Owners;
    std::span<const ExternalProductDeclaration> TrustedExternalProducts;
    // 当前交付集合所要求的提供方 Plugin ID 或默认交付单元 ID。
    std::span<const std::string_view> RequiredExternal;
};

struct AnalysisContext
{
    std::span<const FileRecord> Files;
    const scene::FieldSchema* SceneSchema{};
    const FileRecord* SceneSchemaInput{};
    std::span<const ResourceFieldSchema> ResourceFields;
    std::span<const ImporterDescription> AdditionalImporters;
    std::span<const ImportedSourceProducts> ImportedProducts;
    std::span<const ProjectImportSettings> ProjectSettings;
    // 对同一轮文件记录及同一目标先分析预设，再分析使用这些预设的来源。
    std::span<const SourceAnalysis> Presets;
    std::span<const input::MappingActivation> InitialMappings;
    std::string_view Target;
    std::optional<std::uint32_t> MaxTextureSize;
    // 宿主显式提供资产权限策略。缺省时刷新仅供浏览。
    const AssetDomainInputs* Domains{};
    std::string_view ProjectPolicyKey{"/Project.toml"};
};
} // namespace pg::asset_tools
