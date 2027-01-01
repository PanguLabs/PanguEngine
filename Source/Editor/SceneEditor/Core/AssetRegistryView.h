#pragma once

#include <AssetRegistry.h>
#include <AuthorProject.h>
#include <optional>

namespace pg::editor
{
class AssetRegistryView
{
public:
    [[nodiscard]] asset_tools::RefreshResult Refresh(const asset_tools::ScanRequest& request);
    [[nodiscard]] const asset_tools::RefreshResult& RefreshAuthor(const asset_tools::AuthorProject& project);
    [[nodiscard]] const asset_tools::AuthorProject* Author() const noexcept { return Project ? &*Project : nullptr; }

    [[nodiscard]] const asset_tools::RefreshResult& Disk() const noexcept { return Current; }
    void Invalidate() noexcept { Current.Stale = true; }

private:
    asset_tools::AssetRegistry Registry;
    asset_tools::RefreshResult Current;
    std::optional<asset_tools::AuthorProject> Project;
};
} // namespace pg::editor
