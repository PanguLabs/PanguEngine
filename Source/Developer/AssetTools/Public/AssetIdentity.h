#pragma once

#include <SceneContentTypes.h>

#include <compare>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <variant>

namespace pg::asset_tools
{
using scene::AssetId;

struct ProductId
{
    AssetId Asset;
    // 0 表示主产品，正值表示同一源资产下的子产品。
    std::uint32_t SubId{};

    auto operator<=>(const ProductId&) const = default;
};

enum class AssetIssueCategory : std::uint8_t
{
    kInvalidIdentity,
    kInvalidPath,
    kOutsideRoot,
    kUnreadable,
    kDirectoryCycle,
    kPathCollision,
    kPhysicalAlias,
    kMissingSidecar,
    kOrphanSidecar,
    kInputChanged,
    kInputTooLarge,
    kInvalidDocument,
    kUnsupportedVersion,
    kInvalidField,
    kImporterMismatch,
    kInvalidSettings,
    kInvalidProductMap,
    kDuplicateIdentity,
    kInvalidDomain,
    kForbiddenReference,
    kUnresolvedReference,
    kReferenceKindMismatch,
    kReferenceScopeMismatch,
    kInvalidExternalDeclaration,
    kDependencyCycle,
    kPrefabRecursion,
};

struct AssetIssue
{
    AssetIssueCategory Category{};
    std::string Key;
    std::string Location;
    std::variant<std::monostate, AssetId, ProductId> RelatedIdentity;
    std::string Reason;

    bool operator==(const AssetIssue&) const = default;
};

[[nodiscard]] std::expected<AssetId, AssetIssue> ParseAssetId(std::string_view text);
[[nodiscard]] std::string FormatAssetId(AssetId id);
} // namespace pg::asset_tools
