#include "Affected/Graph.h"
#include "Affected/Command.h"

#include "PathEncoding.h"

#include <algorithm>
#include <array>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <istream>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::build::affected
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using TextSet = std::set<std::string>;
using Result = std::expected<void, std::string>;
using pg::build::plugin::PathToUtf8;

[[nodiscard]] const Json& Field(const Json& object, std::string_view key)
{
    const auto field = object.find(key);
    static const Json kMissing;
    return field == object.end() ? kMissing : *field;
}

[[nodiscard]] std::string_view String(const Json& value)
{
    const auto* text = value.get_ptr<const std::string*>();
    return text != nullptr && !text->contains('\0') ? std::string_view{*text} : std::string_view{};
}

[[nodiscard]] fs::path ReadPath(const Json& value)
{
    const auto text = String(value);
    return fs::path{std::u8string{text.begin(), text.end()}}.lexically_normal();
}

[[nodiscard]] bool IsRelative(const fs::path& path)
{
    return !path.empty() && !path.has_root_path() && *path.begin() != "..";
}

[[nodiscard]] std::string RepositoryPath(const fs::path& root, const fs::path& absolute)
{
    const auto relative = absolute.lexically_relative(root);
    return IsRelative(relative) && relative != "." ? PathToUtf8(relative, true) : std::string{};
}

[[nodiscard]] auto Failure(std::string message, std::string_view item)
{
    return std::unexpected(std::move(message) + " [" + std::string{item} + "]");
}

[[nodiscard]] bool IsVersion(const Json& version, unsigned int expected)
{
    return version.is_number_unsigned() && version == expected;
}

[[nodiscard]] bool IsTier(std::string_view tier) { return tier == "fast" || tier == "precommit" || tier == "full"; }

[[nodiscard]] bool IsArea(std::string_view area)
{
    constexpr std::string_view kAlnum = "abcdefghijklmnopqrstuvwxyz0123456789";
    return !area.empty() && kAlnum.contains(area.front()) &&
           std::ranges::all_of(area, [kAlnum](char symbol) { return kAlnum.contains(symbol) || symbol == '-'; });
}

[[nodiscard]] bool IsTestAggregate(const Target& target)
{
    const std::string_view name = target.Name;
    if (target.Type != "UTILITY")
    {
        return false;
    }
    constexpr std::array<std::string_view, 3> kLevels{"PanguTestsFast", "PanguTestsPrecommit", "PanguTestsFull"};
    return name == "PanguTestDiscovery" ||
           std::ranges::any_of(kLevels,
                               [name](std::string_view level)
                               {
                                   return name.starts_with(level) && (name.size() == level.size() ||
                                                                      name.substr(level.size()).starts_with("Area"));
                               });
}

[[nodiscard]] Result IndexSources(Graph& graph, const std::string& id, const Json& sources)
{
    if (sources.is_null())
    {
        return {};
    }
    if (!sources.is_array())
    {
        return Failure("目标源码列表无效", id);
    }
    for (const auto& source : sources)
    {
        const auto path = ReadPath(Field(source, "path"));
        const auto& generated = Field(source, "isGenerated");
        if (path.empty() || (!generated.is_null() && !generated.is_boolean()))
        {
            return Failure("目标源码记录无效", id);
        }
        if (generated == true)
        {
            continue;
        }
        // File API 的相对源码路径以 codemodel 根为基准。
        const auto absolute = (graph.SourceRoot / path).lexically_normal();
        auto key = RepositoryPath(graph.SourceRoot, absolute);
        if (!key.empty() && (graph.SourceRoot == graph.GraphRoot || RepositoryPath(graph.GraphRoot, absolute).empty()))
        {
            graph.OwnersByPath[std::move(key)].insert(id);
        }
    }
    return {};
}

[[nodiscard]] Result ReadDependencies(TextSet& output, const Json& target, std::string_view owner)
{
    constexpr std::array<std::string_view, 7> kRelations{
        "dependencies",
        "linkLibraries",
        "interfaceLinkLibraries",
        "compileDependencies",
        "interfaceCompileDependencies",
        "objectDependencies",
        "orderDependencies",
    };
    for (const auto key : kRelations)
    {
        const auto& edges = Field(target, key);
        if (!edges.is_null() && !edges.is_array())
        {
            return Failure("目标依赖列表无效", owner);
        }
        for (const auto& edge : edges)
        {
            const auto dependency = String(Field(edge, "id"));
            if (!dependency.empty())
            {
                output.emplace(dependency);
            }
            else if (edge.contains("id") || (key != "linkLibraries" && key != "interfaceLinkLibraries") ||
                     !Field(edge, "fragment").is_string())
            {
                return Failure("目标依赖缺少有效 ID", owner);
            }
        }
    }
    return {};
}

[[nodiscard]] Result ReadTarget(Graph& graph, std::map<std::string, TextSet>& dependencies, const Json& reference,
                                const fs::path& reply, bool hasBuildRule)
{
    const std::string id{String(Field(reference, "id"))};
    const std::string name{String(Field(reference, "name"))};
    const auto jsonFile = ReadPath(Field(reference, "jsonFile"));
    if (id.empty() || name.empty() || !IsRelative(jsonFile) || jsonFile.has_parent_path())
    {
        return Failure("目标引用无效", id);
    }
    const auto document = ReadAffectedDocument(reply / jsonFile);
    if (!document)
    {
        return std::unexpected(document.error());
    }
    const std::string type{String(Field(*document, "type"))};
    const auto& paths = Field(*document, "paths");
    const auto sourceDirectory = ReadPath(Field(paths, "source"));
    const auto buildDirectory = ReadPath(Field(paths, "build"));
    if (String(Field(*document, "id")) != id || String(Field(*document, "name")) != name || type.empty() ||
        sourceDirectory.empty() || buildDirectory.empty())
    {
        return Failure("目标文件与引用不一致或缺少目录", id);
    }
    if (!graph.TargetsById
             .try_emplace(id,
                          Target{
                              .Name = name,
                              .Type = type,
                              .SourceDirectory = (graph.SourceRoot / sourceDirectory).lexically_normal(),
                              .BuildDirectory = (graph.GraphRoot / buildDirectory).lexically_normal(),
                              .HasBuildRule = hasBuildRule,
                          })
             .second)
    {
        return Failure("重复的目标 ID", id);
    }
    graph.IdsByName[name].insert(id);
    if (auto result = ReadDependencies(dependencies[id], *document, id); !result)
    {
        return result;
    }
    if (Field(*document, "imported") == true)
    {
        return {};
    }
    return IndexSources(graph, id, Field(*document, "sources"));
}

[[nodiscard]] const Json* FindConfiguration(const Json& configurations, std::string_view name)
{
    if (!configurations.is_array())
    {
        return nullptr;
    }
    const Json* match = nullptr;
    for (const auto& configuration : configurations)
    {
        if (String(Field(configuration, "name")) == name)
        {
            if (match != nullptr)
            {
                return nullptr;
            }
            match = &configuration;
        }
    }
    return match;
}

[[nodiscard]] Result ReadModel(Graph& graph, std::map<std::string, TextSet>& dependencies, const fs::path& path,
                               std::string_view config)
{
    const auto model = ReadAffectedDocument(path);
    if (!model)
    {
        return std::unexpected(model.error());
    }
    const auto& paths = Field(*model, "paths");
    const auto* configuration = FindConfiguration(Field(*model, "configurations"), config);
    if (String(Field(*model, "kind")) != "codemodel" || !IsVersion(Field(Field(*model, "version"), "major"), 2) ||
        ReadPath(Field(paths, "source")) != graph.SourceRoot || ReadPath(Field(paths, "build")) != graph.GraphRoot ||
        configuration == nullptr)
    {
        return Failure("codemodel 版本、根目录或配置不一致", config);
    }
    const auto& targets = Field(*configuration, "targets");
    if (!targets.is_array())
    {
        return Failure("codemodel 缺少目标列表", config);
    }
    for (const auto& reference : targets)
    {
        if (auto result = ReadTarget(graph, dependencies, reference, path.parent_path(), true); !result)
        {
            return result;
        }
    }
    const auto& abstractTargets = Field(*configuration, "abstractTargets");
    if (!abstractTargets.is_null() && !abstractTargets.is_array())
    {
        return Failure("codemodel 抽象目标列表无效", config);
    }
    for (const auto& reference : abstractTargets)
    {
        if (auto result = ReadTarget(graph, dependencies, reference, path.parent_path(), false); !result)
        {
            return result;
        }
    }
    return {};
}

[[nodiscard]] Result ReadBuildTargets(Graph& graph, const Json& row, std::string_view area, std::string_view tier,
                                      TextSet& names, TextSet& ids)
{
    const auto& targets = Field(row, "buildTargets");
    if (!IsArea(area) || !IsTier(tier) || !targets.is_array())
    {
        return Failure("注册的 Area、Tier 或目标列表无效", area);
    }
    for (const auto& target : targets)
    {
        const std::string name{String(target)};
        constexpr std::string_view kTargetCharacters =
            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.+-";
        if (name.empty() || name.starts_with('-') || name.find_first_not_of(kTargetCharacters) != std::string::npos)
        {
            return Failure("注册的构建目标名无效", name);
        }
        const auto found = graph.IdsByName.find(name);
        if (found == graph.IdsByName.end())
        {
            return Failure("注册目标缺失或名称不唯一", name);
        }
        std::string id;
        for (const auto& candidate : found->second)
        {
            if (graph.TargetsById.at(candidate).HasBuildRule)
            {
                if (!id.empty())
                {
                    return Failure("注册目标缺失或名称不唯一", name);
                }
                id = candidate;
            }
        }
        if (id.empty())
        {
            return Failure("注册目标缺失或名称不唯一", name);
        }
        names.insert(name);
        ids.insert(std::move(id));
    }
    auto& areaTargets = graph.AreaTargets[std::string{area}][std::string{tier}];
    areaTargets.insert(names.begin(), names.end());
    return {};
}

[[nodiscard]] Result ReadRegistration(Graph& graph, TextSet& endpoints, const Json& row)
{
    Registration registration{
        .Kind = std::string{String(Field(row, "kind"))},
        .Name = std::string{String(Field(row, "name"))},
        .Area = std::string{String(Field(row, "area"))},
        .Tier = std::string{String(Field(row, "tier"))},
        .SourceDirectory = ReadPath(Field(row, "sourceDirectory")),
    };
    const auto& inputs = Field(row, "inputs");
    const auto& complete = Field(row, "inputsComplete");
    if ((registration.Kind != "target" && registration.Kind != "name") || registration.Name.empty() ||
        !registration.SourceDirectory.is_absolute() || !inputs.is_array() || !complete.is_boolean())
    {
        return Failure("测试注册记录无效", registration.Name);
    }
    registration.InputsComplete = complete == true;
    TextSet ids;
    if (auto result =
            ReadBuildTargets(graph, row, registration.Area, registration.Tier, registration.BuildTargets, ids);
        !result)
    {
        return result;
    }
    if (registration.Kind == "target" && (ids.size() != 1 || !registration.BuildTargets.contains(registration.Name)))
    {
        return Failure("目标型注册与实际目标不一致", registration.Name);
    }
    const auto index = graph.Registrations.size();
    for (const auto& id : ids)
    {
        graph.RegistrationsById[id].insert(index);
        if (registration.Kind == "target")
        {
            endpoints.insert(id);
        }
    }
    for (const auto& input : inputs)
    {
        const auto path = ReadPath(input);
        if (path.empty())
        {
            return Failure("注册输入路径无效", registration.Name);
        }
        const auto absolute = (registration.SourceDirectory / path).lexically_normal();
        auto key = RepositoryPath(graph.SourceRoot, absolute);
        if (!key.empty())
        {
            graph.RegistrationsByInput[key].insert(index);
        }
        else
        {
            key = PathToUtf8(absolute, true);
        }
        registration.Inputs.insert(std::move(key));
    }
    graph.Registrations.push_back(std::move(registration));
    return {};
}

[[nodiscard]] Result ReadRegistrations(Graph& graph, TextSet& endpoints, TextSet& preparations, const Json& manifest,
                                       const fs::path& path)
{
    const auto document = ReadAffectedDocument(path);
    if (!document)
    {
        return std::unexpected(document.error());
    }
    constexpr std::array<std::string_view, 8> kIdentity{
        "runId", "sourceRoot", "graphRoot", "platform", "config", "kind", "linkMode", "toolPath",
    };
    for (const auto key : kIdentity)
    {
        const auto actual = String(Field(*document, key));
        if (actual.empty() || actual != String(Field(manifest, key)))
        {
            return Failure("注册清单与 Manifest 身份不一致", key);
        }
    }
    const auto& registrations = Field(*document, "registrations");
    const auto& buildDependencies = Field(*document, "buildDependencies");
    if (!IsVersion(Field(*document, "version"), 1) || !registrations.is_array() || !buildDependencies.is_array())
    {
        return Failure("测试注册清单无效", PathToUtf8(path));
    }
    std::set<std::pair<std::string, std::string>> keys;
    for (const auto& row : registrations)
    {
        const auto kind = String(Field(row, "kind"));
        const auto name = String(Field(row, "name"));
        if (!keys.emplace(kind, name).second)
        {
            return Failure("重复的测试注册", name);
        }
        if (auto result = ReadRegistration(graph, endpoints, row); !result)
        {
            return result;
        }
    }
    for (const auto& row : buildDependencies)
    {
        TextSet names;
        TextSet ids;
        if (auto result =
                ReadBuildTargets(graph, row, String(Field(row, "area")), String(Field(row, "tier")), names, ids);
            !result)
        {
            return result;
        }
        for (const auto& id : ids)
        {
            if (graph.TargetsById.at(id).Type == "UTILITY")
            {
                preparations.insert(id);
            }
        }
    }
    return {};
}

[[nodiscard]] Result IndexConsumers(Graph& graph, const std::map<std::string, TextSet>& dependencies,
                                    const TextSet& endpoints, const TextSet& preparations)
{
    const auto isPreparation = [&](const std::string& id)
    { return preparations.contains(id) || IsTestAggregate(graph.TargetsById.at(id)); };
    for (const auto& [consumer, edges] : dependencies)
    {
        for (const auto& dependency : edges)
        {
            if (!graph.TargetsById.contains(dependency))
            {
                return Failure("目标依赖引用了不存在的 ID", dependency);
            }
            // 测试注册可命中自身。准备目标的边仅服务构建调度。
            if (!endpoints.contains(dependency) && !isPreparation(consumer) && !isPreparation(dependency))
            {
                graph.ConsumersById[dependency].insert(consumer);
            }
        }
    }
    return {};
}
} // namespace

std::expected<nlohmann::json, std::string> ReadAffectedDocument(const fs::path& path)
{
    std::ifstream input{path, std::ios::binary};
    if (!input)
    {
        return Failure("无法读取图 JSON", PathToUtf8(path));
    }
    return ParseAffectedDocument(input, path);
}

std::expected<nlohmann::json, std::string> ParseAffectedDocument(std::istream& input, const fs::path& path)
{
    std::vector<TextSet> objectKeys;
    bool duplicate = false;
    const auto parseEvent = [&objectKeys, &duplicate](int, Json::parse_event_t event, Json& value)
    {
        switch (event)
        {
        case Json::parse_event_t::object_start:
            objectKeys.emplace_back();
            break;
        case Json::parse_event_t::key:
            duplicate |= !objectKeys.back().insert(value.get_ref<const std::string&>()).second;
            break;
        case Json::parse_event_t::object_end:
            objectKeys.pop_back();
            break;
        default:
            break;
        }
        return true;
    };
    auto data = Json::parse(input, parseEvent, false);
    if (!data.is_object() || input.bad() || duplicate)
    {
        return Failure("图 JSON 无效或包含重复字段", PathToUtf8(path));
    }
    return data;
}

std::expected<Graph, std::string> ReadGraph(const fs::path& manifest)
{
    const auto document = ReadAffectedDocument(manifest);
    if (!document)
    {
        return std::unexpected(document.error());
    }
    return ReadGraph(*document, manifest);
}

std::expected<Graph, std::string> ReadGraph(const Json& document, const fs::path& manifest)
{
    Graph graph;
    graph.SourceRoot = ReadPath(Field(document, "sourceRoot"));
    graph.GraphRoot = ReadPath(Field(document, "graphRoot"));
    const auto model = ReadPath(Field(document, "codemodel"));
    const auto registrations = ReadPath(Field(document, "registrations"));
    const auto config = String(Field(document, "config"));
    if (!IsVersion(Field(document, "version"), 1) || !IsVersion(Field(document, "toolVersion"), 1) ||
        !graph.SourceRoot.is_absolute() || !graph.GraphRoot.is_absolute() || !model.is_absolute() ||
        !registrations.is_absolute() || config.empty())
    {
        return Failure("图 Manifest 版本、配置或路径无效", PathToUtf8(manifest));
    }
    std::map<std::string, TextSet> dependencies;
    if (auto result = ReadModel(graph, dependencies, model, config); !result)
    {
        return std::unexpected(std::move(result.error()));
    }
    TextSet endpoints;
    TextSet preparations;
    if (auto result = ReadRegistrations(graph, endpoints, preparations, document, registrations); !result)
    {
        return std::unexpected(std::move(result.error()));
    }
    if (auto result = IndexConsumers(graph, dependencies, endpoints, preparations); !result)
    {
        return std::unexpected(std::move(result.error()));
    }
    return graph;
}
} // namespace pg::build::affected
