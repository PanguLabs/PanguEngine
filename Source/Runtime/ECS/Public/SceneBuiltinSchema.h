#pragma once

#include <SceneContentTypes.h>
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <string>
#include <string_view>
#include <variant>

namespace pg::scene
{
inline constexpr ComponentId kSceneSpatialComponent{.High = 0x70672e7363656e65, .Low = 1};
inline constexpr ComponentId kSceneRenderableComponent{.High = 0x70672e7363656e65, .Low = 2};
inline constexpr ComponentId kSceneReferenceComponent{.High = 0x70672e7363656e65, .Low = 3};

inline constexpr ValueTypeId kSceneAffineType{.High = 0x70672e7363656e65, .Low = 1};
inline constexpr ValueTypeId kSceneResourceKeyType{.High = 0x70672e7363656e65, .Low = 2};
inline constexpr ValueTypeId kSceneEntityReferenceType{.High = 0x70672e7363656e65, .Low = 3};

inline constexpr FieldId kSceneLocalTransformField{.Low = 1};
inline constexpr FieldId kSceneMeshField{.Low = 1};
inline constexpr FieldId kSceneMaterialField{.Low = 2};
inline constexpr FieldId kSceneNullableReferenceField{.Low = 1};
inline constexpr FieldId kSceneRequiredReferenceField{.Low = 2};

// 实例按启动依赖拓扑排序。解码器已验证空放置路径唯一，根不一定排在首位。
[[nodiscard]] inline AssetId SceneRootAsset(const SceneRecipe& recipe)
{
    const auto root = std::ranges::find_if(recipe.Instances,
                                           [](const InstanceRecipe& instance) { return instance.Placement.empty(); });
    return root == recipe.Instances.end() ? AssetId{} : root->Asset;
}

// Stage 与 CPU Loader 按相同顺序消费令牌。内建字段不能通过改写值形态绕过资源校验。
template <std::invocable<ResourceKey&, std::string_view> Visitor>
[[nodiscard]] bool VisitSceneResources(SceneRecipe& recipe, Visitor visit)
{
    std::size_t next{};
    for (auto& instance : recipe.Instances)
    {
        for (auto& node : instance.Nodes)
        {
            for (auto& component : node.Components)
            {
                for (auto& field : component.Fields)
                {
                    auto* token = std::get_if<ResourceKey>(&field.Data);
                    std::string_view expected;
                    if (component.Id == kSceneRenderableComponent &&
                        (field.Id == kSceneMeshField || field.Id == kSceneMaterialField))
                    {
                        if (field.Type != kSceneResourceKeyType || token == nullptr)
                        {
                            return false;
                        }
                        expected = field.Id == kSceneMeshField ? "Mesh" : "Material";
                    }
                    if (token != nullptr && (token->Value != std::to_string(next++) || !visit(*token, expected)))
                    {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

[[nodiscard]] inline FieldSchema BuiltinSceneSchema()
{
    return {
        {
            kSceneSpatialComponent,
            {{kSceneLocalTransformField, {.Type = kSceneAffineType, .Kind = FieldKind::kValue, .TargetComponent = {}}}},
        },
        {
            kSceneRenderableComponent,
            {
                {
                    kSceneMeshField,
                    {
                        .Type = kSceneResourceKeyType,
                        .Kind = FieldKind::kResource,
                        .TargetComponent = {},
                        .MustBePresent = true,
                    },
                },
                {
                    kSceneMaterialField,
                    {
                        .Type = kSceneResourceKeyType,
                        .Kind = FieldKind::kResource,
                        .TargetComponent = {},
                        .MustBePresent = true,
                    },
                },
            },
        },
        {
            kSceneReferenceComponent,
            {
                {
                    kSceneNullableReferenceField,
                    {
                        .Type = kSceneEntityReferenceType,
                        .Kind = FieldKind::kNullableReference,
                        .TargetComponent = kSceneSpatialComponent,
                    },
                },
                {
                    kSceneRequiredReferenceField,
                    {
                        .Type = kSceneEntityReferenceType,
                        .Kind = FieldKind::kRequiredReference,
                        .TargetComponent = kSceneSpatialComponent,
                    },
                },
            },
        },
    };
}
} // namespace pg::scene
