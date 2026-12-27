#pragma once

#include "BuiltinBuilder.h"
#include <AssetBuildTask.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <DerivedDataCache.h>

#include <InputMapping.h>
#include <cstddef>
#include <expected>
#include <nlohmann/json_fwd.hpp>
#include <span>
#include <string>
#include <string_view>

namespace pg::build
{
using asset_tools::BuildTask;
using asset_tools::Result;
using ddc::Bytes;

[[nodiscard]] Result<Bytes> EncodeSceneAsset(const BuildTask& task);
[[nodiscard]] Result<Bytes> EncodeMaterial(const BuildTask& task);
[[nodiscard]] Result<Bytes> EncodeMapping(const BuildTask& task);
[[nodiscard]] Result<BuildTask> MakeIndexTask(std::span<const BoundProduct> mappings,
                                              std::span<const input::MappingActivation> initial);
[[nodiscard]] Result<Bytes> EncodeMappingIndex(const BuildTask& task);
[[nodiscard]] Result<void> ValidateRecipe(const BuildTask& task, std::span<const std::byte> bytes);

namespace detail
{
[[nodiscard]] inline std::unexpected<asset_tools::AssetIssue> RecipeError(std::string_view key, std::string_view reason,
                                                                          std::string_view location = {})
{
    return std::unexpected(asset_tools::AssetIssue{
        .Category = asset_tools::AssetIssueCategory::kInvalidDocument,
        .Key = std::string(key),
        .Location = std::string(location),
        .RelatedIdentity = {},
        .Reason = std::string(reason),
    });
}

[[nodiscard]] inline std::string_view RecipeText(std::span<const std::byte> bytes)
{
    // char 可以观察字节的对象表示。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[nodiscard]] nlohmann::json ReadRecipeEnvelope(std::span<const std::byte> bytes, std::size_t maxDepth);
[[nodiscard]] nlohmann::json ResourceDescriptor(const asset_tools::PlannedReference& reference);
[[nodiscard]] bool MatchesResourceDescriptor(const nlohmann::json& row, const asset_tools::PlannedReference& reference);
[[nodiscard]] Result<void> ValidateSceneAsset(const BuildTask& task, std::span<const std::byte> bytes);
[[nodiscard]] Result<void> ValidateMaterial(const BuildTask& task, std::span<const std::byte> bytes);
} // namespace detail
} // namespace pg::build
