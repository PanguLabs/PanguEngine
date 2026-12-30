#pragma once

#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build
{
enum class StageDirectoryMode : std::uint8_t
{
    kExisting,
    kCreateParents,
    kCreateExclusive,
};

enum class StageRenameMode : std::uint8_t
{
    kExclusive,
    kReplace,
};

enum class StageMember : std::uint8_t
{
    kMissing,
    kFile,
    kDirectory,
};

struct StageRenameResult
{
    bool Durable{};
};

class StageDirectory
{
public:
    [[nodiscard]] static ddc::Result<StageDirectory> Open(const std::filesystem::path& canonical);
    [[nodiscard]] static ddc::Result<StageDirectory> FromSource(const std::filesystem::path& path,
                                                                const deployment::Source& source);
    [[nodiscard]] ddc::Result<StageDirectory> Bind(std::string_view name,
                                                   StageDirectoryMode mode = StageDirectoryMode::kExisting) const;
    [[nodiscard]] ddc::Result<void> Write(std::string_view name, std::span<const std::byte> bytes,
                                          bool executable = false, const std::function<bool()>& afterPrefix = {}) const;
    [[nodiscard]] ddc::Result<StageRenameResult> Rename(std::string_view from, std::string_view to,
                                                        StageRenameMode mode = StageRenameMode::kExclusive) const;
    // 仅执行同卷原子改名，跨卷失败不回退到复制。目录发布始终独占。
    [[nodiscard]] ddc::Result<StageRenameResult> MoveTo(std::string_view from, const StageDirectory& destination,
                                                        std::string_view to, StageMember kind,
                                                        StageRenameMode mode = StageRenameMode::kExclusive) const;
    [[nodiscard]] ddc::Result<StageMember> Inspect(std::string_view name) const;
    [[nodiscard]] ddc::Result<deployment::PhysicalFileIdentity> Identity() const;
    [[nodiscard]] ddc::Result<std::vector<std::string>> RootFiles() const;
    [[nodiscard]] ddc::Result<void> MatchFiles(std::span<const std::string_view> names,
                                               std::span<const std::string_view> requiredDirectories = {}) const;
    [[nodiscard]] const std::filesystem::path& Path() const { return Location; }
    [[nodiscard]] const deployment::Source& Reader() const { return Source; }

private:
    StageDirectory(std::filesystem::path path, deployment::Source source);

    std::filesystem::path Location;
    deployment::Source Source;
};
} // namespace pg::build
