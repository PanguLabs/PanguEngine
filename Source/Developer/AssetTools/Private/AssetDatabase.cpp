#include "AssetDatabase.h"
#include "AssetAnalysis.h"
#include "MappingIdentity.h"
#include "MappingJson.h"
#include "SceneDocumentCodec.h"

#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <InputMapping.h>
#include <PortableAssetPath.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#ifdef __APPLE__
#include <cstdio>
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <errhandlingapi.h>
#include <fileapi.h>
#include <handleapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <winbase.h>
#include <winerror.h>
#include <winnt.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace pg::asset_tools::detail
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

// 解析语义变更时升级规则版本。磁盘布局独立演进。
constexpr std::uint64_t kFormatVersion = 4;
constexpr std::uint64_t kAnalysisVersion = 2;
constexpr std::size_t kMaxFileBytes = 16UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMaxStringBytes = 64UZ * 1024UZ;
constexpr std::size_t kMaxCollectionSize = 64UZ * 1024UZ;
constexpr std::size_t kMaxValues = 512UZ * 1024UZ;
constexpr unsigned kMaxDepth = 20U;
constexpr std::string_view kFileName = "index.cbor";

[[nodiscard]] std::uint64_t Digest(std::span<const std::uint8_t> bytes)
{
    constexpr std::uint64_t kOffset = 14695981039346656037ULL;
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    auto hash = kOffset;
    for (const auto byte : bytes)
    {
        hash = (hash ^ byte) * kPrime;
    }
    return hash;
}

// 在 JSON 分配 DOM 之前检查定长项、节点预算和递归深度，并记录原始对象键数。
// 递归深度由 kMaxDepth 限制，子节点共享同一总预算。
// NOLINTNEXTLINE(misc-no-recursion)
[[nodiscard]] bool CheckCborValue(std::span<const std::uint8_t>& data, std::size_t& remaining,
                                  std::size_t& objectFields, unsigned depth)
{
    constexpr unsigned kMajorShift = 5U;
    constexpr unsigned kAdditionalMask = 31U;
    if (data.empty() || remaining == 0 || depth > kMaxDepth)
    {
        return false;
    }
    --remaining;
    const unsigned major = data.front() >> kMajorShift;
    const unsigned additional = data.front() & kAdditionalMask;
    data = data.subspan(1);
    if (major == 7U && additional < 24U)
    {
        return additional == 20U || additional == 21U || additional == 22U;
    }
    std::uint64_t argument = additional;
    if (additional >= 24U)
    {
        if (additional > 27U)
        {
            return false;
        }
        const auto width = std::size_t{1} << (additional - 24U);
        if (width > data.size())
        {
            return false;
        }
        argument = 0;
        for (const auto byte : data.first(width))
        {
            argument = (argument << 8U) | byte;
        }
        data = data.subspan(width);
    }
    switch (major)
    {
    case 0:
        return true;
    case 1:
        return argument <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    case 7:
        return additional >= 25U;
    case 2:
    case 3:
        if (argument > data.size() || (major == 3U && argument > kMaxStringBytes))
        {
            return false;
        }
        data = data.subspan(static_cast<std::size_t>(argument));
        return true;
    case 4:
    case 5:
        if (argument > kMaxCollectionSize || argument > remaining || argument > data.size())
        {
            return false;
        }
        if (major == 5U)
        {
            objectFields += static_cast<std::size_t>(argument);
            argument *= 2U;
        }
        for (std::uint64_t index = 0; index < argument; ++index)
        {
            if (!CheckCborValue(data, remaining, objectFields, depth + 1U))
            {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

// 仅遍历已通过深度和节点预算检查的 DOM，核对重复对象键是否被折叠。
// NOLINTNEXTLINE(misc-no-recursion)
[[nodiscard]] std::size_t CountObjectFields(const Json& value)
{
    if (!value.is_structured())
    {
        return 0;
    }
    auto count = value.is_object() ? value.size() : std::size_t{};
    for (const auto& child : value)
    {
        count += CountObjectFields(child);
    }
    return count;
}

[[nodiscard]] Json ParseCbor(std::span<const std::uint8_t> bytes)
{
    auto data = bytes;
    auto remaining = kMaxValues;
    std::size_t objectFields{};
    if (CheckCborValue(data, remaining, objectFields, 0) && data.empty())
    {
        auto parsed = Json::from_cbor(bytes.begin(), bytes.end(), true, false);
        if (CountObjectFields(parsed) == objectFields)
        {
            return parsed;
        }
    }
    // 大括号会选择 JSON 的列表构造函数。
    // NOLINTNEXTLINE(modernize-return-braced-init-list)
    return Json(Json::value_t::discarded);
}

[[nodiscard]] Json Row(auto&&... values) { return Json::array({std::forward<decltype(values)>(values)...}); }

template <typename Value>
[[nodiscard]] Json EncodeOptional(const std::optional<Value>& value)
{
    return value ? Json(*value) : Json(nullptr);
}

[[nodiscard]] Json EncodeSettings(const ImportSettings& settings)
{
    const auto& size = settings.MaxSize;
    return size ? Row(size->Value, std::to_underlying(size->Layer), size->Key, size->Location) : Json(nullptr);
}

template <typename Tag>
[[nodiscard]] Json EncodeId(scene::PersistentId<Tag> id)
{
    return Row(id.High, id.Low);
}

template <typename Tag>
[[nodiscard]] Json EncodeOptionalId(const std::optional<scene::PersistentId<Tag>>& id)
{
    return id ? EncodeId(*id) : Json(nullptr);
}

[[nodiscard]] Json EncodeFieldKey(const scene::FieldKey& key)
{
    auto placements = Json::array();
    for (const auto& placement : key.Object.Placements)
    {
        placements.push_back(EncodeId(placement));
    }
    return Row(std::move(placements), EncodeId(key.Object.Node), EncodeId(key.Component), EncodeId(key.Field));
}

[[nodiscard]] Json EncodeMapping(const input::MappingContext& mapping)
{
    auto bindings = Json::array();
    for (const auto& binding : mapping.Bindings)
    {
        bindings.push_back(input::content::WriteBinding(binding));
    }
    return {{"block", mapping.Block}, {"bindings", std::move(bindings)}};
}

[[nodiscard]] Json EncodeProductId(ProductId id) { return Row(EncodeId(id.Asset), id.SubId); }

[[nodiscard]] Json EncodeStamp(const CacheFileStamp& stamp)
{
    return Row(stamp.Key, stamp.Path, std::to_underlying(stamp.Role), stamp.PairedKey, stamp.Length, stamp.Digest);
}

[[nodiscard]] Json EncodeRecord(const CachedAnalysis& record)
{
    const auto& analysis = record.Analysis;
    auto products = Json::array();
    for (const auto& product : analysis.Products)
    {
        products.push_back(Row(EncodeProductId(product.Id), std::to_underlying(product.Kind), product.SourceKey));
    }
    auto references = Json::array();
    for (const auto& site : analysis.References)
    {
        references.push_back(Row(
            EncodeProductId(site.Target), std::to_underlying(site.ExpectedKind), std::to_underlying(site.TargetKind),
            site.Key, site.Location, std::to_underlying(site.Policy.Load), std::to_underlying(site.Policy.Location),
            std::to_underlying(site.Policy.Scope), EncodeOptional(site.Overrides.Load),
            EncodeOptional(site.Overrides.Location), EncodeOptional(site.Overrides.Scope), EncodeFieldKey(site.Field)));
    }
    auto inputs = Json::array();
    for (const auto& input : record.Inputs)
    {
        inputs.push_back(Row(EncodeStamp(input.File), input.Location));
    }
    auto settings = Json::array();
    for (const auto& size : analysis.SettingsTrace)
    {
        settings.push_back(EncodeSettings({.MaxSize = size}));
    }
    return Row(EncodeStamp(record.Source), record.Configuration, EncodeId(analysis.Id),
               std::to_underlying(analysis.Kind), analysis.Version, analysis.Tags, analysis.Importer,
               std::move(settings), EncodeOptional(analysis.NextSubId), std::move(products), std::move(references),
               std::move(inputs),
               analysis.Scene ? scene::detail::EncodeSceneDocumentValue(*analysis.Scene) : Json(nullptr),
               analysis.Mapping ? EncodeMapping(*analysis.Mapping) : Json(nullptr));
}

template <std::unsigned_integral UInt>
[[nodiscard]] bool Decode(const Json& node, UInt& value)
{
    const auto* integer = node.get_ptr<const Json::number_unsigned_t*>();
    if (integer == nullptr || *integer > std::numeric_limits<UInt>::max())
    {
        return false;
    }
    value = static_cast<UInt>(*integer);
    return true;
}

[[nodiscard]] bool Decode(const Json& node, std::string& value)
{
    const auto* text = node.get_ptr<const std::string*>();
    if (text == nullptr || !asset::detail::IsValidUtf8(*text) || text->contains('\0'))
    {
        return false;
    }
    value = *text;
    return true;
}

template <typename Enum>
constexpr Enum kLastValue{};
template <>
constexpr AssetKind kLastValue<AssetKind> = AssetKind::kTexture;
template <>
constexpr FileRole kLastValue<FileRole> = FileRole::kAuxiliary;
template <>
constexpr SettingLayer kLastValue<SettingLayer> = SettingLayer::kAssetTarget;
template <>
constexpr ReferenceTargetKind kLastValue<ReferenceTargetKind> = ReferenceTargetKind::kSource;
template <>
constexpr ReferenceLoad kLastValue<ReferenceLoad> = ReferenceLoad::kSoft;
template <>
constexpr ReferenceLocation kLastValue<ReferenceLocation> = ReferenceLocation::kExternal;
template <>
constexpr ReferenceScope kLastValue<ReferenceScope> = ReferenceScope::kEditorOnly;

template <typename Enum>
    requires std::is_enum_v<Enum>
[[nodiscard]] bool Decode(const Json& node, Enum& value)
{
    std::underlying_type_t<Enum> integer{};
    if (!Decode(node, integer) || integer > std::to_underlying(kLastValue<Enum>))
    {
        return false;
    }
    value = static_cast<Enum>(integer);
    return true;
}

template <typename... Values>
[[nodiscard]] bool DecodeRow(const Json& node, Values&... values)
{
    if (!node.is_array() || node.size() != sizeof...(Values))
    {
        return false;
    }
    auto it = node.begin();
    return (Decode(*it++, values) && ...);
}

template <typename Tag>
[[nodiscard]] bool Decode(const Json& node, scene::PersistentId<Tag>& value)
{
    return DecodeRow(node, value.High, value.Low) && value.IsValid();
}

[[nodiscard]] bool DecodeFieldKey(const Json& node, scene::FieldKey& key)
{
    if (!node.is_array() || node.size() != 4U || !node.at(0).is_array())
    {
        return false;
    }
    const auto& placements = node.at(0);
    key.Object.Placements.reserve(placements.size());
    if (!std::ranges::all_of(placements, [&](const Json& placement)
                             { return Decode(placement, key.Object.Placements.emplace_back()); }))
    {
        return false;
    }
    // 放置边及无场景字段的直接引用允许空字段键。
    const auto decode = [](const Json& id, auto& value) { return DecodeRow(id, value.High, value.Low); };
    return decode(node.at(1), key.Object.Node) && decode(node.at(2), key.Component) && decode(node.at(3), key.Field);
}

[[nodiscard]] bool Decode(const Json& node, ProductId& value)
{
    return node.is_array() && node.size() == 2U && Decode(node.at(0), value.Asset) && Decode(node.at(1), value.SubId);
}

[[nodiscard]] bool Decode(const Json& node, TextureSizeSetting& value)
{
    return DecodeRow(node, value.Value, value.Layer, value.Key, value.Location) && value.Value != 0;
}

template <typename Value>
[[nodiscard]] bool Decode(const Json& node, std::optional<Value>& value)
{
    return node.is_null() || Decode(node, value.emplace());
}

[[nodiscard]] fs::path Path(std::string_view text) { return fs::path{std::u8string(text.begin(), text.end())}; }

[[nodiscard]] bool ValidKey(std::string_view key)
{
    if (!key.starts_with('/') || key.contains('\\'))
    {
        return false;
    }
    const auto path = Path(key.substr(1));
    return HasPortableAssetPath(path) && path.lexically_normal() == path && AssetPathUtf8(path) == key.substr(1);
}

[[nodiscard]] bool ValidRelativePath(std::string_view text)
{
    if (text.empty() || text.contains('\\'))
    {
        return false;
    }
    const auto path = Path(text);
    if (path.has_root_path() || !HasPortableAssetPath(path.lexically_normal()))
    {
        return false;
    }
    return std::ranges::all_of(path, [](const fs::path& part)
                               { return part == "." || part == ".." || HasPortableAssetPath(part); });
}

[[nodiscard]] bool Decode(const Json& node, CacheFileStamp& stamp)
{
    return DecodeRow(node, stamp.Key, stamp.Path, stamp.Role, stamp.PairedKey, stamp.Length, stamp.Digest) &&
           ValidKey(stamp.Key) && ValidRelativePath(stamp.Path) &&
           (stamp.PairedKey.empty() || ValidKey(stamp.PairedKey));
}

[[nodiscard]] bool Decode(const Json& node, ProductDeclaration& product)
{
    return node.is_array() && node.size() == 3U && Decode(node.at(0), product.Id) && Decode(node.at(1), product.Kind) &&
           Decode(node.at(2), product.SourceKey);
}

[[nodiscard]] bool Decode(const Json& node, ReferenceSite& site)
{
    if (!node.is_array() || node.size() != 12U)
    {
        return false;
    }
    return Decode(node.at(0), site.Target) && Decode(node.at(1), site.ExpectedKind) &&
           Decode(node.at(2), site.TargetKind) && Decode(node.at(3), site.Key) && Decode(node.at(4), site.Location) &&
           Decode(node.at(5), site.Policy.Load) && Decode(node.at(6), site.Policy.Location) &&
           Decode(node.at(7), site.Policy.Scope) && Decode(node.at(8), site.Overrides.Load) &&
           Decode(node.at(9), site.Overrides.Location) && Decode(node.at(10), site.Overrides.Scope) &&
           DecodeFieldKey(node.at(11), site.Field);
}

[[nodiscard]] bool Decode(const Json& node, CacheInput& input)
{
    return node.is_array() && node.size() == 2U && Decode(node.at(0), input.File) && Decode(node.at(1), input.Location);
}

template <typename Value>
[[nodiscard]] bool Decode(const Json& node, std::vector<Value>& values)
{
    if (!node.is_array())
    {
        return false;
    }
    values.reserve(node.size());
    return std::ranges::all_of(node, [&](const Json& element) { return Decode(element, values.emplace_back()); });
}

[[nodiscard]] bool ValidProducts(const SourceAnalysis& analysis)
{
    std::optional<std::uint32_t> last;
    std::set<std::string_view> names;
    for (const auto& product : analysis.Products)
    {
        if (product.Id.Asset != analysis.Id || product.Kind != analysis.Kind || (last && product.Id.SubId <= *last) ||
            (product.Id.SubId == 0) != product.SourceKey.empty() ||
            (!product.SourceKey.empty() && !names.insert(product.SourceKey).second))
        {
            return false;
        }
        last = product.Id.SubId;
    }
    constexpr auto kExhausted = std::uint64_t{1} + std::numeric_limits<std::uint32_t>::max();
    return analysis.NextSubId ? *analysis.NextSubId > last.value_or(0) && *analysis.NextSubId <= kExhausted
                              : last.value_or(0) == 0;
}

[[nodiscard]] bool ValidMaterial(const CachedAnalysis& record)
{
    const auto& analysis = record.Analysis;
    if (!record.Inputs.empty() || analysis.Products.size() != 1U || analysis.Products.front().Id.SubId != 0 ||
        analysis.References.size() != 1U || !analysis.Importer.empty() || analysis.EffectiveSettings.MaxSize ||
        analysis.NextSubId)
    {
        return false;
    }
    const auto& site = analysis.References.front();
    return site.ExpectedKind == AssetKind::kTexture && site.TargetKind == ReferenceTargetKind::kProduct &&
           site.Key == analysis.Key && site.Location == "/baseColorTexture" && site.Field == scene::FieldKey{} &&
           site.Policy.Load == site.Overrides.Load.value_or(ReferenceLoad::kHard) &&
           site.Policy.Location == site.Overrides.Location.value_or(ReferenceLocation::kLocal) &&
           site.Policy.Scope == site.Overrides.Scope.value_or(ReferenceScope::kRuntime);
}

[[nodiscard]] bool ValidExternal(const CachedAnalysis& record)
{
    const auto& source = record.Source;
    const auto& analysis = record.Analysis;
    if (record.Inputs.empty() || analysis.Importer.empty() || source.PairedKey != source.Key + ".meta")
    {
        return false;
    }
    const auto& meta = record.Inputs.front();
    if (meta.File.Key != source.PairedKey || meta.File.Role != FileRole::kSidecar ||
        meta.File.PairedKey != source.Key || !meta.Location.empty())
    {
        return false;
    }
    auto inputs = std::span(record.Inputs).subspan(1);
    if (!analysis.References.empty())
    {
        const auto& site = analysis.References.front();
        if (analysis.References.size() != 1U || site.Target.SubId != 0 || site.Key != meta.File.Key ||
            site.ExpectedKind != AssetKind::kImportPreset || site.TargetKind != ReferenceTargetKind::kSource ||
            site.Location != "/preset" || site.Policy != AssetReferencePolicy{.Scope = ReferenceScope::kEditorOnly} ||
            site.Overrides != ReferencePolicyOverrides{} || inputs.empty() || inputs.front().Location != "/preset" ||
            inputs.front().File.Role != FileRole::kNativeSource || !inputs.front().File.Key.ends_with(".importpreset"))
        {
            return false;
        }
        inputs = inputs.subspan(1);
    }
    if (source.Key.ends_with(".png"))
    {
        return analysis.Kind == AssetKind::kTexture && inputs.empty();
    }
    std::set<std::string_view> locations;
    return source.Key.ends_with(".gltf") && analysis.Kind == AssetKind::kMesh &&
           std::ranges::all_of(inputs,
                               [&](const CacheInput& input)
                               {
                                   return input.File.Role == FileRole::kAuxiliary && input.File.PairedKey.empty() &&
                                          input.Location.starts_with("/buffers/") && input.Location.ends_with("/uri") &&
                                          locations.insert(input.Location).second;
                               });
}

[[nodiscard]] bool ValidScene(const CachedAnalysis& record, const scene::SceneDocument& document)
{
    const auto& analysis = record.Analysis;
    const bool prefab = analysis.Kind == AssetKind::kPrefab;
    if (document.Asset != analysis.Id || (document.Kind == scene::DocumentKind::kPrefab) != prefab ||
        record.Inputs.size() > 1U || (!record.Inputs.empty() && !record.Inputs.front().Location.empty()))
    {
        return false;
    }
    std::map<std::string_view, const ReferenceSite*, std::less<>> sites;
    for (const auto& site : analysis.References)
    {
        if (site.Key != analysis.Key || !sites.emplace(site.Location, &site).second)
        {
            return false;
        }
    }
    const auto consume = [&](const std::string& location, const scene::FieldKey& key,
                             ReferenceTargetKind kind) -> const ReferenceSite*
    {
        const auto found = sites.find(location);
        if (found == sites.end() || found->second->Field != key || found->second->TargetKind != kind)
        {
            return nullptr;
        }
        const auto* site = found->second;
        sites.erase(found);
        return site;
    };
    const auto validField = [&](const scene::FieldValue& value, const scene::FieldKey& key, const std::string& pointer)
    {
        const auto* literal = std::get_if<std::string>(&value.Data);
        if (literal == nullptr || *literal == kCompositionValue || *literal == kCompositionAffine)
        {
            return true;
        }
        if (*literal != kCompositionResource)
        {
            return false;
        }
        const auto* site = consume(pointer + "/json", key, ReferenceTargetKind::kProduct);
        return site != nullptr && site->ExpectedKind != AssetKind::kUnknown;
    };
    for (std::size_t index = 0; index < document.Placements.size(); ++index)
    {
        const auto& placement = document.Placements.at(index);
        const auto* site = consume("/placements/" + std::to_string(index) + "/asset",
                                   {.Object = {.Placements = {placement.Id}}}, ReferenceTargetKind::kSource);
        const auto kind = placement.Kind == scene::PlacementKind::kPrefab ? AssetKind::kPrefab : AssetKind::kScene;
        if (site == nullptr || site->ExpectedKind != kind || site->Target != ProductId{.Asset = placement.Asset} ||
            site->Policy != AssetReferencePolicy{} || site->Overrides != ReferencePolicyOverrides{})
        {
            return false;
        }
    }
    for (std::size_t nodeIndex = 0; nodeIndex < document.Nodes.size(); ++nodeIndex)
    {
        const auto& node = document.Nodes.at(nodeIndex);
        if (!node.Name.empty())
        {
            return false;
        }
        for (std::size_t componentIndex = 0; componentIndex < node.Components.size(); ++componentIndex)
        {
            const auto& component = node.Components.at(componentIndex);
            for (std::size_t fieldIndex = 0; fieldIndex < component.Fields.size(); ++fieldIndex)
            {
                const auto& field = component.Fields.at(fieldIndex);
                const auto pointer = "/nodes/" + std::to_string(nodeIndex) + "/components/" +
                                     std::to_string(componentIndex) + "/fields/" + std::to_string(fieldIndex) +
                                     "/value";
                if (!validField(field.Value,
                                {.Object = {.Node = node.Id}, .Component = component.Id, .Field = field.Id}, pointer))
                {
                    return false;
                }
            }
        }
    }
    for (std::size_t index = 0; index < document.Overrides.size(); ++index)
    {
        const auto& item = document.Overrides.at(index);
        auto field = item.Key;
        field.Object.Placements.insert(field.Object.Placements.begin(), item.TopPlacement);
        if (!validField(item.OriginalValue, field, "/overrides/" + std::to_string(index) + "/original"))
        {
            return false;
        }
    }
    return sites.empty();
}

[[nodiscard]] bool ValidRelationships(const CachedAnalysis& record)
{
    const auto& source = record.Source;
    const auto& analysis = record.Analysis;
    if (!ValidProducts(analysis))
    {
        return false;
    }
    if (analysis.Scene || analysis.Mapping)
    {
        if (source.Role != FileRole::kNativeSource || !source.PairedKey.empty() || analysis.Version != 2U ||
            !analysis.Importer.empty() || analysis.EffectiveSettings.MaxSize || analysis.NextSubId)
        {
            return false;
        }
        const bool primary = analysis.Products.size() == 1U && analysis.Products.front().Id.SubId == 0;
        if (analysis.Scene)
        {
            return !analysis.Mapping &&
                   ((source.Key.ends_with(".scene") && analysis.Kind == AssetKind::kScene && primary) ||
                    (source.Key.ends_with(".prefab") && analysis.Kind == AssetKind::kPrefab &&
                     analysis.Products.empty())) &&
                   ValidScene(record, *analysis.Scene);
        }
        return source.Key.ends_with(".input") && analysis.Kind == AssetKind::kInputMapping && primary &&
               record.Inputs.empty() && analysis.References.empty();
    }
    if (analysis.Version != 1U)
    {
        return false;
    }
    if (source.Role == FileRole::kExternalSource)
    {
        return ValidExternal(record);
    }
    if (source.Role != FileRole::kNativeSource || !source.PairedKey.empty())
    {
        return false;
    }
    if (source.Key.ends_with(".material"))
    {
        return analysis.Kind == AssetKind::kMaterial && ValidMaterial(record);
    }
    return source.Key.ends_with(".importpreset") && analysis.Kind == AssetKind::kImportPreset &&
           !analysis.Importer.empty() && record.Inputs.empty() && analysis.Products.empty() &&
           analysis.References.empty() && !analysis.NextSubId;
}

[[nodiscard]] bool DecodeRecord(const Json& row, CachedAnalysis& record)
{
    auto& analysis = record.Analysis;
    if (!row.is_array() || row.size() != 14U || !Decode(row.at(0), record.Source) ||
        !Decode(row.at(1), record.Configuration) || !Decode(row.at(2), analysis.Id) ||
        !Decode(row.at(3), analysis.Kind) || !Decode(row.at(4), analysis.Version) ||
        !Decode(row.at(5), analysis.Tags) || !Decode(row.at(6), analysis.Importer) ||
        !Decode(row.at(7), analysis.SettingsTrace) || !Decode(row.at(8), analysis.NextSubId) ||
        !Decode(row.at(9), analysis.Products) || !Decode(row.at(10), analysis.References) ||
        !Decode(row.at(11), record.Inputs))
    {
        return false;
    }
    if (!analysis.SettingsTrace.empty())
    {
        if (std::ranges::adjacent_find(analysis.SettingsTrace, std::greater_equal{}, &TextureSizeSetting::Layer) !=
            analysis.SettingsTrace.end())
        {
            return false;
        }
        analysis.EffectiveSettings.MaxSize = analysis.SettingsTrace.back();
    }
    analysis.Key = record.Source.Key;
    if (!row.at(12).is_null())
    {
        auto scene = scene::detail::DecodeSceneDocumentValue(row.at(12));
        if (!scene)
        {
            return false;
        }
        analysis.Scene = std::move(*scene);
    }
    if (!row.at(13).is_null())
    {
        const auto id = input::content::ParseMappingId(FormatAssetId(analysis.Id));
        const auto& value = row.at(13);
        if (!id || !value.is_object() || value.size() != 2U || !value.contains("block") || !value.contains("bindings"))
        {
            return false;
        }
        auto mapping = input::content::ReadMapping(*id, value);
        if (!mapping || !std::ranges::all_of(mapping->Bindings, [](const input::Binding& binding)
                                             { return asset::detail::IsValidUtf8(binding.Action.Key); }))
        {
            return false;
        }
        analysis.Mapping = std::move(*mapping);
    }
    return ValidRelationships(record);
}

[[nodiscard]] CacheRead DecodeFile(const Bytes& bytes, std::uint64_t context)
{
    const auto envelope = ParseCbor(bytes);
    std::uint64_t version{};
    std::uint64_t storedContext{};
    std::uint64_t digest{};
    if (!envelope.is_array() || envelope.size() != 4U || !Decode(envelope.at(0), version) ||
        !Decode(envelope.at(1), storedContext) || !Decode(envelope.at(2), digest) || !envelope.at(3).is_binary())
    {
        return {.Status = AssetCacheRead::kMalformed};
    }
    if (version != kFormatVersion)
    {
        return {.Status = AssetCacheRead::kVersionMismatch};
    }
    if (storedContext != context)
    {
        return {.Status = AssetCacheRead::kContextMismatch};
    }
    const auto& payload = envelope.at(3).get_binary();
    if (Digest(payload) != digest)
    {
        return {.Status = AssetCacheRead::kDigestMismatch};
    }
    const auto rows = ParseCbor(payload);
    if (!rows.is_array())
    {
        return {.Status = AssetCacheRead::kMalformed};
    }
    CacheRead result{.Status = AssetCacheRead::kReady};
    for (const auto& row : rows)
    {
        CachedAnalysis record{};
        if (!DecodeRecord(row, record) || !result.Records.try_emplace(record.Source.Key, std::move(record)).second)
        {
            return {.Status = AssetCacheRead::kInvalidRecord};
        }
    }
    return result;
}

[[nodiscard]] std::expected<Bytes, AssetCacheRead> ReadFile(const fs::path& path)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found)
    {
        return std::unexpected(AssetCacheRead::kMissing);
    }
    if (error || !fs::is_regular_file(status))
    {
        return std::unexpected(AssetCacheRead::kUnreadable);
    }
    // 标准库的 openmode 是位掩码。
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const auto end = stream.tellg();
    if (end < 0)
    {
        return std::unexpected(AssetCacheRead::kUnreadable);
    }
    if (std::cmp_greater(static_cast<std::streamoff>(end), kMaxFileBytes))
    {
        return std::unexpected(AssetCacheRead::kTooLarge);
    }
    if (end == 0)
    {
        return std::unexpected(AssetCacheRead::kMalformed);
    }
    Bytes bytes(static_cast<std::size_t>(end));
    stream.seekg(0);
    // std::istream 以 char 访问 CBOR 的字节缓冲。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream || stream.peek() != std::char_traits<char>::eof() || stream.bad())
    {
        return std::unexpected(AssetCacheRead::kMalformed);
    }
    return bytes;
}

[[nodiscard]] CacheFileStamp Stamp(const FileRecord& file)
{
    return {
        .Key = file.Key,
        .Path = AssetPathUtf8(file.OriginalPath),
        .Role = file.Role,
        .PairedKey = file.PairedKey,
        .Length = file.Length,
        .Digest = file.Digest,
    };
}

[[nodiscard]] std::uint64_t SourceConfiguration(const FileRecord& file, const AnalysisContext& context,
                                                std::uint64_t sceneConfiguration)
{
    if (file.Key.ends_with(".scene") || file.Key.ends_with(".prefab"))
    {
        return sceneConfiguration;
    }
    const auto declaration = std::ranges::find(context.ImportedProducts, file.Key, &ImportedSourceProducts::File);
    if (declaration == context.ImportedProducts.end())
    {
        return 0;
    }
    auto products = Json::array();
    for (const auto& product : declaration->Products)
    {
        products.push_back(Row(product.Key, std::to_underlying(product.Kind)));
    }
    return Digest(Json::to_cbor(products));
}

[[nodiscard]] std::uint64_t SceneContextDigest(const AnalysisContext& context)
{
    auto fields = Json::array();
    if (context.SceneSchema != nullptr)
    {
        for (const auto& [component, schema] : *context.SceneSchema)
        {
            auto declarations = Json::array();
            for (const auto& [field, desc] : schema)
            {
                declarations.push_back(Row(EncodeId(field), EncodeId(desc.Type), std::to_underlying(desc.Kind),
                                           EncodeOptionalId(desc.TargetComponent), desc.MustBePresent));
            }
            fields.push_back(Row(EncodeId(component), std::move(declarations)));
        }
    }
    auto resources = Json::array();
    // 内置字段的默认策略也影响场景和预制体，不能沿用旧策略的缓存结果。
    for (const auto schemas : {BuiltinResourceFields(), context.ResourceFields})
    {
        for (const auto& resource : schemas)
        {
            resources.push_back(Row(
                EncodeId(resource.Component), EncodeId(resource.Field), std::to_underlying(resource.ExpectedKind),
                std::to_underlying(resource.Defaults.Load), std::to_underlying(resource.Defaults.Location),
                std::to_underlying(resource.Defaults.Scope), EncodeOptional(resource.AllowedOverrides.Load),
                EncodeOptional(resource.AllowedOverrides.Location), EncodeOptional(resource.AllowedOverrides.Scope)));
        }
    }
    const auto input =
        context.SceneSchemaInput == nullptr ? Json(nullptr) : EncodeStamp(Stamp(*context.SceneSchemaInput));
    return Digest(Json::to_cbor(Row(context.SceneSchema != nullptr, std::move(fields), std::move(resources), input)));
}

[[nodiscard]] std::uint64_t ContextDigest(const ScanRequest& request)
{
    auto mounts = Json::array();
    for (const auto& mount : request.Mounts)
    {
        std::error_code error;
        const auto root = fs::canonical(mount.PhysicalRoot, error);
        mounts.push_back(Row(mount.VirtualPrefix, AssetPathUtf8(error ? mount.PhysicalRoot : root), mount.Owner,
                             std::to_underlying(mount.Scope), mount.ReadOnly));
    }
    auto settings = Json::array();
    for (const auto& entry : request.Analysis.ProjectSettings)
    {
        settings.push_back(Row(entry.Importer, EncodeSettings(entry.Settings)));
    }
    auto importers = Json::array();
    for (const auto& entry : request.Analysis.AdditionalImporters)
    {
        importers.push_back(Row(entry.Name, entry.SourceSuffix, std::to_underlying(entry.Kind), entry.HasPrimary,
                                entry.UsesProductMap, EncodeOptional(entry.DefaultMaxSize)));
    }
    // 场景 Schema 按来源校验，映射激活和外部目标由本轮重新求值。
    return Digest(Json::to_cbor(Row(kAnalysisVersion, request.Cache.ParserRevision, mounts,
                                    request.Analysis.ProjectPolicyKey, request.Analysis.Target,
                                    EncodeOptional(request.Analysis.MaxTextureSize), settings, importers)));
}

[[nodiscard]] bool ContainsPath(const fs::path& ancestor, const fs::path& path)
{
    for (auto parent = path; !parent.empty(); parent = parent.parent_path())
    {
        std::error_code error;
        // 文件系统身份处理 Windows 大小写和挂载别名。
        if (parent == ancestor || fs::equivalent(parent, ancestor, error))
        {
            return true;
        }
        if (parent == parent.root_path())
        {
            break;
        }
    }
    return false;
}

[[nodiscard]] bool OutsideMounts(const fs::path& directory, std::span<const AssetMount> mounts)
{
    for (const auto& mount : mounts)
    {
        std::error_code error;
        const auto root = fs::canonical(mount.PhysicalRoot, error);
        if (error || ContainsPath(root, directory) || ContainsPath(directory, root))
        {
            return false;
        }
    }
    return true;
}

class StagedFile
{
public:
    explicit StagedFile(const fs::path& directory)
        : Path(directory /
               ("index.cbor.tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
    {
    }
    ~StagedFile()
    {
        if (Created)
        {
            std::error_code error;
            if (fs::is_regular_file(fs::symlink_status(Path, error)))
            {
                fs::remove(Path, error);
            }
        }
    }
    StagedFile(const StagedFile&) = delete;
    StagedFile& operator=(const StagedFile&) = delete;
    StagedFile(StagedFile&&) = delete;
    StagedFile& operator=(StagedFile&&) = delete;

    [[nodiscard]] const fs::path& Location() const { return Path; }
    [[nodiscard]] bool Write(std::span<const std::uint8_t> bytes)
    {
#ifdef __APPLE__
        // macOS 系统 libc++ 的文件流不支持 noreplace，调用 C 库的独占创建模式。
        std::unique_ptr<std::FILE, decltype(&std::fclose)> stream{std::fopen(Path.c_str(), "wbx"), &std::fclose};
        if (!stream)
        {
            return false;
        }
        Created = true;
        const auto written = std::fwrite(bytes.data(), 1, bytes.size(), stream.get());
        return std::fclose(stream.release()) == 0 && written == bytes.size();
#else
        // 标准库的 openmode 是位掩码。
        // NOLINTNEXTLINE(bugprone-signed-bitwise)
        std::ofstream stream(Path, std::ios::binary | std::ios::noreplace);
        Created = stream.is_open();
        // std::ostream 以 char 访问 CBOR 的字节缓冲。
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        return static_cast<bool>(stream);
#endif
    }
    void Release() { Created = false; }

private:
    fs::path Path;
    bool Created{};
};

[[nodiscard]] const FileRecord* FindInput(std::span<const FileRecord> files, std::string_view key)
{
    const auto found = std::ranges::find(files, key, &FileRecord::Key);
    return found == files.end() ? nullptr : &*found;
}

[[nodiscard]] bool CheckPreset(const CachedAnalysis& record, const AnalysisContext& context)
{
    const auto& site = record.Analysis.References.front();
    const auto& input = record.Inputs.at(1);
    const auto matches = [&](const SourceAnalysis& preset) { return preset.Id == site.Target.Asset; };
    const auto preset = std::ranges::find_if(context.Presets, matches);
    return preset != context.Presets.end() && preset->Key == input.File.Key && preset->Preset &&
           preset->Issues.empty() && preset->Importer == record.Analysis.Importer &&
           std::ranges::none_of(std::ranges::subrange(std::next(preset), context.Presets.end()), matches);
}

[[nodiscard]] std::optional<FileRecord> RecheckInput(const CacheInput& input, const FileRecord& source,
                                                     std::span<const FileRecord> files)
{
    if (input.File.Role == FileRole::kAuxiliary)
    {
        // 缓存保存解码 URI 得到的相对访问路径，本轮从挂载根重新解析。
        const auto path = Path(input.File.Path);
        if (!asset::IsForgeHostBufferPath(source.Root / path))
        {
            return std::nullopt;
        }
        auto observed = ReadAssetInput(source, path, files);
        return observed && Stamp(*observed) == input.File ? std::optional{std::move(*observed)} : std::nullopt;
    }
    const auto* observed = FindInput(files, input.File.Key);
    return observed != nullptr && Stamp(*observed) == input.File && VerifyAssetInput(*observed)
               ? std::optional{*observed}
               : std::nullopt;
}

[[nodiscard]] std::error_code Replace(const fs::path& staged, const fs::path& destination)
{
#ifdef _WIN32
    if (MoveFileExW(staged.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING) == 0)
    {
        return {static_cast<int>(GetLastError()), std::system_category()};
    }
    return {};
#else
    std::error_code error;
    fs::rename(staged, destination, error);
    return error;
#endif
}
} // namespace

struct AssetDatabase::WriterLock
{
#ifdef _WIN32
    HANDLE Handle{INVALID_HANDLE_VALUE};
#else
    int Handle{-1};
#endif

    WriterLock() = default;
    WriterLock(const WriterLock&) = delete;
    WriterLock& operator=(const WriterLock&) = delete;
    WriterLock(WriterLock&&) = delete;
    WriterLock& operator=(WriterLock&&) = delete;

    ~WriterLock()
    {
#ifdef _WIN32
        if (Handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(Handle);
        }
#else
        if (Handle >= 0)
        {
            close(Handle);
        }
#endif
    }

    [[nodiscard]] CacheWrite Acquire(const fs::path& path)
    {
#ifdef _WIN32
        Handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (Handle != INVALID_HANDLE_VALUE)
        {
            BY_HANDLE_FILE_INFORMATION info{};
            constexpr auto kBlockedAttributes =
                static_cast<DWORD>(FILE_ATTRIBUTE_REPARSE_POINT) | static_cast<DWORD>(FILE_ATTRIBUTE_DIRECTORY);
            if (GetFileInformationByHandle(Handle, &info) == 0 || (info.dwFileAttributes & kBlockedAttributes) != 0)
            {
                return {.Status = AssetCacheWrite::kFailed, .Reason = "无效的资产数据库锁文件"};
            }
            OVERLAPPED range{};
            if (LockFileEx(Handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &range) != 0)
            {
                return {.Status = AssetCacheWrite::kSkipped};
            }
        }
        const auto code = GetLastError();
        if (code == ERROR_LOCK_VIOLATION || code == ERROR_SHARING_VIOLATION)
        {
            return {.Status = AssetCacheWrite::kBusy, .Reason = "资产数据库正由另一写者使用，可重试"};
        }
        const std::error_code error(static_cast<int>(code), std::system_category());
#else
        Handle = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
        if (Handle >= 0 && flock(Handle, LOCK_EX | LOCK_NB) == 0)
        {
            return {.Status = AssetCacheWrite::kSkipped};
        }
        const std::error_code error(errno, std::generic_category());
        if (error == std::errc::operation_would_block)
        {
            return {.Status = AssetCacheWrite::kBusy, .Reason = "资产数据库正由另一写者使用，可重试"};
        }
#endif
        return {.Status = AssetCacheWrite::kFailed, .Reason = error.message()};
    }
};

AssetDatabase::AssetDatabase(const ScanRequest& request, const std::function<void()>* beforeReplace)
    : Directory(request.Cache.Directory)
    , Mounts(request.Mounts)
    , Context(ContextDigest(request))
    , SceneConfiguration(SceneContextDigest(request.Analysis))
    , BeforeReplace(beforeReplace)
{
    if (request.Cache.Access == AssetCacheAccess::kReadOnly)
    {
        InitialWrite.Status = AssetCacheWrite::kReadOnly;
        return;
    }
    std::error_code error;
    const auto absolute = fs::absolute(Directory, error);
    const auto resolved = error ? fs::path{} : fs::weakly_canonical(absolute, error);
    if (error || resolved.empty() || !OutsideMounts(resolved, request.Mounts))
    {
        InitialWrite = {.Status = AssetCacheWrite::kFailed, .Reason = "资产数据库目录不得与作者挂载根重叠"};
        return;
    }
    Directory = resolved;
    fs::create_directories(Directory, error);
    if (error)
    {
        InitialWrite = {.Status = AssetCacheWrite::kFailed, .Reason = error.message()};
        return;
    }
    auto lock = std::make_unique<WriterLock>();
    InitialWrite = lock->Acquire(Directory / "writer.lock");
    if (InitialWrite.Status == AssetCacheWrite::kSkipped)
    {
        Writer = std::move(lock);
    }
}

AssetDatabase::~AssetDatabase() = default;

CacheWrite AssetDatabase::LockDestination(const fs::path& destination)
{
    std::error_code error;
    const auto absolute = fs::absolute(destination, error);
    auto resolved = error ? fs::path{} : fs::weakly_canonical(absolute, error);
    if (error || resolved.empty() || !OutsideMounts(resolved, Mounts) || ContainsPath(resolved, Directory) ||
        ContainsPath(Directory, resolved))
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = "交付根不得与挂载根或数据库目录重叠"};
    }
    fs::create_directories(resolved, error);
    if (!error)
    {
        resolved = fs::canonical(resolved, error);
    }
    if (error)
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = error.message()};
    }
    if (!OutsideMounts(resolved, Mounts) || ContainsPath(resolved, Directory) || ContainsPath(Directory, resolved))
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = "解析后的交付根重叠"};
    }
    auto lock = std::make_unique<WriterLock>();
    auto access = lock->Acquire(resolved / ".pangu-cook.lock");
    if (access.Status == AssetCacheWrite::kSkipped)
    {
        // 支持文件变更时继续持有原根锁，直到独立部署根发布结束。
        DestinationWriters.push_back(std::move(lock));
        DestinationRoot = std::move(resolved);
    }
    return access;
}

CacheRead AssetDatabase::ReadAnalysis() const
{
    const auto bytes = ReadFile(Directory / kFileName);
    return bytes ? DecodeFile(*bytes, Context) : CacheRead{.Status = bytes.error()};
}

std::optional<SourceAnalysis> AssetDatabase::Reuse(const CacheRead& cache, const FileRecord& file,
                                                   const AnalysisContext& context) const
{
    const auto found = cache.Records.find(file.Key);
    if (found == cache.Records.end())
    {
        return std::nullopt;
    }
    const auto& record = found->second;
    if (record.Source != Stamp(file) ||
        record.Configuration != SourceConfiguration(file, context, SceneConfiguration) || !VerifyAssetInput(file) ||
        (file.Role == FileRole::kExternalSource && !record.Analysis.References.empty() &&
         !CheckPreset(record, context)))
    {
        return std::nullopt;
    }
    auto analysis = record.Analysis;
    if (analysis.Kind == AssetKind::kImportPreset)
    {
        analysis.Preset = PresetObservation{.File = file, .Target = std::string(context.Target)};
    }
    if (analysis.Mapping)
    {
        const auto initial =
            std::ranges::find(context.InitialMappings, analysis.Mapping->Id, &input::MappingActivation::Id);
        if (initial != context.InitialMappings.end())
        {
            analysis.InitialMappingPriority = initial->Priority;
        }
    }
    for (const auto& input : record.Inputs)
    {
        std::optional<FileRecord> current;
        if (analysis.Scene)
        {
            const auto* schema = context.SceneSchemaInput;
            if (schema != nullptr && Stamp(*schema) == input.File && VerifyAssetInput(*schema))
            {
                current = *schema;
            }
        }
        else
        {
            current = RecheckInput(input, file, context.Files);
        }
        if (!current)
        {
            return std::nullopt;
        }
        analysis.AuxiliaryInputs.push_back({.File = std::move(*current), .Location = input.Location});
    }
    ValidateAnalysisInputs({}, std::span{&analysis, 1U});
    return analysis;
}

void AssetDatabase::Record(const FileRecord& file, const SourceAnalysis& analysis, const AnalysisContext& context)
{
    if (!Writer || !analysis.Issues.empty() || !analysis.Id.IsValid())
    {
        return;
    }
    CachedAnalysis record{
        .Source = Stamp(file),
        .Configuration = SourceConfiguration(file, context, SceneConfiguration),
        .Analysis = analysis,
        .Inputs = {},
    };
    for (const auto& input : analysis.AuxiliaryInputs)
    {
        record.Inputs.push_back({.File = Stamp(input.File), .Location = input.Location});
    }
    record.Analysis.Preset.reset();
    record.Analysis.AuxiliaryInputs.clear();
    if (ValidRelationships(record))
    {
        Pending.try_emplace(file.Key, std::move(record));
    }
}

CacheWrite AssetDatabase::StoreAnalysis(bool complete) const
{
    if (!Writer || !complete)
    {
        return InitialWrite;
    }
    const auto writable = [&]
    {
        std::error_code error;
        const auto current = fs::canonical(Directory, error);
        return !error && current == Directory && OutsideMounts(current, Mounts);
    };
    if (!writable())
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = "扫描后缓存目录或作者挂载根已改变"};
    }
    auto records = Json::array();
    for (const auto& [key, record] : Pending)
    {
        records.push_back(EncodeRecord(record));
    }
    auto payload = Json::to_cbor(records);
    const auto digest = Digest(payload);
    const auto bytes = Json::to_cbor(Row(kFormatVersion, Context, digest, Json::binary(std::move(payload))));
    if (bytes.size() > kMaxFileBytes)
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = "资产数据库超过编码长度限制"};
    }
    const auto destination = Directory / kFileName;
    if (const auto existing = ReadFile(destination); existing && *existing == bytes)
    {
        return {.Status = AssetCacheWrite::kUnchanged};
    }
    StagedFile staged(Directory);
    if (!staged.Write(bytes))
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = "无法写入资产数据库临时文件"};
    }
    const auto written = ReadFile(staged.Location());
    if (!written || *written != bytes || DecodeFile(*written, Context).Status != AssetCacheRead::kReady)
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = "资产数据库临时文件校验失败"};
    }
    if (BeforeReplace != nullptr)
    {
        (*BeforeReplace)();
    }
    if (!writable())
    {
        staged.Release();
        return {.Status = AssetCacheWrite::kFailed, .Reason = "替换前缓存目录或作者挂载根已改变"};
    }
    if (const auto replaced = Replace(staged.Location(), destination); replaced)
    {
        return {.Status = AssetCacheWrite::kFailed, .Reason = replaced.message()};
    }
    staged.Release();
    return {.Status = AssetCacheWrite::kWritten};
}
} // namespace pg::asset_tools::detail
