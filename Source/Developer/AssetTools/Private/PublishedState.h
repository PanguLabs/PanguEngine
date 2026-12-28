#pragma once

#include <AssetCookSession.h>
#include <filesystem>
#include <optional>

namespace pg::asset_tools::detail
{
[[nodiscard]] std::optional<PublishedPair> ReadPublishedState(const std::filesystem::path& directory,
                                                              const std::filesystem::path& root,
                                                              const PublicationIdentity& identity,
                                                              const PublishedPair& actual);
[[nodiscard]] Result<void> WritePublishedState(const std::filesystem::path& directory,
                                               const std::filesystem::path& root, const PublicationIdentity& identity,
                                               const PublishedPair& pair);
} // namespace pg::asset_tools::detail
