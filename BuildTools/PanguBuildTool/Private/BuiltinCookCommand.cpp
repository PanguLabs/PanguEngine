#include "BuiltinCookCommand.h"

#include "BuiltinCook.h"
#include "CookCandidate.h"
#include "ForgeCook.h"
#include "MappingIdentity.h"
#include "PathEncoding.h"
#include "RenderDefaults.h"
#include "SceneDocumentCodec.h"
#include <Deployment/Entry.h>
#include <algorithm>
#include <set>

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetFileSystem.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <InputMapping.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build
{
namespace cook_request
{
namespace fs = std::filesystem;
using namespace asset_tools;

[[nodiscard]] fs::path Utf8Path(std::string_view value) { return fs::path{std::u8string(value.begin(), value.end())}; }

Json ParseRequest(std::string_view text)
{
    // DOM 默认后值覆盖前值，策略重复字段须在丢失信息之前拒绝。
    std::vector<std::set<std::string>> keys;
    bool duplicate{};
    auto parsed = Json::parse(
        text,
        [&](int, Json::parse_event_t event, Json& value)
        {
            if (event == Json::parse_event_t::object_start)
            {
                keys.emplace_back();
            }
            else if (event == Json::parse_event_t::object_end)
            {
                keys.pop_back();
            }
            else if (event == Json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)
            {
                duplicate = true;
            }
            return true;
        },
        false);
    return duplicate ? Json{} : std::move(parsed);
}

[[nodiscard]] std::optional<std::string> ReadRequest(const fs::path& path)
{
    constexpr std::uintmax_t kMaxRequestBytes = 1024U * 1024U;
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

[[nodiscard]] const Json& Field(const Json& row, std::string_view key)
{
    static const Json kMissing;
    const auto found = row.find(key);
    return found == row.end() ? kMissing : *found;
}

[[nodiscard]] std::string_view String(const Json& row)
{
    const auto* value = row.get_ptr<const std::string*>();
    return value != nullptr && value->find('\0') == std::string::npos ? std::string_view(*value) : std::string_view{};
}

fs::path Path(const Json& row, std::string_view key, const fs::path& base)
{
    auto path = Utf8Path(String(Field(row, key)));
    if (base.empty() || path.empty() || path.is_absolute())
    {
        return path;
    }
    return path.has_root_path() ? fs::path{} : base / path;
}

namespace
{
[[nodiscard]] bool ReadStrings(const Json& row, std::string_view key, std::vector<std::string_view>& output)
{
    if (!row.contains(key))
    {
        return true;
    }
    const auto& values = Field(row, key);
    if (!values.is_array())
    {
        return false;
    }
    for (const auto& entry : values)
    {
        const auto text = String(entry);
        if (text.empty())
        {
            return false;
        }
        output.push_back(text);
    }
    return true;
}

[[nodiscard]] bool ReadIds(const Json& row, std::string_view key, std::vector<ProductId>& output)
{
    const auto& values = Field(row, key);
    if (!values.is_array())
    {
        return false;
    }
    for (const auto& entry : values)
    {
        const auto id = ParseAssetId(String(entry.is_object() ? Field(entry, "asset") : entry));
        const auto& subId = Field(entry, "subId");
        if (!id ||
            (entry.contains("subId") &&
             (!subId.is_number_unsigned() || subId.get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())))
        {
            return false;
        }
        output.push_back({.Asset = *id, .SubId = entry.contains("subId") ? subId.get<std::uint32_t>() : 0U});
    }
    return true;
}
} // namespace

[[nodiscard]] bool ReadBool(const Json& row, std::string_view key, bool& output)
{
    if (!row.contains(key))
    {
        return true;
    }
    const auto* value = Field(row, key).get_ptr<const bool*>();
    if (value == nullptr)
    {
        return false;
    }
    output = *value;
    return true;
}

[[nodiscard]] std::optional<AssetDomain> ReadDomain(std::string_view name)
{
    if (name == "Engine")
    {
        return AssetDomain::kEngine;
    }
    if (name == "EnginePlugin")
    {
        return AssetDomain::kEnginePlugin;
    }
    if (name == "Project")
    {
        return AssetDomain::kProject;
    }
    if (name == "ProjectPlugin")
    {
        return AssetDomain::kProjectPlugin;
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<AssetScope> ReadScope(const Json& row)
{
    if (!row.contains("scope"))
    {
        return AssetScope::kAll;
    }
    const auto name = String(Field(row, "scope"));
    if (name == "Runtime")
    {
        return AssetScope::kRuntime;
    }
    if (name == "Editor")
    {
        return AssetScope::kEditor;
    }
    if (name == "Tool")
    {
        return AssetScope::kTool;
    }
    if (name == "All")
    {
        return AssetScope::kAll;
    }
    return std::nullopt;
}

namespace
{
[[nodiscard]] bool ReadMounts(const Json& values, std::vector<AssetMount>& output, const fs::path& base)
{
    if (!values.is_array() || values.empty())
    {
        return false;
    }
    for (const auto& row : values)
    {
        const auto prefix = String(Field(row, "virtualPrefix"));
        const auto owner = String(Field(row, "owner"));
        auto path = Path(row, "physicalRoot", base);
        const auto scope = ReadScope(row);
        if (prefix.empty() || owner.empty() || path.empty() || !scope)
        {
            return false;
        }
        AssetMount mount{.VirtualPrefix = std::string(prefix),
                         .PhysicalRoot = std::move(path),
                         .Owner = std::string(owner),
                         .Scope = *scope};
        if (const auto& delivery = Field(row, "delivery"); row.contains("delivery"))
        {
            const auto provider = String(Field(delivery, "providerPluginId"));
            bool dlc{};
            if (!delivery.is_object() || !ReadBool(delivery, "dlc", dlc))
            {
                return false;
            }
            mount.Delivery = AssetMountDelivery{.ProviderPluginId = std::string(provider), .Dlc = dlc};
        }
        output.push_back(std::move(mount));
    }
    return true;
}

[[nodiscard]] bool ReadDependencies(const Json& row, std::vector<AssetDomainDependency>& output)
{
    if (!row.contains("dependencies"))
    {
        return true;
    }
    const auto& values = Field(row, "dependencies");
    if (!values.is_array())
    {
        return false;
    }
    for (const auto& value : values)
    {
        const auto id = String(Field(value, "id"));
        const auto domain = ReadDomain(String(Field(value, "domain")));
        const auto requirement = String(Field(value, "requirement"));
        if (id.empty() || !domain || (requirement != "Required" && requirement != "Optional"))
        {
            return false;
        }
        output.push_back({.Target = {.Domain = *domain, .Id = id},
                          .Requirement = requirement == "Required" ? AssetDependencyRequirement::kRequired
                                                                   : AssetDependencyRequirement::kOptional});
    }
    return true;
}

[[nodiscard]] bool ReadOwners(const Json& values, std::vector<std::vector<AssetDomainDependency>>& dependencies,
                              std::vector<AssetOwnerPolicy>& output)
{
    if (!values.is_array() || values.empty())
    {
        return false;
    }
    dependencies.reserve(values.size());
    for (const auto& row : values)
    {
        const auto id = String(Field(row, "id"));
        const auto domain = ReadDomain(String(Field(row, "domain")));
        if (id.empty() || !domain || !ReadDependencies(row, dependencies.emplace_back()))
        {
            return false;
        }
        AssetOwnerPolicy owner{.Owner = {.Domain = *domain, .Id = id},
                               .DeclarationKey = String(Field(row, "declarationKey")),
                               .Dependencies = dependencies.back()};
        if (!ReadBool(row, "enabled", owner.Enabled) || !ReadBool(row, "reusable", owner.Reusable) ||
            !ReadBool(row, "dlc", owner.Dlc))
        {
            return false;
        }
        output.push_back(owner);
    }
    return true;
}

[[nodiscard]] bool ReadInitialMappings(const Json& values, std::vector<input::MappingActivation>& output)
{
    if (!values.is_array())
    {
        return false;
    }
    for (const auto& row : values)
    {
        const auto id = input::content::ParseMappingId(String(Field(row, "id")));
        const auto& priority = Field(row, "priority");
        if (!id || !priority.is_number_integer() ||
            (priority.is_number_unsigned() &&
             priority.get<std::uint64_t>() > std::numeric_limits<std::int32_t>::max()) ||
            !std::in_range<std::int32_t>(priority.get<std::int64_t>()))
        {
            return false;
        }
        output.push_back({.Id = *id, .Priority = priority.get<std::int32_t>()});
    }
    return true;
}

struct RuleStorage
{
    std::vector<std::string_view> Directories;
    std::vector<CookTag> Tags;
    std::vector<std::string_view> Plugins;

    [[nodiscard]] CookRules View() const { return {.Directories = Directories, .Tags = Tags, .Plugins = Plugins}; }
};

[[nodiscard]] bool ReadRules(const Json& row, std::string_view prefix, RuleStorage& storage)
{
    std::vector<std::string_view> tags;
    if (!ReadStrings(row, std::string(prefix) + "Directories", storage.Directories) ||
        !ReadStrings(row, std::string(prefix) + "Tags", tags) ||
        !ReadStrings(row, prefix == "alwaysCook" ? "plugins" : "excludePlugins", storage.Plugins))
    {
        return false;
    }
    for (const auto tag : tags)
    {
        storage.Tags.push_back({.Tag = tag});
    }
    return true;
}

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
    for (const auto& [name, value] :
         {std::pair{"minFreeBytes", &options.MinFreeBytes}, std::pair{"maxSizeBytes", &options.MaxSizeBytes},
          std::pair{"temporaryBudgetBytes", &options.TemporaryBudgetBytes},
          std::pair{"quarantineBudgetBytes", &options.QuarantineBudgetBytes}})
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
            .Stage = ddc::ErrorStage::kMakeBuildKey, .Key = "/tools", .Reason = "需要 assetTool、converter 和 patch"});
    }
    return LoadForgeTools(asset, converter, patch);
}

struct RequestStorage
{
    std::optional<scene::FieldSchema> Schema;
    std::optional<FileRecord> SchemaInput;
    std::vector<AssetMount> Mounts;
    std::vector<std::vector<AssetDomainDependency>> Dependencies;
    std::vector<AssetOwnerPolicy> Owners;
    AssetDomainInputs Domains;
    std::vector<input::MappingActivation> InitialMappings;
    std::vector<ProductId> Roots;
    std::vector<ProductId> Defaults;
    std::optional<RenderDefaults> Render;
    RuleStorage Always;
    RuleStorage Exclude;
};

[[nodiscard]] std::expected<void, std::string> ReadSchema(std::string_view key, RequestStorage& storage)
{
    const AssetMount* selected{};
    for (const auto& mount : storage.Mounts)
    {
        if (key.starts_with(mount.VirtualPrefix + "/") &&
            (selected == nullptr || selected->VirtualPrefix.size() < mount.VirtualPrefix.size()))
        {
            selected = &mount;
        }
    }
    if (selected == nullptr)
    {
        return std::unexpected("/sceneSchema 必须是已挂载的虚拟键");
    }
    const auto tail = key.substr(selected->VirtualPrefix.size() + 1);
    const auto relative = Utf8Path(tail);
    std::error_code error;
    const auto root = fs::canonical(selected->PhysicalRoot, error);
    if (error || !HasPortableAssetPath(relative) || relative.lexically_normal() != relative ||
        AssetPathUtf8(relative) != tail)
    {
        return std::unexpected("/sceneSchema 路径无效");
    }
    const auto directory = asset_tools::detail::OpenRoot(root);
    if (!directory)
    {
        return std::unexpected("/sceneSchema " + directory.error().message());
    }
    const FileRecord anchor{
        .MountPrefix = selected->VirtualPrefix,
        .Root = root,
        .RootIdentity = (*directory)->Identity,
    };
    auto file = ReadAssetInput(anchor, relative);
    if (!file)
    {
        return std::unexpected("/sceneSchema " + file.error().Key + " " + file.error().Reason);
    }
    const auto bytes = ReadAssetInput(*file, scene::kMaxSceneSourceBytes);
    if (!bytes)
    {
        return std::unexpected("/sceneSchema " + bytes.error().Reason);
    }
    auto schema = scene::detail::DecodeSceneSchema(*bytes);
    if (!schema)
    {
        return std::unexpected("/sceneSchema " + std::string(key) + " " + schema.error().Path + " 无效的项目 Schema");
    }
    storage.Schema = std::move(*schema);
    storage.SchemaInput = std::move(*file);
    return {};
}

[[nodiscard]] std::expected<BuiltinCookRequest, std::string> DecodeRequest(const Json& root, RequestStorage& storage,
                                                                           const fs::path& base = {})
{
    const auto& version = Field(root, "version");
    if (!version.is_number_unsigned() || version.get<std::uint64_t>() != 1)
    {
        return std::unexpected("/version 需要受支持的请求版本 1");
    }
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
    if (!ReadMounts(Field(root, "mounts"), storage.Mounts, base))
    {
        return std::unexpected("/mounts 需要有效的虚拟前缀、物理根及 Owner");
    }
    if (!ReadOwners(Field(root, "owners"), storage.Dependencies, storage.Owners))
    {
        return std::unexpected("/owners 需要有效的域、Owner ID 和依赖");
    }
    if (!ReadInitialMappings(Field(root, "initialMappings"), storage.InitialMappings))
    {
        return std::unexpected("/initialMappings 需要有效的映射 ID 和优先级");
    }
    const auto& cook = Field(root, "cook");
    if (!ReadIds(cook, "roots", storage.Roots) ||
        (cook.contains("defaults") && !ReadIds(cook, "defaults", storage.Defaults)) ||
        !ReadRules(cook, "alwaysCook", storage.Always) || !ReadRules(cook, "exclude", storage.Exclude))
    {
        return std::unexpected("/cook 需要有效的入口、默认资源及选择规则");
    }
    if (root.contains("renderDefaults"))
    {
        RenderDefaults selected;
        if (auto status = ResolveRenderDefaults(root.at("renderDefaults"), selected); !status)
        {
            return std::unexpected(std::move(status.error()));
        }
        for (const auto& [name, key] : selected.Roles)
        {
            if (std::ranges::contains(deployment::kRenderRoles, key.Asset, &deployment::RenderRole::EngineAsset))
            {
                const auto mount = std::ranges::find(storage.Mounts, "/Engine", &AssetMount::VirtualPrefix);
                std::error_code error;
                if (mount == storage.Mounts.end() ||
                    !fs::equivalent(mount->PhysicalRoot, request.EngineRoot / "Assets", error) || error ||
                    !std::ranges::any_of(storage.Owners,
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
            const ProductId id{.Asset = *ParseAssetId(key.Asset), .SubId = key.SubId};
            if (!std::ranges::contains(storage.Defaults, id))
            {
                storage.Defaults.push_back(id);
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
    storage.Domains.Owners = storage.Owners;
    request.Scan = {
        .Mounts = storage.Mounts,
        .Analysis = {.InitialMappings = storage.InitialMappings, .Target = target, .Domains = &storage.Domains},
        .Cache = {.Directory = std::move(database), .Access = AssetCacheAccess::kBuildToolWrite}};
    if (root.contains("sceneSchema"))
    {
        if (auto loaded = ReadSchema(String(Field(root, "sceneSchema")), storage); !loaded)
        {
            return std::unexpected(loaded.error());
        }
        request.Scan.Analysis.SceneSchema = &*storage.Schema;
        request.Scan.Analysis.SceneSchemaInput = &*storage.SchemaInput;
    }
    request.Selection = {.Roots = storage.Roots,
                         .DefaultResources = storage.Defaults,
                         .AlwaysCook = storage.Always.View(),
                         .Exclude = storage.Exclude.View(),
                         .Mode = CookMode::kShipping};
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
                                            return std::unexpected(ddc::Error{.Stage = ddc::ErrorStage::kValidate,
                                                                              .Path = path,
                                                                              .Reason = "Cook 期间请求文件发生变化"});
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
