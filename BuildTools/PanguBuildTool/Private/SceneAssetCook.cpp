#include "BuiltinRecipes.h"
#include "Deployment/RecipeEnvelope.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetRegistry.h>

#include "SceneRecipeCodec.h"
#include <SceneContentTypes.h>

#include <cstddef>
#include <expected>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using Json = nlohmann::json;

constexpr auto kMagic = deployment::recipe::kSceneMagic;
constexpr auto kVersion = deployment::recipe::kVersion;

using SceneSites = std::map<scene::FieldKey, const PlannedReference*>;

[[nodiscard]] bool MatchField(const scene::FieldKey& field, const scene::ResourceKey& token, const Json& resources,
                              SceneSites& expected, std::size_t index)
{
    const auto found = expected.find(field);
    if (found == expected.end() || index >= resources.size() || token.Value != std::to_string(index) ||
        !detail::MatchesResourceDescriptor(resources.at(index), *found->second))
    {
        return false;
    }
    expected.erase(found);
    return true;
}

[[nodiscard]] bool MatchSites(const scene::SceneRecipe& recipe, const Json& resources, SceneSites expected)
{
    std::size_t index{};
    for (const auto& instance : recipe.Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            auto object = node.Key;
            object.Placements = instance.Placement;
            object.Placements.append_range(node.Key.Placements);
            for (const auto& component : node.Components)
            {
                for (const auto& field : component.Fields)
                {
                    const auto* token = std::get_if<scene::ResourceKey>(&field.Data);
                    if (token != nullptr &&
                        !MatchField({.Object = object, .Component = component.Id, .Field = field.Id}, *token, resources,
                                    expected, index++))
                    {
                        return false;
                    }
                }
            }
        }
    }
    return expected.empty() && index == resources.size();
}
} // namespace

Result<Bytes> EncodeSceneAsset(const BuildTask& task)
{
    const auto scene = ComposeBuildScene(task);
    if (!scene)
    {
        return std::unexpected(scene.error());
    }
    const auto ordinary = scene::detail::EncodeSceneRecipe(scene->Recipe);
    if (!ordinary)
    {
        return detail::RecipeError(task.SourceKey, "无法编码场景 Recipe", ordinary.error().Path);
    }
    // 场景字段存有令牌，令牌是资源表下标，按实际生效的实例、节点、组件和字段顺序编号。
    Json resources = Json::array();
    for (const auto& resource : scene->Resources)
    {
        resources.push_back(detail::ResourceDescriptor(resource.Reference));
    }
    const auto wire = Json::to_cbor(Json::array({kMagic, kVersion, *ordinary, std::move(resources)}));
    const auto bytes = std::as_bytes(std::span(wire));
    return Bytes(bytes.begin(), bytes.end());
}

namespace detail
{
Result<void> ValidateSceneAsset(const BuildTask& task, std::span<const std::byte> bytes)
{
    if (task.Outputs.size() != 1U || task.Registry() == nullptr)
    {
        return RecipeError(task.SourceKey, "场景任务缺少唯一输出或 Registry 快照");
    }
    const auto& output = task.Outputs.front();
    if (output.Kind != AssetKind::kScene || output.Id.SubId != 0U ||
        !task.Registry()->MatchesCookReferences(output.Id, output.References))
    {
        return RecipeError(task.SourceKey, "场景输出与 Registry 快照不一致");
    }
    // 每行只含 32 位 SubId、枚举和 32 字符资产 ID，为 CBOR 头部留余量。
    constexpr std::size_t kEnvelopeOverhead = 128;
    constexpr std::size_t kResourceRowMax = 128;
    if (bytes.size() > scene::kMaxSceneRecipeBytes + kEnvelopeOverhead &&
        (bytes.size() - scene::kMaxSceneRecipeBytes - kEnvelopeOverhead - 1U) / kResourceRowMax >=
            output.References.size())
    {
        return RecipeError(task.SourceKey, "场景 Recipe 超过 v1 封套大小限制");
    }
    const auto wire = ReadRecipeEnvelope(bytes, 3);
    if (!wire.is_array() || wire.size() != 4U || wire.at(0) != Json(kMagic) || !wire.at(1).is_number_unsigned() ||
        wire.at(1) != kVersion || !wire.at(2).is_string() || !wire.at(3).is_array() ||
        wire.at(3).size() != output.References.size())
    {
        return RecipeError(task.SourceKey, "无效的场景 Recipe 封套");
    }
    const auto recipe = scene::detail::DecodeSceneRecipe(wire.at(2).get_ref<const std::string&>());
    if (!recipe || recipe->Instances.empty() || recipe->Instances.front().Asset != output.Id.Asset)
    {
        return RecipeError(task.SourceKey, "场景 Recipe 内容或根身份不符合任务");
    }
    SceneSites expected;
    for (const auto& reference : output.References)
    {
        if (reference.Kind == AssetKind::kUnknown ||
            !expected.emplace(reference.Edge.Location.Field, &reference).second)
        {
            return RecipeError(task.SourceKey, "无效或重复的场景资源位置", reference.Edge.Location.Pointer);
        }
    }
    if (!MatchSites(*recipe, wire.at(3), std::move(expected)))
    {
        return RecipeError(task.SourceKey, "场景 Recipe 资源位置或绑定不符合任务");
    }
    return {};
}
} // namespace detail
} // namespace pg::build
