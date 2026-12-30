#include "RenderDefaults.h"
#include "BuiltinCookCommand.h"
#include <AssetIdentity.h>
#include <Deployment/Catalog.h>
#include <Deployment/Entry.h>
#include <algorithm>
#include <cstdint>
#include <expected>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>

namespace pg::build
{
namespace
{
using namespace cook_request;
[[nodiscard]] std::optional<deployment::ProductKey> ReadKey(const Json& value)
{
    const auto asset = asset_tools::ParseAssetId(String(value.is_object() ? Field(value, "asset") : value));
    const auto& sub = Field(value, "subId");
    if (!asset || (value.is_object() && value.size() != (value.contains("subId") ? 2U : 1U)) ||
        (value.contains("subId") &&
         (!sub.is_number_unsigned() || !std::in_range<std::uint32_t>(sub.get<std::uint64_t>()))))
    {
        return std::nullopt;
    }
    return deployment::ProductKey{
        .Asset = asset_tools::FormatAssetId(*asset),
        .SubId = value.contains("subId") ? sub.get<std::uint32_t>() : 0U,
    };
}
} // namespace

std::expected<void, std::string> ResolveRenderDefaults(const cook_request::Json& policy, RenderDefaults& result)
{
    using namespace cook_request;
    const auto& consumers = Field(policy, "consumers");
    const auto& overrides = Field(policy, "overrides");
    const auto& optional = Field(policy, "optionalTextures");
    if (!policy.is_object() || (policy.contains("consumers") && !consumers.is_array()) ||
        (policy.contains("overrides") && !overrides.is_object()) ||
        (policy.contains("optionalTextures") && !optional.is_array()) ||
        std::ranges::any_of(
            policy.items(), [](const auto& item)
            { return item.key() != "consumers" && item.key() != "overrides" && item.key() != "optionalTextures"; }))
    {
        return std::unexpected("/renderDefaults 需要消费者数组、覆盖对象和可选纹理数组");
    }
    RenderDefaults defaults;
    for (const auto& consumer : consumers)
    {
        const auto role = std::ranges::find(deployment::kRenderRoles, String(consumer), &deployment::RenderRole::Name);
        if (role == deployment::kRenderRoles.end() ||
            !defaults.Roles.emplace(role->Name, deployment::ProductKey{.Asset = std::string(role->EngineAsset)}).second)
        {
            return std::unexpected("/renderDefaults/consumers 未知或重复的角色");
        }
    }
    for (const auto& [name, value] : overrides.items())
    {
        auto key = ReadKey(value);
        const auto selected = defaults.Roles.find(name);
        if (!key || selected == defaults.Roles.end() ||
            std::ranges::contains(deployment::kRenderRoles, key->Asset, &deployment::RenderRole::EngineAsset))
        {
            return std::unexpected("/renderDefaults/overrides 只能为已启用角色指定项目产品");
        }
        selected->second = std::move(*key);
    }
    for (const auto& value : optional)
    {
        auto key = ReadKey(value);
        if (!key || !defaults.OptionalTextures.insert(std::move(*key)).second)
        {
            return std::unexpected("/renderDefaults/optionalTextures 无效或重复的产品");
        }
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
