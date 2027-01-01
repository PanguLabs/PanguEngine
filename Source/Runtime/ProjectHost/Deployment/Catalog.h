#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::deployment
{
enum class DeploymentErrorCode : std::uint8_t
{
    kLimit,
    kSyntax,
    kDuplicate,
    kField,
    kIdentity,
    kVersion,
    kPath,
    kConflict,
};

struct DeploymentError
{
    DeploymentErrorCode Code{};
    std::string Field;
    std::string Member;
};

template <class T>
using Checked = std::expected<T, DeploymentError>;

enum class DeploymentBound : std::uint8_t
{
    kBytes,
    kRecords,
    kDependencies,
    kStringBytes,
    kDepth,
};

inline constexpr std::size_t kMaxDeploymentBytes = std::size_t{64} * 1024U * 1024U;
inline constexpr std::size_t kMaxDeploymentRecords = 262144;
inline constexpr std::size_t kMaxCatalogDependencies = 1048576;
inline constexpr std::size_t kMaxDeploymentStringBytes = 4096;
inline constexpr std::size_t kMaxDeploymentDepth = 16;
inline constexpr std::uint32_t kCatalogVersion = 1;
inline constexpr std::string_view kCatalogName = "Catalog.json";
inline constexpr std::string_view kInputIndexName = "Input/Index.json";

struct Identity
{
    std::string ProjectId;
    std::string Target;

    bool operator==(const Identity&) const = default;
};

struct ProductKey
{
    std::string Asset;
    std::uint32_t SubId{};

    auto operator<=>(const ProductKey&) const = default;
};

struct CatalogDependency
{
    ProductKey Id;
    std::string Kind;
    std::string Load;
    std::string Location;
    std::string Scope;
    std::optional<std::string> Provider;
};

struct CatalogProduct
{
    ProductKey Id;
    std::string Kind;
    std::string Encoding;
    std::uint32_t EncodingVersion{};
    std::string Member;
    std::optional<std::string> Key;
    std::vector<CatalogDependency> Dependencies;
    std::vector<std::string> Tags;
};

struct CatalogMember
{
    std::string Name;
    std::uint64_t Size{};
    std::string Sha256;
    std::string Storage{"file"};
};

struct Catalog
{
    deployment::Identity Identity;
    std::string Owner;
    std::vector<CatalogProduct> Products;
    std::vector<CatalogMember> Members;
};

// 复用入口和部署描述的读写上限。调用方标明受限字段。
[[nodiscard]] Checked<void> CheckDeploymentBound(DeploymentBound bound, std::size_t value, std::string_view field);
[[nodiscard]] Checked<void> ValidateCatalog(const Catalog& catalog, const Identity& expected);
[[nodiscard]] Checked<Catalog> DecodeCatalog(std::span<const std::byte> bytes, const Identity& expected);
} // namespace pg::deployment
