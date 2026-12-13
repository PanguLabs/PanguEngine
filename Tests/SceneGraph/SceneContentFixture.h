#pragma once

#include <SceneContentTypes.h>

namespace pg::scene::test
{
inline constexpr AssetId kSceneAsset{.High = 0x123456789abcdef0, .Low = 1};
inline constexpr AssetId kPrefabAsset{.High = 0, .Low = 2};
inline constexpr PlacementId kLeft{.High = 0, .Low = 3};
inline constexpr PlacementId kRight{.High = 0, .Low = 4};
inline constexpr PlacementId kNested{.High = 0, .Low = 5};
inline constexpr NodeId kEngine{.High = 0, .Low = 6};
inline constexpr NodeId kBridge{.High = 0, .Low = 7};
inline constexpr NodeId kReplacement{.High = 0, .Low = 8};
inline constexpr ComponentId kComponent{.High = 0, .Low = 9};
inline constexpr FieldId kColor{.High = 0, .Low = 10};
inline constexpr FieldId kConnection{.High = 0, .Low = 11};
inline constexpr ValueTypeId kColorType{.High = 0, .Low = 12};
inline constexpr ValueTypeId kReferenceType{.High = 0, .Low = 13};
} // namespace pg::scene::test
