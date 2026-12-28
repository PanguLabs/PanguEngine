#pragma once

#include "Catalog.h"
#include "CatalogSet.h"
#include "FileSource.h"

#include <InputMapping.h>
#include <WindowTypes.h>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::deployment
{
inline constexpr std::string_view kEntryName = "current.json";
inline constexpr std::string_view kBundleRoot = "CompiledAssets";
inline constexpr std::size_t kMaxEntryBytes = std::size_t{4} * 1024U * 1024U;
inline constexpr std::uint32_t kEntryVersion = 1;

enum class Layout : std::uint8_t
{
    kDesktop,
    kBundle,
};

struct CatalogBinding
{
    std::string Owner;
    std::string Provider;
    std::uint32_t Version{kCatalogVersion};
    std::string Path;
    std::uint64_t Size{};
    std::string Sha256;
};

struct Startup
{
    window::Settings Window;
    std::vector<input::MappingId> Mappings;
    std::vector<input::MappingActivation> InitialMappings;
};

struct Entry
{
    deployment::Identity Identity;
    std::string Root;
    std::vector<CatalogBinding> Catalogs;
    InstallMap Install;
    deployment::Startup Startup;
    std::optional<std::uint64_t> Revision;
    std::optional<std::string> InputManifestHash;
};

struct DeploymentView
{
    deployment::Source Source;
    deployment::Entry Entry;
    CatalogIndex Index;
};

[[nodiscard]] bool IsReleaseSegment(std::string_view segment);
[[nodiscard]] std::string CatalogPath(std::size_t ordinal, std::size_t count);
[[nodiscard]] Checked<Bytes> EncodeEntry(const Entry& entry);
[[nodiscard]] Checked<Entry> DecodeEntry(std::span<const std::byte> bytes, const Identity& expected, Layout layout);
[[nodiscard]] Checked<DeploymentView> OpenDeployment(Source source, const Identity& expected, Layout layout);
[[nodiscard]] std::string BlockMemberPath(const CatalogBinding& binding, std::string_view member);
[[nodiscard]] Checked<Bytes> ReadBlock(const DeploymentView& view, const BlockKey& key);
} // namespace pg::deployment
