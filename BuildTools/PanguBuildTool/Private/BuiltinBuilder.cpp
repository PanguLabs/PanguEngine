#include "BuiltinBuilder.h"

#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <functional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
using namespace asset_tools;
namespace fs = std::filesystem;

[[nodiscard]] std::unexpected<ddc::Error> Invalid(ddc::ErrorStage stage, std::string_view key, std::string_view reason)
{
    return std::unexpected(ddc::Error{.Stage = stage, .Key = std::string(key), .Reason = std::string(reason)});
}

[[nodiscard]] AssetKind ProductKind(BuildTaskKind kind)
{
    switch (kind)
    {
    case BuildTaskKind::kScene:
        return AssetKind::kScene;
    case BuildTaskKind::kMaterial:
        return AssetKind::kMaterial;
    case BuildTaskKind::kInputMapping:
        return AssetKind::kInputMapping;
    case BuildTaskKind::kMesh:
        return AssetKind::kMesh;
    case BuildTaskKind::kTexture:
        return AssetKind::kTexture;
    case BuildTaskKind::kInputIndex:
        return AssetKind::kUnknown;
    }
    return AssetKind::kUnknown;
}

[[nodiscard]] bool ValidFormat(BuildTaskKind kind, std::string_view format)
{
    switch (kind)
    {
    case BuildTaskKind::kScene:
        return format == "scene-recipe";
    case BuildTaskKind::kMaterial:
        return format == "material-recipe";
    case BuildTaskKind::kInputMapping:
        return format == "input-recipe";
    case BuildTaskKind::kInputIndex:
        return format == "input-index";
    case BuildTaskKind::kMesh:
        return format == "geometry-tf";
    case BuildTaskKind::kTexture:
        return format == "dds" || format == "ktx";
    }
    return false;
}

[[nodiscard]] bool ValidMember(std::string_view member)
{
    if (member.empty() || member.contains("//") || member.contains('\\') || member.contains('\0') ||
        !asset::detail::IsValidUtf8(member))
    {
        return false;
    }
    const fs::path path{std::u8string(member.begin(), member.end())};
    return !path.has_root_path() && fs::path{path.lexically_normal()} == path && AssetPathUtf8(path) == member &&
           std::ranges::all_of(path, asset::detail::IsPortableAssetComponent);
}

[[nodiscard]] bool ValidProduct(const BuildTask& task, const BuildOutput& output)
{
    if (task.Kind == BuildTaskKind::kInputIndex)
    {
        return !output.Id.Asset.IsValid() && output.Id.SubId == 0 && output.References.empty() &&
               output.Member == "Input/index.json" && output.Name == "index" && output.Purpose == "index";
    }
    const auto* registry = task.Registry();
    if (registry == nullptr || !registry->MatchesCookReferences(output.Id, output.References) ||
        !output.Id.Asset.IsValid() || output.Purpose != "main")
    {
        return false;
    }
    const auto products = registry->FindProduct(output.Id);
    if (products.size() != 1U || products.front().Declaration->Kind != output.Kind ||
        products.front().Source->Analysis.Key != task.SourceKey)
    {
        return false;
    }
    const auto& sourceKey = products.front().Declaration->SourceKey;
    if (output.Id.SubId == 0 ? output.Name != "main" : (sourceKey.empty() || output.Name != "part/" + sourceKey))
    {
        return false;
    }
    const auto source = registry->FindFile(task.SourceKey);
    return source.size() == 1U && output.Member == BuildProductMember(output.Kind, output.Id, *source.front());
}

[[nodiscard]] ddc::Result<std::vector<ddc::ValueSpec>> OutputSpecs(const BuildTask& task)
{
    if (task.Outputs.empty() || (task.Kind == BuildTaskKind::kInputIndex && task.Outputs.size() != 1U))
    {
        return Invalid(ddc::ErrorStage::kValidate, task.SourceKey, "缺少生成器输出槽");
    }
    std::set<ProductId> ids;
    std::set<std::u32string> members;
    std::set<std::string_view> names;
    std::vector<ddc::ValueSpec> values;
    values.reserve(task.Outputs.size());
    for (const auto& output : task.Outputs)
    {
        if (output.Kind != ProductKind(task.Kind) || !ValidFormat(task.Kind, output.Format) || output.Version != 1 ||
            !ValidProduct(task, output) || !ids.insert(output.Id).second || !names.insert(output.Name).second ||
            !ValidMember(output.Member) ||
            !members.insert(FoldAssetPath(fs::path{std::u8string(output.Member.begin(), output.Member.end())})).second)
        {
            return Invalid(ddc::ErrorStage::kValidate, task.SourceKey, "输出身份、依赖、编码或成员路径不符合声明");
        }
        values.push_back({.Name = output.Name, .Format = output.Format, .Version = output.Version});
    }
    return values;
}

[[nodiscard]] ddc::Result<void> ValidateValues(std::span<const ddc::ValueSpec> expected,
                                               std::span<const ddc::Value> values, std::string_view key)
{
    if (!std::ranges::equal(expected, values, {}, std::identity{}, &ddc::Value::Spec) ||
        std::ranges::any_of(values,
                            [](const ddc::Value& value) { return value.Data.empty() || !value.Metadata.empty(); }))
    {
        return Invalid(ddc::ErrorStage::kValidate, key, "缓存值集合或编码与当前输出槽不一致");
    }
    return {};
}

void AddEmbeddedReferences(ddc::KeyInputs& key, const BuildTask& task)
{
    for (const auto& output : task.Outputs)
    {
        const auto prefix = output.Name + "/";
        key.Parameters.push_back({.Name = prefix + "asset", .Value = FormatAssetId(output.Id.Asset)});
        key.Parameters.push_back({.Name = prefix + "subId", .Value = std::to_string(output.Id.SubId)});
        for (std::size_t index{}; index < output.References.size(); ++index)
        {
            const auto& reference = output.References.at(index);
            const auto& id = std::get<ProductId>(reference.Edge.To);
            const auto& policy = reference.Edge.Policy;
            const auto name = prefix + "reference/" + std::to_string(index) + "/";
            key.Parameters.push_back({.Name = name + "asset", .Value = FormatAssetId(id.Asset)});
            key.Parameters.push_back({.Name = name + "subId", .Value = std::to_string(id.SubId)});
            key.Parameters.push_back(
                {.Name = name + "kind", .Value = std::to_string(std::to_underlying(reference.Kind))});
            key.Parameters.push_back({.Name = name + "load", .Value = std::to_string(std::to_underlying(policy.Load))});
            key.Parameters.push_back(
                {.Name = name + "location", .Value = std::to_string(std::to_underlying(policy.Location))});
            key.Parameters.push_back(
                {.Name = name + "scope", .Value = std::to_string(std::to_underlying(policy.Scope))});
        }
    }
}
} // namespace

ddc::Result<ddc::Request> DescribeTask(const asset_tools::BuildTask& task)
{
    auto values = OutputSpecs(task);
    if (!values)
    {
        return std::unexpected(std::move(values.error()));
    }
    if (task.KeyInputs.empty() ||
        (task.Kind == BuildTaskKind::kTexture &&
         (task.TextureMaxSize == 0 ||
          task.Outputs.front().Format != (task.Target == "Android" || task.Target == "iOS" ? "ktx" : "dds"))))
    {
        return Invalid(ddc::ErrorStage::kMakeBuildKey, task.SourceKey, "缺少键输入或生效的纹理转换参数");
    }
    ddc::KeyInputs key{.Generator = task.Generator, .AlgorithmVersion = task.AlgorithmVersion, .Values = *values};
    if (!task.Fingerprint.empty())
    {
        key.Parameters.push_back({.Name = "tool", .Value = task.Fingerprint});
    }
    for (const auto& input : task.KeyInputs)
    {
        key.Inputs.push_back({.Name = input.Name, .Hash = ddc::HashBytes(input.Bytes)});
    }
    switch (task.Kind)
    {
    case BuildTaskKind::kMaterial:
        AddEmbeddedReferences(key, task);
        break;
    case BuildTaskKind::kTexture:
        key.TargetParameters.push_back({.Name = "maxSize", .Value = std::to_string(task.TextureMaxSize)});
        break;
    case BuildTaskKind::kMesh:
        if (!task.MeshSettings.empty())
        {
            key.TargetParameters.push_back({.Name = "settings", .Value = task.MeshSettings});
        }
        break;
    case BuildTaskKind::kScene:
    case BuildTaskKind::kInputMapping:
    case BuildTaskKind::kInputIndex:
        break;
    }
    auto buildKey = ddc::MakeBuildKey(key);
    if (!buildKey)
    {
        return std::unexpected(std::move(buildKey.error()));
    }
    return ddc::Request{
        .Key = *buildKey,
        .ExpectedValues = *values,
        .Validate = [specs = std::move(*values), source = task.SourceKey](std::span<const ddc::Value> actual)
        { return ValidateValues(specs, actual, source); },
    };
}

ddc::Result<std::vector<BoundProduct>> BindProducts(const asset_tools::BuildTask& task, const ddc::Lease& lease)
{
    const auto request = DescribeTask(task);
    if (!request)
    {
        return std::unexpected(request.error());
    }
    if (request->Key != lease.Key())
    {
        return Invalid(ddc::ErrorStage::kValidate, task.SourceKey, "结果租约不属于当前构建键");
    }
    const auto values = lease.Values();
    if (auto valid = request->Validate(values); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    std::vector<ddc::InputDigest> originalInputs;
    originalInputs.reserve(task.Inputs.size());
    for (const auto& input : task.Inputs)
    {
        originalInputs.push_back({.Name = input.File.Key, .Hash = ddc::HashBytes(input.Bytes)});
    }
    std::ranges::sort(originalInputs, {}, &ddc::InputDigest::Name);
    std::vector<BoundProduct> products;
    products.reserve(values.size());
    for (const auto& [output, value] : std::views::zip(task.Outputs, values))
    {
        products.push_back({
            .Owner = task.Owner,
            .Id = output.Id,
            .Kind = output.Kind,
            .References = output.References,
            .Member = output.Member,
            .Purpose = output.Purpose,
            .Format = output.Format,
            .Version = output.Version,
            .Length = value.Data.size(),
            .Hash = ddc::HashBytes(value.Data),
            .Bytes = value.Data,
            .BuildKey = request->Key,
            .OriginalInputs = originalInputs,
            .Snapshot = task.GetRegistrySnapshot(),
        });
    }
    return products;
}
} // namespace pg::build
