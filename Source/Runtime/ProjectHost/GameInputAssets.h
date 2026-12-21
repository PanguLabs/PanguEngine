#pragma once
#include <InputAssets.h>
#include <functional>

namespace pg::project
{
struct ProjectSelection;
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error);
[[nodiscard]] Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error,
                                                         const std::function<void(std::string_view)>& onRead);
} // namespace pg::project
