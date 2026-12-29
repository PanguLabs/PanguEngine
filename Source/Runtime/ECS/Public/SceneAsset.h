#pragma once
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <PanguECSExport.h>
#include <RegistrationContext.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <string>
#include <string_view>
#include <vector>

namespace pg::ecs
{
struct SceneResource
{
    asset::ProductId Id;
    std::string Kind;
    asset::LoadPolicy Load{};
    asset::LocationPolicy Location{};
    asset::ReferenceScope Scope{};
};
struct PG_ECS_API SceneAsset
{
    scene::SceneRecipe Recipe;
    // ResourceKey 的十进制令牌按生效字段顺序索引此表，重复引用不合并。
    std::vector<SceneResource> Resources;
};
[[nodiscard]] PG_ECS_API Status RegisterSceneLoader(module::RegistrationContext& context) noexcept;
} // namespace pg::ecs
namespace pg::asset
{
template <>
struct AssetType<ecs::SceneAsset>
{
    static constexpr std::string_view kKind = "Scene";
};
} // namespace pg::asset
