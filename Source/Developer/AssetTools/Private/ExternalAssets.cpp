#include "AssetAnalysisJson.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetScan.h>
#include <PortableAssetPath.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ios>
#include <iterator>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::asset_tools::detail
{
namespace
{
namespace fs = std::filesystem;

constexpr std::array kBuiltinImporters{
    ImporterDescription{
        .Name = "StaticMesh",
        .SourceSuffix = ".gltf",
        .Kind = AssetKind::kMesh,
        .HasPrimary = true,
        .DefaultMaxSize = {},
    },
    ImporterDescription{
        .Name = "BaseColorTexture",
        .SourceSuffix = ".png",
        .Kind = AssetKind::kTexture,
        .HasPrimary = true,
        .DefaultMaxSize = {},
    },
};

const ImporterDescription* ReadImporter(SourceAnalysis& result, const FileRecord& file, const Json& root,
                                        const AnalysisContext& context)
{
    const auto* name = Member(root, "importer").get_ptr<const std::string*>();
    if (name != nullptr)
    {
        result.Importer = *name;
        if (const auto entry = std::ranges::find(kBuiltinImporters, *name, &ImporterDescription::Name);
            entry != kBuiltinImporters.end())
        {
            return &*entry;
        }
        if (const auto entry = std::ranges::find(context.AdditionalImporters, *name, &ImporterDescription::Name);
            entry != context.AdditionalImporters.end())
        {
            return &*entry;
        }
    }
    ReportAnalysisIssue(result, AssetIssueCategory::kImporterMismatch, file.Key, "/importer", "未注册的导入器");
    return nullptr;
}

void ReadSettings(SourceAnalysis& result, const FileRecord& file, const ImporterDescription& importer,
                  const Json& object, std::string_view path, SettingLayer layer, bool apply)
{
    if (!object.is_object())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidSettings, file.Key, path, "导入设置必须是对象");
        return;
    }
    for (const auto& [name, value] : object.items())
    {
        const auto location = std::string(path) + (Json::json_pointer{} / name).to_string();
        const auto integer = UnsignedInteger(value);
        if (name != "maxSize" || importer.Kind != AssetKind::kTexture || !integer || *integer == 0 ||
            *integer > std::numeric_limits<std::uint32_t>::max())
        {
            ReportAnalysisIssue(result, AssetIssueCategory::kInvalidSettings, file.Key, location,
                                "不支持的导入设置或设置值");
        }
        else if (apply)
        {
            result.EffectiveSettings.MaxSize = TextureSizeSetting{
                .Value = static_cast<std::uint32_t>(*integer),
                .Layer = layer,
                .Key = file.Key,
                .Location = location,
            };
            result.SettingsTrace.push_back(*result.EffectiveSettings.MaxSize);
        }
    }
}

void ReadAuthoredSettings(SourceAnalysis& result, const FileRecord& file, const ImporterDescription& importer,
                          const Json& root, std::string_view target, bool preset)
{
    ReadSettings(result, file, importer, Member(root, "settings"), "/settings",
                 preset ? SettingLayer::kPreset : SettingLayer::kAsset, true);
    const auto platforms = root.find("platforms");
    if (platforms == root.end())
    {
        return;
    }
    if (!platforms->is_object())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidSettings, file.Key, "/platforms", "目标覆盖必须为对象");
        return;
    }
    for (const auto& [name, value] : platforms->items())
    {
        const auto path = "/platforms" + (Json::json_pointer{} / name).to_string();
        ReadSettings(result, file, importer, value, path,
                     preset ? SettingLayer::kPresetTarget : SettingLayer::kAssetTarget, name == target);
    }
}

void ApplyPreset(SourceAnalysis& result, const FileRecord& meta, const Json& root, const AnalysisContext& context)
{
    const auto reference = root.find("preset");
    if (reference == root.end())
    {
        return;
    }
    const auto* text = reference->get_ptr<const std::string*>();
    const auto id = text == nullptr ? AssetId{} : ParseAssetId(*text).value_or(AssetId{});
    if (!id.IsValid())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidIdentity, meta.Key, "/preset", "无效的导入预设 ID");
        return;
    }
    result.References.push_back({
        .Target = {.Asset = id},
        .ExpectedKind = AssetKind::kImportPreset,
        .TargetKind = ReferenceTargetKind::kSource,
        .Key = meta.Key,
        .Location = "/preset",
        .Policy = {.Scope = ReferenceScope::kEditorOnly},
    });
    const auto preset = std::ranges::find(context.Presets, id, &SourceAnalysis::Id);
    if (preset == context.Presets.end() || preset->Kind != AssetKind::kImportPreset || !preset->Issues.empty() ||
        std::ranges::find(std::ranges::subrange(std::next(preset), context.Presets.end()), id, &SourceAnalysis::Id) !=
            context.Presets.end())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidSettings, meta.Key, "/preset",
                            "导入预设缺失、无效或有歧义");
        return;
    }
    if (preset->Importer != result.Importer)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kImporterMismatch, meta.Key, "/preset",
                            "导入预设与资产的导入器不符");
        return;
    }
    const auto current = std::ranges::find(context.Files, preset->Key, &FileRecord::Key);
    if (!preset->Preset || preset->Preset->Target != context.Target || current == context.Files.end() ||
        preset->Preset->File != *current)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInputChanged, meta.Key, "/preset",
                            "预设求值不属于本轮输入或目标");
        return;
    }
    if (const auto verified = VerifyAssetInput(*current); !verified)
    {
        ReportAnalysisIssue(result, verified.error().Category, meta.Key, "/preset", verified.error().Reason);
        return;
    }
    result.AuxiliaryInputs.push_back({.File = preset->Preset->File, .Location = "/preset"});
    if (preset->EffectiveSettings.MaxSize)
    {
        result.EffectiveSettings.MaxSize = preset->EffectiveSettings.MaxSize;
        result.SettingsTrace.append_range(preset->SettingsTrace);
    }
}

void ComputeSettings(SourceAnalysis& result, const FileRecord& meta, const Json& root,
                     const ImporterDescription& importer, const AnalysisContext& context)
{
    if (importer.DefaultMaxSize)
    {
        result.EffectiveSettings.MaxSize = TextureSizeSetting{
            .Value = *importer.DefaultMaxSize,
            .Layer = SettingLayer::kImporter,
            .Key = std::string(importer.Name),
            .Location = "/maxSize",
        };
        result.SettingsTrace.push_back(*result.EffectiveSettings.MaxSize);
    }
    const auto project = std::ranges::find(context.ProjectSettings, importer.Name, &ProjectImportSettings::Importer);
    if (project != context.ProjectSettings.end())
    {
        auto size = project->Settings.MaxSize;
        if (size)
        {
            size->Layer = SettingLayer::kProject;
            result.SettingsTrace.push_back(*size);
            result.EffectiveSettings.MaxSize = std::move(size);
        }
    }
    ApplyPreset(result, meta, root, context);
    ReadAuthoredSettings(result, meta, importer, root, context.Target, false);
    const auto& size = result.EffectiveSettings.MaxSize;
    if (size && (importer.Kind != AssetKind::kTexture || size->Value == 0 ||
                 (context.MaxTextureSize && size->Value > *context.MaxTextureSize)))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidSettings, size->Key, size->Location,
                            "有效纹理尺寸不符合导入器或目标约束");
    }
}

std::string_view KindName(AssetKind kind)
{
    switch (kind)
    {
    case AssetKind::kMesh:
        return "Mesh";
    case AssetKind::kTexture:
        return "Texture";
    default:
        return {};
    }
}

void ReadProductMap(SourceAnalysis& result, const FileRecord& file, const FileRecord& meta, const Json& root,
                    const ImporterDescription& importer, const AnalysisContext& context,
                    std::vector<ProductDeclaration>& output)
{
    const auto report = [&](std::string_view location, std::string_view reason)
    { ReportAnalysisIssue(result, AssetIssueCategory::kInvalidProductMap, meta.Key, location, reason); };
    const auto& products = Member(root, "products");
    if (!products.is_array())
    {
        report("/products", "多产品导入器需要产品分配表");
        return;
    }
    const auto source = std::ranges::find(context.ImportedProducts, file.Key, &ImportedSourceProducts::File);
    if (source == context.ImportedProducts.end())
    {
        report("/products", "缺少导入器核对过的源对象键");
        return;
    }
    std::set<std::uint32_t> ids;
    std::set<std::string_view> keys;
    for (std::size_t index = 0; index < products.size(); ++index)
    {
        const auto& product = products.at(index);
        const auto path = "/products/" + std::to_string(index);
        const auto id = UnsignedInteger(Member(product, "subId"));
        if (!id || *id == 0 || *id > std::numeric_limits<std::uint32_t>::max() ||
            !ids.insert(static_cast<std::uint32_t>(*id)).second)
        {
            report(path + "/subId", "SubId 必须是唯一的正 32 位整数");
            continue;
        }
        const auto* key = Member(product, "sourceKey").get_ptr<const std::string*>();
        if (key == nullptr || key->empty() || key->contains('\0') || !keys.insert(*key).second)
        {
            report(path + "/sourceKey", "产品必须提供唯一稳定的源对象键");
            continue;
        }
        const auto sourceProduct = std::ranges::find(source->Products, *key, &ImportedSourceProduct::Key);
        if (sourceProduct == source->Products.end())
        {
            report(path + "/sourceKey", "源文件没有此产品对象");
            continue;
        }
        const auto* kind = Member(product, "kind").get_ptr<const std::string*>();
        if (kind == nullptr || *kind != KindName(sourceProduct->Kind) || importer.Kind != sourceProduct->Kind)
        {
            report(path + "/kind", "产品 Kind 与导入器声明不符");
            continue;
        }
        output.push_back({
            .Id = {.Asset = result.Id, .SubId = static_cast<std::uint32_t>(*id)},
            .Kind = sourceProduct->Kind,
            .SourceKey = *key,
        });
    }
    if (keys.size() != source->Products.size() ||
        !std::ranges::all_of(source->Products, [&](const auto& product) { return keys.contains(product.Key); }))
    {
        report("/products", "源对象与产品分配表不一致");
    }
    const auto next = UnsignedInteger(Member(root, "nextSubId"));
    constexpr auto kExhausted = std::uint64_t{1} + std::numeric_limits<std::uint32_t>::max();
    const auto largest = ids.empty() ? 0U : *ids.rbegin();
    if (!next || *next <= largest || *next > kExhausted)
    {
        report("/nextSubId", "产品计数器必须大于现有 SubId 且不能超过耗尽值");
    }
    else
    {
        result.NextSubId = next;
    }
}

bool ValidEmbeddedBuffer(std::string_view uri, std::uint64_t length)
{
    const auto separator = uri.find(',');
    if (separator == std::string_view::npos || !uri.substr(0, separator).ends_with(";base64"))
    {
        return false;
    }
    auto encoded = uri.substr(separator + 1);
    const auto groups = encoded.size() / 4;
    if (encoded.size() % 4 != 0 || encoded.empty())
    {
        return false;
    }
    const auto padding = static_cast<unsigned>(encoded.ends_with('=')) + static_cast<unsigned>(encoded.ends_with("=="));
    encoded.remove_suffix(padding);
    const auto isBase64 = [](char digit)
    {
        constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        return kAlphabet.contains(digit);
    };
    return length == (groups * 3) - padding && std::ranges::all_of(encoded, isBase64);
}

void ReadBuffer(SourceAnalysis& result, const FileRecord& file, const Json& buffer, const std::string& path,
                std::span<const FileRecord> scannedFiles)
{
    const auto* uri = Member(buffer, "uri").get_ptr<const std::string*>();
    const auto length = UnsignedInteger(Member(buffer, "byteLength"));
    if (!length || *length == 0)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, file.Key, path + "/byteLength",
                            "缓冲长度必须是正整数");
        return;
    }
    const auto location = path + "/uri";
    if (uri != nullptr && uri->starts_with("data:"))
    {
        if (!ValidEmbeddedBuffer(*uri, *length))
        {
            ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, file.Key, location, "无效的内嵌 glTF 缓冲");
        }
        return;
    }
    const auto sourcePath = uri == nullptr ? std::nullopt : asset::DecodeGltfExternalUri(*uri);
    if (!sourcePath || sourcePath->empty() || !asset::detail::IsValidUtf8(*sourcePath) ||
        sourcePath->find_first_of(":;\r\n") != std::string::npos)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidPath, file.Key, location,
                            "glTF 缓冲必须使用本地相对 URI");
        return;
    }
    const fs::path relative{std::u8string(sourcePath->begin(), sourcePath->end())};
    if (relative.has_root_path())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kOutsideRoot, file.Key, location, "glTF 缓冲不能使用绝对路径");
        return;
    }
    const auto mountRelative = file.OriginalPath.parent_path() / relative;
    if (!asset::IsForgeHostBufferPath(file.Root / mountRelative))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidPath, file.Key, location,
                            "外部缓冲路径超过 Forge 宿主上限");
        return;
    }
    auto dependency = ReadAssetInput(file, mountRelative, scannedFiles);
    if (!dependency)
    {
        ReportAnalysisIssue(result, dependency.error().Category, file.Key, location,
                            *uri + "：" + dependency.error().Reason);
        return;
    }
    if (dependency->Length < *length ||
        *length > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, file.Key, location,
                            "外部缓冲短于声明或超过读取范围");
    }
    result.AuxiliaryInputs.push_back({.File = std::move(*dependency), .Location = location});
}
} // namespace

void ReadGltfInputs(SourceAnalysis& result, const FileRecord& file, std::string_view bytes,
                    std::span<const FileRecord> scannedFiles)
{
    const auto root = ReadAnalysisJson(result, file.Key, bytes);
    if (!root)
    {
        return;
    }
    if (!root->is_object() || Member(Member(*root, "asset"), "version") != "2.0")
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kUnsupportedVersion, file.Key, "/asset/version",
                            "需要 glTF 2.0");
        return;
    }
    const auto buffers = root->find("buffers");
    if (buffers == root->end())
    {
        return;
    }
    if (!buffers->is_array())
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidField, file.Key, "/buffers", "缓冲必须为数组");
        return;
    }
    for (std::size_t index = 0; index < buffers->size(); ++index)
    {
        ReadBuffer(result, file, buffers->at(index), "/buffers/" + std::to_string(index), scannedFiles);
    }
}

void AnalyzeImportPreset(SourceAnalysis& result, const FileRecord& file, const Json& root,
                         const AnalysisContext& context)
{
    result.Preset = PresetObservation{.File = file, .Target = std::string(context.Target)};
    if (root.contains("preset"))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidSettings, file.Key, "/preset", "导入预设不能继承预设");
    }
    if (const auto* importer = ReadImporter(result, file, root, context))
    {
        ReadAuthoredSettings(result, file, *importer, root, context.Target, true);
    }
}

void AnalyzeExternal(SourceAnalysis& result, const FileRecord& file, const AnalysisContext& context)
{
    result.Kind = file.Key.ends_with(".gltf") ? AssetKind::kMesh : AssetKind::kTexture;
    const auto meta = std::ranges::find(context.Files, file.PairedKey, &FileRecord::Key);
    if (meta == context.Files.end() || meta->Role != FileRole::kSidecar || meta->PairedKey != file.Key)
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kMissingSidecar, file.Key, {}, "缺少已扫描的伴随文件");
        return;
    }
    result.AuxiliaryInputs.push_back({.File = *meta, .Location = {}});
    const auto metadata = ReadAssetInput(*meta, scene::kMaxSceneSourceBytes);
    if (!metadata)
    {
        result.Issues.push_back(metadata.error());
        return;
    }
    const auto root = ReadAnalysisJson(result, meta->Key, *metadata);
    if (!root || !ReadSourceHeader(result, *meta, *root, 1))
    {
        return;
    }
    const auto* importer = ReadImporter(result, *meta, *root, context);
    if (importer == nullptr)
    {
        return;
    }
    if (importer->Kind != result.Kind || !file.Key.ends_with(importer->SourceSuffix))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kImporterMismatch, meta->Key, "/importer",
                            "导入器与源文件类型不符");
        return;
    }
    ComputeSettings(result, *meta, *root, *importer, context);
    std::vector<ProductDeclaration> products;
    if (importer->HasPrimary)
    {
        products.push_back({.Id = {.Asset = result.Id}, .Kind = importer->Kind, .SourceKey = {}});
    }
    if (importer->UsesProductMap)
    {
        ReadProductMap(result, file, *meta, *root, *importer, context, products);
    }
    else if (root->contains("products") || root->contains("nextSubId"))
    {
        ReportAnalysisIssue(result, AssetIssueCategory::kInvalidProductMap, meta->Key,
                            root->contains("products") ? "/products" : "/nextSubId", "导入器不提供子产品分配表");
    }
    if (result.Kind == AssetKind::kMesh)
    {
        const auto bytes = ReadAssetInput(file, scene::kMaxSceneSourceBytes);
        if (bytes)
        {
            ReadGltfInputs(result, file, *bytes, context.Files);
        }
        else
        {
            result.Issues.push_back(bytes.error());
        }
    }
    else if (const auto verified = VerifyAssetInput(file); !verified)
    {
        result.Issues.push_back(verified.error());
    }
    if (result.Issues.empty())
    {
        std::ranges::sort(products, {}, &ProductDeclaration::Id);
        result.Products = std::move(products);
    }
}
} // namespace pg::asset_tools::detail
