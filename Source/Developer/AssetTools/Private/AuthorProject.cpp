#include <AuthorProject.h>

#include "AssetFileSystem.h"
#include "AuthorPolicy.h"
#include "MappingIdentity.h"
#include "SceneDocumentCodec.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <ContentSha256.h>
#include <InputMapping.h>
#include <RenderRoles.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <toml++/toml.h> // IWYU pragma: keep
#include <utility>
#include <vector>

namespace pg::asset_tools
{
namespace fs = std::filesystem;
namespace author
{
namespace
{
constexpr std::size_t kMaxRequestBytes = 1024UZ * 1024UZ;

[[nodiscard]] std::unexpected<AssetIssue> Fail(std::string_view location, std::string reason,
                                               AssetIssueCategory category = AssetIssueCategory::kInvalidField,
                                               std::string key = "/AssetStage.json")
{
    return std::unexpected(AssetIssue{
        .Category = category,
        .Key = std::move(key),
        .Location = std::string(location),
        .RelatedIdentity = {},
        .Reason = std::move(reason),
    });
}
} // namespace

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

[[nodiscard]] const Json& Field(const Json& row, std::string_view key)
{
    static const Json kMissing;
    const auto found = row.find(key);
    return found == row.end() ? kMissing : *found;
}

[[nodiscard]] std::string_view String(const Json& row)
{
    const auto* value = row.get_ptr<const std::string*>();
    return value != nullptr && !value->contains('\0') ? std::string_view(*value) : std::string_view{};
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
        AssetMount mount{
            .VirtualPrefix = std::string(prefix),
            .PhysicalRoot = std::move(path),
            .Owner = std::string(owner),
            .Scope = *scope,
            .Delivery = {},
        };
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
        output.push_back({
            .Target = {.Domain = *domain, .Id = id},
            .Requirement = requirement == "Required" ? AssetDependencyRequirement::kRequired
                                                     : AssetDependencyRequirement::kOptional,
        });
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
        AssetOwnerPolicy owner{
            .Owner = {.Domain = *domain, .Id = id},
            .DeclarationKey = String(Field(row, "declarationKey")),
            .Dependencies = dependencies.back(),
        };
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

} // namespace

// 所有 string_view 均指向同一不可变 DOM。策略按共享所有权传递，移动 AuthorProject 不改变存储地址。
struct Policy
{
    std::vector<FileRecord> Inputs;
    Json Document;
    AssetId Id;
    fs::path Project;
    std::string Target;
    AssetCacheOptions Cache;
    AuthorRenderDefaults Render;
    std::optional<scene::FieldSchema> Schema;
    std::optional<FileRecord> SchemaInput;
    std::vector<AssetMount> Mounts;
    std::vector<std::vector<AssetDomainDependency>> Dependencies;
    std::vector<AssetOwnerPolicy> Owners;
    AssetDomainInputs Domains;
    std::vector<input::MappingActivation> InitialMappings;
    std::vector<ProductId> Roots;
    std::vector<ProductId> Defaults;
    RuleStorage Always;
    RuleStorage Exclude;
};

namespace
{
[[nodiscard]] std::expected<void, std::string> ReadSchema(std::string_view key, Policy& storage)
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
        return std::unexpected("必须是已挂载的虚拟键");
    }
    const auto tail = key.substr(selected->VirtualPrefix.size() + 1);
    const auto relative = Utf8Path(tail);
    const auto& root = selected->PhysicalRoot;
    if (!HasPortableAssetPath(relative) || relative.lexically_normal() != relative || AssetPathUtf8(relative) != tail)
    {
        return std::unexpected("路径无效");
    }
    const auto directory = asset_tools::detail::OpenRoot(root);
    if (!directory)
    {
        return std::unexpected(directory.error().message());
    }
    FileRecord anchor{};
    anchor.MountPrefix = selected->VirtualPrefix;
    anchor.Root = root;
    anchor.RootIdentity = (*directory)->Identity;
    auto file = ReadAssetInput(anchor, relative);
    if (!file)
    {
        return std::unexpected(file.error().Key + " " + file.error().Reason);
    }
    const auto bytes = ReadAssetInput(*file, scene::kMaxSceneSourceBytes);
    if (!bytes)
    {
        return std::unexpected(bytes.error().Reason);
    }
    auto schema = scene::detail::DecodeSceneSchema(*bytes);
    if (!schema)
    {
        return std::unexpected(std::string(key) + " " + schema.error().Path + " 无效的项目 Schema");
    }
    storage.Schema = std::move(*schema);
    storage.SchemaInput = std::move(*file);
    return {};
}

[[nodiscard]] std::optional<ProductId> ReadKey(const Json& value)
{
    const auto asset = ParseAssetId(String(value.is_object() ? Field(value, "asset") : value));
    const auto& sub = Field(value, "subId");
    if (!asset || (value.is_object() && value.size() != (value.contains("subId") ? 2U : 1U)) ||
        (value.contains("subId") &&
         (!sub.is_number_unsigned() || !std::in_range<std::uint32_t>(sub.get<std::uint64_t>()))))
    {
        return std::nullopt;
    }
    return ProductId{
        .Asset = *asset,
        .SubId = value.contains("subId") ? sub.get<std::uint32_t>() : 0U,
    };
}
} // namespace

Result<AuthorRenderDefaults> ReadRenderDefaults(const Json& policy)
{

    const auto& consumers = Field(policy, "consumers");
    const auto& overrides = Field(policy, "overrides");
    const auto& optional = Field(policy, "optionalTextures");
    if (!policy.is_object() || (policy.contains("consumers") && !consumers.is_array()) ||
        (policy.contains("overrides") && !overrides.is_object()) ||
        (policy.contains("optionalTextures") && !optional.is_array()) ||
        std::ranges::any_of(
            policy.items(), [](const auto& item)
            { return item.key() != "consumers" && item.key() != "overrides" && item.key() != "optionalTextures"; }))
    {
        return Fail("/renderDefaults", "需要消费者数组、覆盖对象和可选纹理数组");
    }
    AuthorRenderDefaults defaults;
    for (const auto& consumer : consumers)
    {
        const auto role = std::ranges::find(deployment::kRenderRoles, String(consumer), &deployment::RenderRole::Name);
        if (role == deployment::kRenderRoles.end() ||
            !defaults.Roles.emplace(role->Name, ProductId{.Asset = *ParseAssetId(role->EngineAsset)}).second)
        {
            return Fail("/renderDefaults/consumers", "未知或重复的角色");
        }
    }
    for (const auto& [name, value] : overrides.items())
    {
        auto key = ReadKey(value);
        const auto selected = defaults.Roles.find(name);
        if (!key || selected == defaults.Roles.end() ||
            std::ranges::contains(deployment::kRenderRoles, FormatAssetId(key->Asset),
                                  &deployment::RenderRole::EngineAsset))
        {
            return Fail("/renderDefaults/overrides", "只能为已启用角色指定项目产品");
        }
        selected->second = *key;
    }
    for (const auto& value : optional)
    {
        auto key = ReadKey(value);
        if (!key || !defaults.OptionalTextures.insert(*key).second)
        {
            return Fail("/renderDefaults/optionalTextures", "无效或重复的产品");
        }
    }
    return defaults;
}

Result<FileRecord> CaptureFile(const fs::path& path, std::string_view prefix)
{
    std::error_code error;
    const auto absolute = fs::absolute(path, error);
    if (path.empty() || error)
    {
        return Fail(prefix, "无法定位策略文件", AssetIssueCategory::kInvalidPath);
    }
    auto parent = fs::canonical(absolute.parent_path(), error);
    if (error)
    {
        return Fail(prefix, error.message(), AssetIssueCategory::kUnreadable);
    }
    const auto directory = detail::OpenRoot(parent);
    if (!directory)
    {
        return Fail(prefix, directory.error().message(), AssetIssueCategory::kUnreadable);
    }
    FileRecord anchor{};
    anchor.MountPrefix = prefix;
    anchor.Root = std::move(parent);
    anchor.RootIdentity = (*directory)->Identity;
    return ReadAssetInput(anchor, path.filename());
}

Result<AssetId> ReadManifest(const FileRecord& file)
{
    const auto bytes = ReadAssetInput(file, kMaxRequestBytes);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    // 解析 API 由 toml++ 聚合头提供。
    const auto project = toml::parse(*bytes); // NOLINT(misc-include-cleaner)
    if (!project)
    {
        return Fail("[project].id", std::string(project.error().description()), AssetIssueCategory::kInvalidDocument,
                    "/Project.toml");
    }
    const auto* section = project.table().get_as<toml::table>("project");
    const auto* field = section == nullptr ? nullptr : section->get("id");
    const auto id = ParseAssetId(field == nullptr ? std::string_view{} : field->value_or(std::string_view{}));
    if (!id)
    {
        return Fail("[project].id", "Project.toml 必须声明持久非零 ProjectId", AssetIssueCategory::kInvalidIdentity,
                    "/Project.toml");
    }
    return *id;
}

Result<AuthorProject> Decoder::Decode(Json document, const fs::path& base, std::string_view target,
                                      const fs::path& projectRoot, AssetId projectId, std::vector<FileRecord> inputs)
{
    auto data = std::make_shared<Policy>();
    auto& storage = *data;
    storage.Inputs = std::move(inputs);
    storage.Document = std::move(document);
    const auto& root = storage.Document;
    const auto& version = Field(root, "version");
    if (!version.is_number_unsigned() || version.get<std::uint64_t>() != 1)
    {
        return Fail("/version", "需要受支持的请求版本 1", AssetIssueCategory::kUnsupportedVersion);
    }
    if (target.empty())
    {
        return Fail("/target", "需要分析目标");
    }
    storage.Target = target;
    storage.Id = projectId;
    std::error_code error;
    storage.Project = fs::canonical(projectRoot, error);
    if (error)
    {
        return Fail("/projectRoot", error.message(), AssetIssueCategory::kUnreadable);
    }
    if (!ReadMounts(Field(root, "mounts"), storage.Mounts, base))
    {
        return Fail("/mounts", "需要有效的虚拟前缀、物理根及 Owner");
    }
    if (!ReadOwners(Field(root, "owners"), storage.Dependencies, storage.Owners))
    {
        return Fail("/owners", "需要有效的域、Owner ID 和依赖");
    }
    if (!ReadInitialMappings(Field(root, "initialMappings"), storage.InitialMappings))
    {
        return Fail("/initialMappings", "需要有效的映射 ID 和优先级");
    }
    const auto& cook = Field(root, "cook");
    if (!ReadIds(cook, "roots", storage.Roots) ||
        (cook.contains("defaults") && !ReadIds(cook, "defaults", storage.Defaults)) ||
        !ReadRules(cook, "alwaysCook", storage.Always) || !ReadRules(cook, "exclude", storage.Exclude))
    {
        return Fail("/cook", "需要有效的入口、默认资源及选择规则");
    }
    for (auto& mount : storage.Mounts)
    {
        const auto owner =
            std::ranges::find_if(storage.Owners, [&](const auto& item) { return item.Owner.Id == mount.Owner; });
        if (owner == storage.Owners.end() ||
            std::ranges::count_if(storage.Owners, [&](const auto& item) { return item.Owner.Id == mount.Owner; }) != 1)
        {
            return Fail("/mounts", "缺少唯一 Owner " + mount.Owner, AssetIssueCategory::kInvalidDomain);
        }
        auto physical = fs::canonical(mount.PhysicalRoot, error);
        if (error)
        {
            return Fail("/mounts", mount.VirtualPrefix + " " + error.message(), AssetIssueCategory::kUnreadable);
        }
        if (owner->Owner.Domain == AssetDomain::kProject &&
            (physical == storage.Project || !std::ranges::starts_with(physical, storage.Project)))
        {
            return Fail("/mounts", mount.VirtualPrefix + " 超出 Project 实体根", AssetIssueCategory::kOutsideRoot);
        }
        mount.PhysicalRoot = std::move(physical);
    }
    storage.Domains.Owners = storage.Owners;
    if (root.contains("sceneSchema"))
    {
        if (auto loaded = ReadSchema(String(Field(root, "sceneSchema")), storage); !loaded)
        {
            return Fail("/sceneSchema", std::move(loaded.error()), AssetIssueCategory::kInvalidDocument);
        }
    }
    if (root.contains("renderDefaults"))
    {
        auto render = ReadRenderDefaults(root.at("renderDefaults"));
        if (!render)
        {
            return std::unexpected(std::move(render.error()));
        }
        storage.Render = std::move(*render);
        for (const auto& [name, id] : storage.Render.Roles)
        {
            if (!std::ranges::contains(storage.Defaults, id))
            {
                storage.Defaults.push_back(id);
            }
        }
    }
    const auto& cache = Field(root, "cache");
    auto directory = Path(cache, "analysisDirectory", base);
    if (!directory.empty() && String(Field(cache, "mode")) != "disabled")
    {
        storage.Cache = {.Directory = std::move(directory), .Access = AssetCacheAccess::kReadOnly};
    }
    return AuthorProject(std::move(data));
}
} // namespace author

AuthorProject::AuthorProject(std::shared_ptr<const author::Policy> policy)
    : Data(std::move(policy))
{
}
AssetId AuthorProject::ProjectId() const { return Data->Id; }

bool AuthorProject::InputsUnchanged() const
{
    return !Data->Inputs.empty() &&
           std::ranges::all_of(Data->Inputs, [](const auto& file) { return VerifyAssetInput(file).has_value(); }) &&
           (!Data->SchemaInput || VerifyAssetInput(*Data->SchemaInput));
}

bool AuthorProject::RequiresExternalValidation() const { return !UnverifiedExternalLocation().empty(); }
std::string_view AuthorProject::UnverifiedExternalLocation() const
{
    const auto declared = [&](std::string_view key)
    {
        const auto& rows = author::Field(Data->Document, key);
        return Data->Document.contains(key) && (!rows.is_array() || !rows.empty());
    };
    if (declared("externalProducts"))
    {
        return "/externalProducts";
    }
    return declared("requiredExternal") ? "/requiredExternal" : "";
}

std::vector<std::string> AuthorProject::DefaultLocations(AssetId id) const
{
    // Cook 去重合并角色默认值，反查时仍需区分原始策略中的每个位置。
    std::vector<std::string> result;
    const auto& cook = author::Field(Data->Document, "cook");
    const auto count = author::Field(cook, "defaults").size();
    for (std::size_t i = 0; i < count; ++i)
    {
        if (Data->Defaults.at(i).Asset == id)
        {
            result.push_back("/cook/defaults/" + std::to_string(i));
        }
    }
    const auto& render = author::Field(Data->Document, "renderDefaults");
    const auto& consumers = author::Field(render, "consumers");
    const auto& overrides = author::Field(render, "overrides");
    for (std::size_t i = 0; i < consumers.size(); ++i)
    {
        const std::string role(author::String(consumers.at(i)));
        if (Data->Render.Roles.at(role).Asset == id)
        {
            result.push_back(overrides.contains(role) ? "/renderDefaults/overrides/" + role
                                                      : "/renderDefaults/consumers/" + std::to_string(i));
        }
    }
    const auto& optional = author::Field(render, "optionalTextures");
    for (std::size_t i = 0; i < optional.size(); ++i)
    {
        if (const auto product = author::ReadKey(optional.at(i)); product && product->Asset == id)
        {
            result.push_back("/renderDefaults/optionalTextures/" + std::to_string(i));
        }
    }
    return result;
}

const fs::path& AuthorProject::ProjectRoot() const& { return Data->Project; }
const AuthorRenderDefaults& AuthorProject::RenderDefaults() const& { return Data->Render; }

ScanRequest AuthorProject::Scan() const&
{
    ScanRequest request{};
    request.Mounts = Data->Mounts;
    request.Analysis.SceneSchema = Data->Schema ? &*Data->Schema : nullptr;
    request.Analysis.SceneSchemaInput = Data->SchemaInput ? &*Data->SchemaInput : nullptr;
    request.Analysis.InitialMappings = Data->InitialMappings;
    request.Analysis.Target = Data->Target;
    request.Analysis.Domains = &Data->Domains;
    request.Cache = Data->Cache;
    return request;
}

CookSelection AuthorProject::Selection() const&
{
    return {
        .Mounts = Data->Mounts,
        .Domains = Data->Domains,
        .Roots = Data->Roots,
        .InitialMappings = {},
        .DefaultResources = Data->Defaults,
        .AlwaysCook = Data->Always.View(),
        .Exclude = Data->Exclude.View(),
        .RawCandidates = {},
        .Mode = author::String(author::Field(Data->Document, "strategy")) == "development" ? CookMode::kDevelopment
                                                                                           : CookMode::kShipping,
    };
}

Result<std::string> PreviewFingerprint(const AuthorProject& project, const RegistrySnapshot& snapshot,
                                       std::span<const ProductId> roots)
{
    const auto& data = *project.Data;
    if (snapshot.AnalysisTarget() != data.Target || !project.InputsUnchanged())
    {
        return author::Fail("/preview", "作者策略、项目清单或分析目标已改变", AssetIssueCategory::kInputChanged);
    }
    // 仅保留作者语义。图提供的工具、宿主路径、批次和原始 Shipping 策略不参与开发预览的比较。
    using author::Json;
    auto policy = Json::object();
    for (const auto* key : {
             "mounts",
             "owners",
             "initialMappings",
             "cook",
             "renderDefaults",
             "sceneSchema",
             "externalProducts",
             "requiredExternal",
             "raw",
             "exportedTags",
             "window",
         })
    {
        if (data.Document.contains(key))
        {
            policy.emplace(key, data.Document.at(key));
        }
    }
    for (auto& mount : policy.at("mounts"))
    {
        mount.erase("physicalRoot");
    }
    std::set<ProductId> selected(data.Roots.begin(), data.Roots.end());
    selected.insert(roots.begin(), roots.end());
    auto& normalized = policy.at("cook").at("roots");
    normalized = Json::array();
    for (const auto& id : selected)
    {
        normalized.push_back(Json::array({FormatAssetId(id.Asset), id.SubId}));
    }

    // Registry 的观察记录包括源码与伴随文件，另补齐 glTF 缓冲等按需读取项。
    auto files = Json::object();
    const auto record = [&](const FileRecord& file)
    { files.emplace(file.Key, Json::array({file.Length, file.Digest})); };
    for (const auto& file : snapshot.ObservedFiles())
    {
        const auto mount = std::ranges::find(data.Mounts, file.MountPrefix, &AssetMount::VirtualPrefix);
        if (mount == data.Mounts.end() || file.Root != mount->PhysicalRoot)
        {
            return author::Fail("/mounts", "快照与项目挂载不一致", AssetIssueCategory::kInputChanged, file.Key);
        }
        record(file);
    }
    if (data.SchemaInput)
    {
        record(*data.SchemaInput);
    }
    auto settings = Json::object();
    for (const auto* source : snapshot.FindSources())
    {
        const auto& analysis = source->Analysis;
        for (const auto& input : analysis.AuxiliaryInputs)
        {
            record(input.File);
        }
        if (const auto& size = analysis.EffectiveSettings.MaxSize)
        {
            settings.emplace(analysis.Key, size->Value);
        }
    }
    const auto manifest = Json::array({
                                          1,
                                          FormatAssetId(data.Id),
                                          data.Inputs.front().Digest,
                                          data.Target,
                                          std::move(policy),
                                          std::move(files),
                                          std::move(settings),
                                      })
                              .dump();
    constexpr std::string_view kHex = "0123456789abcdef";
    std::string result;
    for (const auto byte : asset::ContentSha256(std::as_bytes(std::span{manifest})))
    {
        const auto value = std::to_integer<unsigned>(byte);
        result.push_back(kHex.at(value >> 4U));
        result.push_back(kHex.at(value & 0xfU));
    }
    return result;
}

Result<AuthorProject> ReadAuthorProject(const fs::path& manifest, const fs::path& policy, std::string_view target)
{
    const auto project = author::CaptureFile(manifest, "/StageProject");
    if (!project)
    {
        return std::unexpected(project.error());
    }
    const auto id = author::ReadManifest(*project);
    if (!id)
    {
        return std::unexpected(id.error());
    }
    const auto source = author::CaptureFile(policy, "/StagePolicy");
    if (!source)
    {
        return std::unexpected(source.error());
    }
    const auto bytes = ReadAssetInput(*source, author::kMaxRequestBytes);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    return author::Decoder::Decode(author::ParseRequest(*bytes), source->Root, target, project->Root, *id,
                                   {*project, *source});
}
} // namespace pg::asset_tools
