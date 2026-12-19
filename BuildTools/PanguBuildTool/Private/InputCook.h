#pragma once

#include <InputMapping.h>
#include <expected>
#include <filesystem>
#include <string>

namespace pg::build
{
struct InputCookRequest
{
    std::filesystem::path Project;
    input::MappingId Id;
    std::filesystem::path Output;
    std::filesystem::path Depfile;
    std::filesystem::path RegistrationDependency{};
};

[[nodiscard]] std::expected<void, std::string> CookInput(const InputCookRequest& request);
[[nodiscard]] std::expected<void, std::string> BuildInputIndex(const std::filesystem::path& project,
                                                               const std::filesystem::path& root,
                                                               const std::filesystem::path& output);
} // namespace pg::build
