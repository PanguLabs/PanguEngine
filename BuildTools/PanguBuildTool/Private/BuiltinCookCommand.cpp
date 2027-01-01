#include "BuiltinCookCommand.h"

#include "BuiltinCook.h"
#include "CookCandidate.h"
#include "ForgeCook.h"
#include "PathEncoding.h"
#include "RenderDefaults.h"
#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorPolicy.h>
#include <AuthorProject.h>
#include <Deployment/Entry.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build
{
namespace cook_request
{
namespace fs = std::filesystem;
using namespace asset_tools;

fs::path Utf8Path(std::string_view value) { return author::Utf8Path(value); }
Json ParseRequest(std::string_view text) { return author::ParseRequest(text); }

[[nodiscard]] std::optional<std::string> ReadRequest(const fs::path& path)
{
    constexpr std::uintmax_t kMaxRequestBytes = 1024UZ * 1024UZ;
    std::error_code error;
    const auto size = fs::file_size(path, error);
    if (error || size == 0 || size > kMaxRequestBytes)
    {
        return std::nullopt;
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    std::ifstream stream(path, std::ios::binary);
    if (!stream.read(text.data(), static_cast<std::streamsize>(text.size())) ||
        stream.peek() != std::char_traits<char>::eof())
    {
        return std::nullopt;
    }
    return text;
}

const Json& Field(const Json& row, std::string_view key) { return author::Field(row, key); }
std::string_view String(const Json& row) { return author::String(row); }
fs::path Path(const Json& row, std::string_view key, const fs::path& base) { return author::Path(row, key, base); }
bool ReadBool(const Json& row, std::string_view key, bool& output) { return author::ReadBool(row, key, output); }
std::optional<AssetDomain> ReadDomain(std::string_view name) { return author::ReadDomain(name); }
std::optional<AssetScope> ReadScope(const Json& row) { return author::ReadScope(row); }

namespace
{
[[nodiscard]] bool ReadCache(const Json& row, ddc::CacheOptions& options)
{
    const auto mode = String(Field(row, "mode"));
    if (mode == "disabled")
    {
        options.Mode = ddc::CacheMode::kDisabled;
    }
    else if (mode == "readOnly")
    {
        options.Mode = ddc::CacheMode::kReadOnly;
    }
    else if (mode == "readWrite")
    {
        options.Mode = ddc::CacheMode::kReadWrite;
    }
    else if (mode == "verify")
    {
        options.Mode = ddc::CacheMode::kVerify;
    }
    else
    {
        return false;
    }
    for (const auto& [name, value] : {
             std::pair{"minFreeBytes", &options.MinFreeBytes},
             std::pair{"maxSizeBytes", &options.MaxSizeBytes},
             std::pair{"temporaryBudgetBytes", &options.TemporaryBudgetBytes},
             std::pair{"quarantineBudgetBytes", &options.QuarantineBudgetBytes},
         })
    {
        if (row.contains(name))
        {
            const auto& field = Field(row, name);
            if (!field.is_number_unsigned())
            {
                return false;
            }
            *value = field.get<std::uint64_t>();
        }
    }
    return ReadBool(row, "autoCleanup", options.AutoCleanup);
}

[[nodiscard]] ddc::Result<ForgeTools> ReadTools(const Json& row, const fs::path& base)
{
    if (row.is_object() && row.empty())
    {
        return ForgeTools{};
    }
    const auto asset = Path(row, "assetTool", base);
    const auto converter = Path(row, "converter", base);
    const auto patch = Path(row, "patch", base);
    if (asset.empty() || converter.empty() || patch.empty())
    {
        return std::unexpected(ddc::Error{
            .Stage = ddc::ErrorStage::kMakeBuildKey,
            .Key = "/tools",
            .Reason = "需要 assetTool、converter 和 patch",
        });
    }
    return LoadForgeTools(asset, converter, patch);
}

struct RequestStorage
{
    std::optional<AuthorProject> Author;
    std::optional<RenderDefaults> Render;
};

[[nodiscard]] std::expected<BuiltinCookRequest, std::string> DecodeRequest(const Json& root, RequestStorage& storage,
                                                                           const fs::path& base = {})
{
    const auto target = String(Field(root, "target"));
    auto request = BuiltinCookRequest{
        .Settings = {.Target = std::string(target)},
        .EngineRoot = Path(root, "engineRoot", base),
        .ProjectRoot = Path(root, "projectRoot", base),
        .BuildRoot = Path(root, "buildRoot", base),
        .Destination = Path(root, "destination", base),
        .RetainCandidate = true,
    };
    if (request.EngineRoot.empty() || request.ProjectRoot.empty() || request.BuildRoot.empty() ||
        request.Destination.empty() || target.empty())
    {
        return std::unexpected("需要 /engineRoot、/projectRoot、/buildRoot、/destination 和 /target");
    }
    if (!detail::IsBuiltinCookTarget(target))
    {
        return std::unexpected("/target 需要 Windows、Linux、macOS、Android 或 iOS");
    }
    auto policy = author::Decoder::Decode(root, base, target, request.ProjectRoot);
    if (!policy)
    {
        return std::unexpected(policy.error().Location + " " + policy.error().Reason);
    }
    storage.Author.emplace(std::move(*policy));
    request.Scan = storage.Author->Scan();
    request.Selection = storage.Author->Selection();
    request.Selection.Mode = CookMode::kShipping;
    if (root.contains("renderDefaults"))
    {
        RenderDefaults selected;
        if (auto status = MakeDeploymentDefaults(storage.Author->RenderDefaults(), selected); !status)
        {
            return std::unexpected(std::move(status.error()));
        }
        for (const auto& [name, key] : selected.Roles)
        {
            if (std::ranges::contains(deployment::kRenderRoles, key.Asset, &deployment::RenderRole::EngineAsset))
            {
                const auto mount = std::ranges::find(request.Scan.Mounts, "/Engine", &AssetMount::VirtualPrefix);
                std::error_code error;
                if (mount == request.Scan.Mounts.end() ||
                    !fs::equivalent(mount->PhysicalRoot, request.EngineRoot / "Assets", error) || error ||
                    !std::ranges::any_of(request.Scan.Analysis.Domains->Owners,
                                         [&](const auto& owner)
                                         {
                                             return owner.Owner.Domain == AssetDomain::kEngine &&
                                                    owner.Owner.Id == mount->Owner && owner.Enabled && !owner.Dlc;
                                         }))
                {
                    return std::unexpected("/renderDefaults/" + name +
                                           " 需要 Engine 域显式挂载 /Engine 到 EngineRoot/Assets");
                }
            }
        }
        if (!selected.Roles.empty())
        {
            storage.Render = std::move(selected);
        }
    }
    const auto& cache = Field(root, "cache");
    if (!ReadCache(cache, request.Cache))
    {
        return std::unexpected("/cache 需要有效的缓存模式和预算");
    }
    const auto domain = ddc::ResolveDomain(
        {.Type = ddc::DomainType::kNativeProject, .BuildRoot = request.BuildRoot, .Checkout = request.ProjectRoot});
    if (!domain)
    {
        return std::unexpected("/projectRoot " + domain.error().Reason);
    }
    auto database = Path(cache, "analysisDirectory", base);
    if (database.empty() && cache.contains("analysisDirectory"))
    {
        return std::unexpected("/cache/analysisDirectory 需要有效的路径");
    }
    if (database.empty())
    {
        database = request.BuildRoot / "AssetDatabase" / domain->Directory.filename();
    }
    else if (!base.empty())
    {
        database /= domain->Directory.filename();
    }
    request.Scan.Cache = {.Directory = std::move(database), .Access = AssetCacheAccess::kBuildToolWrite};
    auto tools = ReadTools(Field(root, "tools"), base);
    if (!tools)
    {
        return std::unexpected("/tools " + tools.error().Key + " " + plugin::PathToUtf8(tools.error().Path) + " " +
                               tools.error().Reason);
    }
    request.Forge = std::move(*tools);
    return request;
}

[[nodiscard]] Json ToJson(const CookReport& report, const fs::path& candidate)
{
    auto keys = Json::array();
    for (const auto& [id, key] : report.TaskKeys)
    {
        keys.push_back({{"source", id.SourceKey}, {"generator", id.Generator}, {"key", key.ToHex()}});
    }
    auto encoded = Json::array();
    for (const auto& id : report.Encoded)
    {
        encoded.push_back({{"source", id.SourceKey}, {"generator", id.Generator}});
    }
    auto hashes = Json::object();
    for (const auto& [member, hash] : report.ChunkHashes)
    {
        hashes.emplace(member, hash.ToHex());
    }
    const auto bytes = [](std::optional<std::uint64_t> value) -> Json { return value ? Json(*value) : Json(nullptr); };
    const auto failure = [](const std::optional<ddc::Error>& error) -> Json
    { return error ? Json{{"path", plugin::PathToUtf8(error->Path)}, {"reason", error->Reason}} : Json(nullptr); };
    return {
        {"engineDomainOccupiedBytes", bytes(report.EngineDomainOccupiedBytes)},
        {"projectDomainOccupiedBytes", bytes(report.ProjectDomainOccupiedBytes)},
        {"engineInventoryFailure", failure(report.EngineInventoryFailure)},
        {"projectInventoryFailure", failure(report.ProjectInventoryFailure)},
        {"candidate", plugin::PathToUtf8(candidate, true)},
        {"contentHash", report.ContentHash.ToHex()},
        {"inputManifestHash", report.InputManifestHash.ToHex()},
        {"taskKeys", std::move(keys)},
        {"encoded", std::move(encoded)},
        {"chunkHashes", std::move(hashes)},
        {"converterStarts", report.ConverterStarts},
        {"validations", report.Validations},
        {"taskHits", report.TaskHits},
        {"casBytesWritten", report.CasBytesWritten},
        {"casBytesReused", report.CasBytesReused},
        {"cacheDegradations", report.CacheDegradations},
    };
}
} // namespace

ddc::Result<void> WithCookRequest(const Json& root, const fs::path& source, const CookRequestSink& accept)
{
    RequestStorage storage;
    auto request = DecodeRequest(root, storage, source.parent_path());
    if (!request)
    {
        return std::unexpected(ddc::Error{
            .Stage = ddc::ErrorStage::kValidate,
            .Path = source,
            .Reason = std::move(request.error()),
        });
    }
    return accept(std::move(*request), std::move(storage.Render));
}
} // namespace cook_request

int RunBuiltinCook(std::span<const std::string_view> args)
{
    using namespace cook_request;
    if (args.size() != 2 || args.front() != "--request" || args.back().empty())
    {
        std::cerr << "Usage: PanguBuildTool cook-builtin --request <request.json>\n";
        return 2;
    }
    const auto path = Utf8Path(args.back());
    const auto text = ReadRequest(path);
    if (!text)
    {
        std::cerr << args.back() << " 无法读取请求文件\n";
        return 2;
    }
    const auto root = ParseRequest(*text);
    RequestStorage storage;
    const auto request = DecodeRequest(root, storage);
    if (!request)
    {
        std::cerr << args.back() << " " << request.error() << '\n';
        return 2;
    }
    fs::path candidatePath;
    const auto result = CookBuiltin(*request,
                                    [&](const Candidate& candidate) -> ddc::Result<void>
                                    {
                                        if (ReadRequest(path) != text)
                                        {
                                            return std::unexpected(ddc::Error{
                                                .Stage = ddc::ErrorStage::kValidate,
                                                .Path = path,
                                                .Reason = "Cook 期间请求文件发生变化",
                                            });
                                        }
                                        candidatePath = candidate.Directory();
                                        return {};
                                    });
    if (!result)
    {
        const auto& error = result.error();
        std::cerr << args.back() << " " << error.Key << " " << plugin::PathToUtf8(error.Path) << " " << error.Reason
                  << '\n';
        return 1;
    }
    std::cout << ToJson(*result, candidatePath).dump() << '\n';
    return 0;
}
} // namespace pg::build
