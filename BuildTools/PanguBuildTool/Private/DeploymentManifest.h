#pragma once

#include "NativeFramework.h"

#include <AssetCookPlan.h>
#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::build
{
inline constexpr std::string_view kDeploymentManifestName = "deployment.json";
inline constexpr std::string_view kBatchEvidenceName = "inputs.json";

enum class MemberCategory : std::uint8_t
{
    kProduct,
    kInputIndex,
    kCatalog,
    kRaw,
    kEntry,
    kBinary,
    kModule,
    kSupportLibrary,
    kShader,
    kGpuConfig,
    kPathStatement,
    kConfig,
};

struct DeploymentMember
{
    std::string Source;
    std::string Owner;
    MemberCategory Category{};
    std::string Path;
    std::uint64_t Length{};
    std::string Sha256;
    bool Native{};
};

struct DeploymentManifest
{
    deployment::Identity Identity;
    std::string Batch;
    std::filesystem::path PayloadRoot;
    deployment::Layout Layout{};
    asset_tools::CookMode Strategy{};
    deployment::Entry Entry;
    std::map<std::string, std::string, std::less<>> CatalogHashes;
    std::string CatalogSetHash;
    std::string InputManifestHash;
    std::uint64_t InputManifestLength{};
    std::vector<DeploymentMember> Members;
    std::vector<NativeFrameworkLayout> NativeFrameworks;
    std::map<std::string, asset_tools::RawCookDecision, std::less<>> RawDecisions;
};

[[nodiscard]] std::string StageCompiledRoot(deployment::Layout layout, std::string_view batch);
[[nodiscard]] bool IsSupportCategory(MemberCategory category);
[[nodiscard]] std::string CatalogSetHash(std::span<const deployment::CatalogBinding> catalogs);
[[nodiscard]] ddc::Result<void> CheckDeploymentMembers(std::span<const DeploymentMember> members);
[[nodiscard]] ddc::Result<deployment::Bytes> EncodeDeploymentManifest(const DeploymentManifest& manifest);
[[nodiscard]] ddc::Result<DeploymentManifest> DecodeDeploymentManifest(std::span<const std::byte> bytes,
                                                                       const deployment::Identity& identity);
} // namespace pg::build
