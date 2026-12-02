#pragma once

#include "PluginDiscovery.h"

#include <string>
#include <string_view>
#include <vector>

namespace pg::build::plugin
{
void AppendQuoted(std::string& output, std::string_view text);
[[nodiscard]] std::string PluginsToJson(const std::vector<PluginEntry>& plugins);
} // namespace pg::build::plugin
