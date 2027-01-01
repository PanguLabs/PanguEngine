#include "RenderDefaults.h"
#include <AssetIdentity.h>
#include <AuthorPolicy.h>
#include <AuthorProject.h>
#include <Deployment/Catalog.h>
#include <Deployment/Entry.h>
#include <expected>
#include <nlohmann/json_fwd.hpp>
#include <string>
#include <utility>

namespace pg::build
{
std::expected<void, std::string> ResolveRenderDefaults(const nlohmann::json& policy, RenderDefaults& result)
{
    const auto parsed = asset_tools::author::ReadRenderDefaults(policy);
    if (!parsed)
    {
        return std::unexpected(parsed.error().Location + " " + parsed.error().Reason);
    }
    return MakeDeploymentDefaults(*parsed, result);
}

std::expected<void, std::string> MakeDeploymentDefaults(const asset_tools::AuthorRenderDefaults& policy,
                                                        RenderDefaults& result)
{
    const auto key = [](asset_tools::ProductId id)
    { return deployment::ProductKey{.Asset = asset_tools::FormatAssetId(id.Asset), .SubId = id.SubId}; };
    RenderDefaults defaults;
    for (const auto& [name, id] : policy.Roles)
    {
        defaults.Roles.emplace(name, key(id));
    }
    for (const auto& id : policy.OptionalTextures)
    {
        defaults.OptionalTextures.emplace(key(id));
    }
    if (!defaults.Roles.empty() || !defaults.OptionalTextures.empty())
    {
        if (!deployment::ValidateRenderDefaults(defaults))
        {
            return std::unexpected("/renderDefaults 角色重复、缺少基色或存在替代循环");
        }
    }
    result = std::move(defaults);
    return {};
}
} // namespace pg::build
