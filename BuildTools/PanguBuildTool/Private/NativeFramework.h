#pragma once

#include <DerivedDataKey.h>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build
{
class StageDirectory;
struct DeploymentMember;

struct NativeFrameworkSource
{
    std::filesystem::path Source;
    std::string Path;
};

struct NativeFrameworkLink
{
    std::string Path;
    std::string Target;

    bool operator==(const NativeFrameworkLink&) const = default;
};

// 普通文件仍由批次的支持文件清单封印。链接只出现在最终原生 Framework。
struct NativeFrameworkLayout
{
    std::string Path;
    std::vector<std::string> Directories;
    std::vector<NativeFrameworkLink> Links;
    std::vector<std::string> Executables;

    bool operator==(const NativeFrameworkLayout&) const = default;
};

struct NativeFrameworkSnapshot
{
    NativeFrameworkLayout Layout;
    std::vector<std::string> Files;
};

[[nodiscard]] std::string_view FrameworkMember(std::string_view path, std::string_view framework);
[[nodiscard]] const NativeFrameworkLayout* FindNativeFramework(std::span<const NativeFrameworkLayout> frameworks,
                                                               std::string_view member);
[[nodiscard]] ddc::Result<void> CheckNativeFrameworks(std::span<const NativeFrameworkLayout> frameworks,
                                                      std::span<const DeploymentMember> members);
[[nodiscard]] ddc::Result<NativeFrameworkSnapshot> ScanNativeFramework(const StageDirectory& directory,
                                                                       std::string_view name);
[[nodiscard]] ddc::Result<void> InstallNativeFrameworkLayout(const StageDirectory& directory,
                                                             const NativeFrameworkLayout& framework);
} // namespace pg::build
