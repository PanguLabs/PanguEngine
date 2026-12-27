#include "BuiltinBuilder.h"
#include "BuiltinRecipes.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetIdentity.h>

#include "DerivedDataKey.h"
#include "InputIndex.h"
#include "InputRecipe.h"
#include "MappingIdentity.h"
#include "MappingJson.h"
#include <InputMapping.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using Json = nlohmann::json;
namespace content = input::content;

constexpr std::string_view kIndexMember = "Input/index.json";
constexpr std::string_view kIndexKey = "input-index";

[[nodiscard]] std::optional<input::MappingId> MappingIdentity(ProductId id)
{
    return id.SubId == 0U ? content::ParseMappingId(FormatAssetId(id.Asset)) : std::nullopt;
}

[[nodiscard]] std::optional<input::MappingId> MappingIdentity(const BuildTask& task)
{
    if (task.Kind != BuildTaskKind::kInputMapping || task.Outputs.size() != 1U)
    {
        return {};
    }
    const auto& output = task.Outputs.front();
    const auto id = MappingIdentity(output.Id);
    if (!id || output.Kind != AssetKind::kInputMapping || output.Member != content::RecipeMember(*id) ||
        !output.References.empty())
    {
        return {};
    }
    return id;
}

[[nodiscard]] Result<content::InputIndex> ReadIndexTask(const BuildTask& task)
{
    if (task.Kind != BuildTaskKind::kInputIndex || task.Outputs.size() != 1U ||
        task.Outputs.front().Id != ProductId{} || task.Outputs.front().Member != kIndexMember ||
        task.KeyInputs.size() != 1U || task.KeyInputs.front().Name != kIndexKey)
    {
        return detail::RecipeError(task.SourceKey, "无效的包级输入索引任务");
    }
    const auto projection = Json::parse(detail::RecipeText(task.KeyInputs.front().Bytes), nullptr, false);
    if (!projection.is_array() || projection.size() != 2U || !projection.at(0).is_array() ||
        !projection.at(1).is_array())
    {
        return detail::RecipeError(task.SourceKey, "无效的输入索引成员投影");
    }
    content::InputIndex index;
    std::set<input::MappingId> available;
    for (const auto& row : projection.at(0))
    {
        if (!row.is_array() || row.size() != 2U || !row.at(0).is_string() || !row.at(1).is_number_unsigned())
        {
            return detail::RecipeError(task.SourceKey, "无效的输入索引成员");
        }
        const auto id = content::ParseMappingId(row.at(0).get_ref<const std::string&>());
        if (!id || (!index.Entries.empty() && index.Entries.back().Id >= *id))
        {
            return detail::RecipeError(task.SourceKey, "输入索引成员身份无效或顺序错误");
        }
        index.Entries.push_back(
            {.Id = *id, .Path = content::RecipeMember(*id), .Digest = row.at(1).get<std::uint64_t>()});
        available.insert(*id);
    }
    if (projection.at(1).size() != task.InitialMappings.size())
    {
        return detail::RecipeError(task.SourceKey, "输入索引初始项与键投影不一致");
    }
    for (const auto& [activation, row] : std::views::zip(task.InitialMappings, projection.at(1)))
    {
        const auto id = MappingIdentity(activation.Id);
        if (!id || available.erase(*id) == 0U ||
            row != Json::array({content::FormatMappingId(*id), activation.Priority}))
        {
            return detail::RecipeError(task.SourceKey, "缺少或重复的初始输入映射");
        }
        index.InitialMappings.push_back({.Id = *id, .Priority = activation.Priority});
    }
    return index;
}

[[nodiscard]] bool EqualEntry(const content::InputIndexEntry& lhs, const content::InputIndexEntry& rhs)
{
    return lhs.Id == rhs.Id && lhs.Path == rhs.Path && lhs.Digest == rhs.Digest;
}

[[nodiscard]] bool EqualActivation(const input::MappingActivation& lhs, const input::MappingActivation& rhs)
{
    return lhs.Id == rhs.Id && lhs.Priority == rhs.Priority;
}

[[nodiscard]] Result<void> ValidateMappingIndex(const BuildTask& task, std::span<const std::byte> bytes)
{
    const auto expected = ReadIndexTask(task);
    if (!expected)
    {
        return std::unexpected(expected.error());
    }
    const auto decoded = content::DecodeInputIndex(detail::RecipeText(bytes));
    if (!decoded || !std::ranges::equal(decoded->Entries, expected->Entries, EqualEntry) ||
        !std::ranges::equal(decoded->InitialMappings, expected->InitialMappings, EqualActivation))
    {
        return detail::RecipeError(task.SourceKey, "输入索引成员或初始项不符合任务");
    }
    return {};
}
} // namespace

Result<Bytes> EncodeMapping(const BuildTask& task)
{
    const auto id = MappingIdentity(task);
    const auto source = std::ranges::find(task.Inputs, task.SourceKey,
                                          [](const BuildInput& input) -> const auto& { return input.File.Key; });
    if (!id || source == task.Inputs.end())
    {
        return detail::RecipeError(task.SourceKey, "缺少输入映射的身份或源文件");
    }
    const auto document = Json::parse(detail::RecipeText(source->Bytes), nullptr, false);
    if (!document.is_object())
    {
        return detail::RecipeError(task.SourceKey, "无效的输入映射文档");
    }
    const auto mapping = content::ReadSourceMappingV2(*id, document);
    if (!mapping)
    {
        return detail::RecipeError(task.SourceKey, mapping.error().Reason, mapping.error().FieldPath);
    }
    auto bytes = content::EncodeRecipe(*mapping);
    if (!bytes)
    {
        return detail::RecipeError(task.SourceKey, bytes.error().Reason, bytes.error().FieldPath);
    }
    return std::move(*bytes);
}

Result<BuildTask> MakeIndexTask(std::span<const BoundProduct> mappings,
                                std::span<const input::MappingActivation> initial)
{
    std::map<input::MappingId, const BoundProduct*> members;
    for (const auto& mapping : mappings)
    {
        const auto id = MappingIdentity(mapping.Id);
        if (!id || mapping.Kind != AssetKind::kInputMapping || !mapping.References.empty() ||
            mapping.Member != content::RecipeMember(*id) || mapping.Purpose != "main" ||
            mapping.Length != mapping.Bytes.size() || mapping.Hash != ddc::HashBytes(mapping.Bytes) ||
            !members.emplace(*id, &mapping).second)
        {
            return detail::RecipeError(mapping.Member, "无效或重复的输入映射成员");
        }
        const auto decoded = content::DecodeRecipe(*id, mapping.Bytes);
        if (!decoded)
        {
            return detail::RecipeError(mapping.Member, decoded.error().Reason, decoded.error().FieldPath);
        }
    }
    BuildTask task;
    task.Kind = BuildTaskKind::kInputIndex;
    task.Owner.Domain = AssetDomain::kProject;
    task.SourceKey = kIndexMember;
    task.Generator = kIndexKey;
    task.AlgorithmVersion = 1;
    BuildOutput output{};
    output.Name = "index";
    output.Format = kIndexKey;
    output.Version = 1;
    output.Member = kIndexMember;
    output.Purpose = "index";
    task.Outputs.push_back(std::move(output));

    auto rows = Json::array();
    for (const auto& [id, member] : members)
    {
        rows.push_back(Json::array({content::FormatMappingId(id), content::RecipeDigest(member->Bytes)}));
    }
    auto activations = Json::array();
    for (const auto& [id, priority] : initial)
    {
        const auto asset = ParseAssetId(content::FormatMappingId(id));
        if (!asset || members.erase(id) == 0U)
        {
            return detail::RecipeError(kIndexMember, "缺少或重复的初始输入映射");
        }
        task.InitialMappings.push_back({.Id = {.Asset = *asset}, .Priority = priority});
        activations.push_back(Json::array({content::FormatMappingId(id), priority}));
    }
    const auto text = Json::array({std::move(rows), std::move(activations)}).dump();
    const auto bytes = std::as_bytes(std::span(text));
    task.KeyInputs.push_back({.Name = std::string(kIndexKey), .Bytes = {bytes.begin(), bytes.end()}});
    return task;
}

Result<Bytes> EncodeMappingIndex(const BuildTask& task)
{
    const auto index = ReadIndexTask(task);
    if (!index)
    {
        return std::unexpected(index.error());
    }
    const auto text = content::EncodeInputIndex(*index);
    const auto bytes = std::as_bytes(std::span(text));
    return Bytes(bytes.begin(), bytes.end());
}

Result<void> ValidateRecipe(const BuildTask& task, std::span<const std::byte> bytes)
{
    switch (task.Kind)
    {
    case BuildTaskKind::kScene:
        return detail::ValidateSceneAsset(task, bytes);
    case BuildTaskKind::kMaterial:
        return detail::ValidateMaterial(task, bytes);
    case BuildTaskKind::kInputMapping:
    {
        const auto id = MappingIdentity(task);
        if (!id)
        {
            return detail::RecipeError(task.SourceKey, "无效的输入映射身份");
        }
        if (const auto decoded = content::DecodeRecipe(*id, bytes); !decoded)
        {
            return detail::RecipeError(task.SourceKey, decoded.error().Reason, decoded.error().FieldPath);
        }
        return {};
    }
    case BuildTaskKind::kInputIndex:
        return ValidateMappingIndex(task, bytes);
    case BuildTaskKind::kMesh:
    case BuildTaskKind::kTexture:
        return detail::RecipeError(task.SourceKey, "此任务不生成内建 Recipe");
    }
    return detail::RecipeError(task.SourceKey, "未知的内建 Recipe 类型");
}
} // namespace pg::build
