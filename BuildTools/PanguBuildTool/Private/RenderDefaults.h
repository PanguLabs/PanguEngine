#pragma once
#include <Deployment/Entry.h>
#include <expected>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace pg::build
{
using deployment::RenderDefaults;
[[nodiscard]] std::expected<void, std::string> ResolveRenderDefaults(const nlohmann::json& policy,
                                                                     RenderDefaults& result);
} // namespace pg::build
