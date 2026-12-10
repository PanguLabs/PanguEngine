#pragma once

#include <PanguPlatform.h>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pg::build::layout
{
struct Request
{
    std::filesystem::path EngineSource;
    std::filesystem::path EngineBuild;
    std::filesystem::path ProjectSource;
    std::filesystem::path ProjectBuild;
    std::string Mode;
    std::string Config;
    std::string Kind;
    std::optional<pg::Platform> TargetPlatform;
};

struct Layout
{
    Request Roots;
    std::filesystem::path CurrentProject;
    std::filesystem::path CurrentContext;
};

[[nodiscard]] std::expected<Layout, std::string> Resolve(const Request& request);
[[nodiscard]] std::expected<std::filesystem::path, std::string>
ResolveConfigRoot(const std::filesystem::path& platformRoot, std::string_view kind, std::string_view mode,
                  std::string_view config);
[[nodiscard]] std::expected<void, std::string> WriteState(const Layout& layout);
[[nodiscard]] std::string ToJson(const Layout& layout);
} // namespace pg::build::layout
