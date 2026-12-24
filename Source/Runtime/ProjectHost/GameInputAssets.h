#pragma once
#include <InputAssets.h>
#include <functional>
#include <string>
#include <string_view>

namespace pg::project
{
struct ProjectSelection;
[[nodiscard]] Result<input::MappingBundle> ReadBundleInput(std::string_view settings, std::string_view assetRoot,
                                                           std::string& diagnostic);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error,
                                                         const std::function<void(std::string_view)>& onRead);
} // namespace pg::project
