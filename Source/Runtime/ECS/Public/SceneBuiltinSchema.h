#pragma once

#include <SceneContentTypes.h>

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
