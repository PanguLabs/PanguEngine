#include "Affected/Selection.h"

#include "Affected/Command.h"
#include "Affected/Graph.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <deque>
#include <expected>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace pg::build::affected
{
namespace
{
using Json = nlohmann::json;
using TextSet = std::set<std::string>;
using Hits = std::map<std::size_t, TextSet>;

[[nodiscard]] const Json& Field(const Json& object, std::string_view key)
{
    const auto field = object.find(key);
    static const Json kMissing;
    return field == object.end() ? kMissing : *field;
}

[[nodiscard]] std::string Text(const Json& value)
{
    const auto* text = value.get_ptr<const std::string*>();
    return text != nullptr && !text->contains('\0') ? *text : std::string{};
}

[[nodiscard]] bool IsRepositoryPath(std::string_view path)
{
    if (path.empty() || path.starts_with('/') || path.contains('\0'))
    {
        return false;
    }
    for (std::size_t offset = 0; offset < path.size();)
    {
        const auto end = path.find('/', offset);
        const auto component = path.substr(offset, end == std::string_view::npos ? end : end - offset);
        if (component.empty() || component == "." || component == "..")
        {
            return false;
        }
        if (end == std::string_view::npos)
        {
            break;
        }
        offset = end + 1;
    }
    return true;
}

[[nodiscard]] bool ReadSet(const Json& values, TextSet& result)
{
    if (!values.is_array())
    {
        return false;
    }
    for (const auto& value : values)
    {
        auto item = Text(value);
        if (item.empty() || !result.insert(std::move(item)).second)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool Matches(std::string_view path, std::string_view pattern)
{
    return pattern.ends_with('/') ? path.starts_with(pattern) : path == pattern;
}

[[nodiscard]] bool MatchesAny(std::string_view path, const TextSet& patterns)
{
    return std::ranges::any_of(patterns, [path](const std::string& pattern) { return Matches(path, pattern); });
}

[[nodiscard]] bool Within(std::string_view path, std::string_view root)
{
    return path.starts_with(root) && path.size() > root.size() && path.at(root.size()) == '/';
}

[[nodiscard]] bool ModulePathsValid(const TextSet& paths, std::string_view root)
{
    return std::ranges::all_of(paths, [root](const std::string& path)
                               { return IsRepositoryPath(path) && Within(path, root); });
}

[[nodiscard]] int TierRank(std::string_view tier)
{
    if (tier == "fast")
    {
        return 1;
    }
    if (tier == "precommit")
    {
        return 2;
    }
    return tier == "full" ? 3 : 0;
}

[[nodiscard]] bool IsHeader(std::string_view path)
{
    return path.ends_with(".h") || path.ends_with(".hpp") || path.ends_with(".hh") || path.ends_with(".hxx") ||
           path.ends_with(".inl") || path.ends_with(".ipp") || path.ends_with(".inc");
}

[[nodiscard]] bool IsImplementation(std::string_view path)
{
    return path.ends_with(".cpp") || path.ends_with(".c") || path.ends_with(".cc") || path.ends_with(".cxx") ||
           path.ends_with(".m") || path.ends_with(".mm");
}

// 路径过滤与 Tests/Toolchain/PlatformMacroUsage.py 的源码扫描范围一致。
[[nodiscard]] bool IsPlatformMacroScanInput(std::string_view path)
{
    if (path.starts_with("Source/ThirdParty/"))
    {
        return false;
    }
    auto lower = std::string{path};
    std::ranges::transform(lower, lower.begin(), [](char value)
                           { return value >= 'A' && value <= 'Z' ? static_cast<char>(value - 'A' + 'a') : value; });
    std::string_view filename = lower;
    for (auto separator = filename.find('/'); separator != std::string_view::npos; separator = filename.find('/'))
    {
        const auto dir = filename.substr(0, separator);
        if (dir.starts_with('.') || dir.starts_with("build-") || dir == "build" || dir == "cmakefiles" ||
            dir == "vcpkg_installed")
        {
            return false;
        }
        filename.remove_prefix(separator + 1);
    }
    if (path.ends_with(".in"))
    {
        filename.remove_suffix(3);
    }
    constexpr std::array<std::string_view, 9> kSuffixes{
        ".h", ".hh", ".hpp", ".hxx", ".inl", ".cc", ".cpp", ".cxx", ".mm",
    };
    return std::ranges::any_of(kSuffixes, [filename](auto suffix)
                               { return filename.size() > suffix.size() && filename.ends_with(suffix); });
}

[[nodiscard]] std::string AddRegistrations(const Graph& graph, const TextSet& areas, const TextSet& names,
                                           const std::string& reason, Hits& hits)
{
    auto remainingAreas = areas;
    auto remainingNames = names;
    for (std::size_t index = 0; index < graph.Registrations.size(); ++index)
    {
        const auto& registration = graph.Registrations.at(index);
        if (areas.contains(registration.Area) || names.contains(registration.Name))
        {
            hits[index].insert(reason + " -> " + registration.Name);
            remainingAreas.erase(registration.Area);
            remainingNames.erase(registration.Name);
        }
    }
    if (!remainingAreas.empty())
    {
        return "规则引用了当前图中未注册的领域 " + *remainingAreas.begin();
    }
    if (!remainingNames.empty())
    {
        return "规则引用了当前图中未知的测试注册 " + *remainingNames.begin();
    }
    return {};
}

bool CollectConsumers(const Graph& graph, std::string_view path, const TextSet& seeds, bool propagate, Hits& hits)
{
    bool registered = false;
    TextSet visited;
    std::deque<std::pair<std::string, std::string>> pending;
    for (const auto& seed : seeds)
    {
        pending.emplace_back(seed, std::string{path} + " -> " + graph.TargetsById.at(seed).Name);
    }
    while (!pending.empty())
    {
        const auto [id, reason] = std::move(pending.front());
        pending.pop_front();
        if (!visited.insert(id).second)
        {
            continue;
        }
        if (const auto entries = graph.RegistrationsById.find(id); entries != graph.RegistrationsById.end())
        {
            for (const auto registration : entries->second)
            {
                hits[registration].insert(reason + " -> " + graph.Registrations.at(registration).Name);
                registered = true;
            }
        }
        if (const auto consumers = graph.ConsumersById.find(id); propagate && consumers != graph.ConsumersById.end())
        {
            for (const auto& consumer : consumers->second)
            {
                if (!visited.contains(consumer))
                {
                    pending.emplace_back(consumer, reason + " -> " + graph.TargetsById.at(consumer).Name);
                }
            }
        }
    }
    return registered;
}

[[nodiscard]] bool IsDocumentation(const Request& request, const Change& change)
{
    return change.Status != 'T' && change.Status != 'S' && change.Path.ends_with(".md") &&
           MatchesAny(change.Path, request.Documentation);
}

[[nodiscard]] std::string ClassifyPath(const Graph& graph, const Rules& rules, const Change& change,
                                       const Request& request, bool rulesChanged, Hits& hits, bool& limited)
{
    const auto& path = change.Path;
    if (change.Status == 'T' || change.Status == 'S')
    {
        return "文件类型或子模块变更";
    }
    if (path.contains('\\') || (path.size() > 1 && path.at(1) == ':'))
    {
        return "路径无法与跨平台构建图可靠匹配";
    }
    for (const auto& fallback : rules.Fallback)
    {
        if (Matches(path, fallback.Path))
        {
            return fallback.Reason;
        }
    }
    if (path == "CMakeLists.txt" || path.ends_with("/CMakeLists.txt") ||
        (path.ends_with(".cmake") && !path.starts_with("Tests/")))
    {
        return "CMake 输入可能改变目标或依赖";
    }

    const auto owners = graph.OwnersByPath.find(path);
    TextSet seeds;
    if (owners != graph.OwnersByPath.end())
    {
        seeds = owners->second;
    }
    if (const auto entries = graph.RegistrationsByInput.find(path); entries != graph.RegistrationsByInput.end())
    {
        for (const auto index : entries->second)
        {
            hits[index].insert(path + " -> " + graph.Registrations.at(index).Name);
        }
    }
    for (const auto& rule : rules.Consumers)
    {
        if (!rule.Supplemental && Matches(path, rule.Path))
        {
            if (auto unresolved =
                    AddRegistrations(graph, rule.Areas, rule.Registrations, path + " -> rule " + rule.Path, hits);
                !unresolved.empty())
            {
                return unresolved;
            }
        }
    }

    const auto module = std::ranges::find_if(rules.Modules, [&path](const ModuleRule& candidate)
                                             { return Within(path, candidate.Root); });
    if (module == rules.Modules.end() && seeds.empty() && hits.empty() && IsDocumentation(request, change))
    {
        return {};
    }
    if (change.Status == 'D' &&
        (rulesChanged || module == rules.Modules.end() || !MatchesAny(path, module->ExclusiveInputs)))
    {
        return "缺少能覆盖全部旧消费者的归属声明";
    }
    if (change.Status != 'D' && IsImplementation(path) && seeds.empty())
    {
        return "应参与编译的源文件未出现在当前图";
    }

    if (module != rules.Modules.end())
    {
        if (seeds.empty() && hits.empty() && change.Status != 'D' && !IsHeader(path))
        {
            return "模块输入缺少目标或消费者证据";
        }
        const bool knownPublic = MatchesAny(path, module->PublicRoots);
        const bool privateImplementation =
            IsImplementation(path) && !knownPublic && MatchesAny(path, module->PrivateRoots);
        TextSet moduleIds;
        for (const auto& target : module->Targets)
        {
            const auto ids = graph.IdsByName.find(target);
            if (ids == graph.IdsByName.end() || ids->second.empty())
            {
                return "模块规则在当前图找不到目标 " + target;
            }
            moduleIds.insert(ids->second.begin(), ids->second.end());
            std::string reason = path;
            reason.append(" -> ").append(target);
            if (auto unresolved = AddRegistrations(graph, module->Areas, {}, reason, hits); !unresolved.empty())
            {
                return unresolved;
            }
        }
        if (IsImplementation(path) && change.Status != 'D' &&
            std::ranges::none_of(seeds, [&moduleIds](const auto& id) { return moduleIds.contains(id); }))
        {
            return "当前图缺少模块对实现文件的归属";
        }
        if (privateImplementation)
        {
            // 仅限制模块自身的传播。其他直接编译者可能是供独立测试使用的共享库。
            for (const auto& owner : seeds)
            {
                if (!moduleIds.contains(owner) && !CollectConsumers(graph, path, {owner}, true, hits))
                {
                    return "无法确认直接归属目标的测试消费者 " + graph.TargetsById.at(owner).Name;
                }
            }
            const bool propagateModule = request.Tier != "fast";
            CollectConsumers(graph, path, moduleIds, propagateModule, hits);
            limited = limited || !propagateModule;
            return {};
        }
        seeds.insert(moduleIds.begin(), moduleIds.end());
    }
    CollectConsumers(graph, path, seeds, true, hits);
    return {};
}

[[nodiscard]] bool HasEligibleRegistration(const Graph& graph, std::string_view area, int rank)
{
    return std::ranges::any_of(graph.Registrations, [area, rank](const Registration& registration)
                               { return registration.Area == area && TierRank(registration.Tier) <= rank; });
}
} // namespace

std::expected<Rules, std::string> ReadRules(const std::filesystem::path& path)
{
    const auto document = ReadAffectedDocument(path);
    if (!document)
    {
        return std::unexpected(document.error());
    }
    return ParseRules(*document);
}

std::expected<Rules, std::string> ParseRules(const Json& document)
{
    const auto& version = Field(document, "version");
    if (!document.is_object() || !version.is_number_unsigned() || version != 1)
    {
        return std::unexpected("影响规则版本无效");
    }
    const auto& modules = Field(document, "modules");
    const auto& consumers = Field(document, "consumers");
    const auto& fallbacks = Field(document, "fallback");
    if (!modules.is_array() || !consumers.is_array() || !fallbacks.is_array())
    {
        return std::unexpected("影响规则缺少模块、消费者或回退列表");
    }

    Rules rules;
    if (document.contains("platformMacroUsage"))
    {
        rules.PlatformMacroUsage = Text(Field(document, "platformMacroUsage"));
        if (rules.PlatformMacroUsage.empty())
        {
            return std::unexpected("平台宏扫描注册名无效");
        }
    }
    for (const auto& entry : modules)
    {
        ModuleRule module{.Root = Text(Field(entry, "root"))};
        if (!IsRepositoryPath(module.Root) || module.Root.ends_with('/') ||
            !ReadSet(Field(entry, "targets"), module.Targets) || module.Targets.empty() ||
            !ReadSet(Field(entry, "areas"), module.Areas) ||
            !ReadSet(Field(entry, "publicRoots"), module.PublicRoots) ||
            !ReadSet(Field(entry, "privateRoots"), module.PrivateRoots) ||
            !ReadSet(Field(entry, "exclusiveInputs"), module.ExclusiveInputs) ||
            !ModulePathsValid(module.PublicRoots, module.Root) || !ModulePathsValid(module.PrivateRoots, module.Root) ||
            !ModulePathsValid(module.ExclusiveInputs, module.Root) ||
            std::ranges::any_of(rules.Modules,
                                [&module](const ModuleRule& existing)
                                {
                                    return existing.Root == module.Root || Within(existing.Root, module.Root) ||
                                           Within(module.Root, existing.Root);
                                }))
        {
            return std::unexpected("模块影响规则无效 [" + module.Root + "]");
        }
        rules.Modules.push_back(std::move(module));
    }
    for (const auto& entry : consumers)
    {
        ConsumerRule rule{.Path = Text(Field(entry, "path"))};
        if (!IsRepositoryPath(rule.Path) || !ReadSet(Field(entry, "areas"), rule.Areas) ||
            !ReadSet(Field(entry, "registrations"), rule.Registrations) ||
            (rule.Areas.empty() && rule.Registrations.empty()))
        {
            return std::unexpected("消费者规则无效 [" + rule.Path + "]");
        }
        if (entry.contains("supplemental"))
        {
            const auto* supplemental = Field(entry, "supplemental").get_ptr<const bool*>();
            if (supplemental == nullptr)
            {
                return std::unexpected("补充消费者规则标识无效 [" + rule.Path + "]");
            }
            rule.Supplemental = *supplemental;
        }
        rules.Consumers.push_back(std::move(rule));
    }
    for (const auto& entry : fallbacks)
    {
        FallbackRule rule{.Path = Text(Field(entry, "path")), .Reason = Text(Field(entry, "reason"))};
        if (!IsRepositoryPath(rule.Path) || rule.Reason.empty())
        {
            return std::unexpected("回退规则无效 [" + rule.Path + "]");
        }
        rules.Fallback.push_back(std::move(rule));
    }
    return rules;
}

std::expected<Decision, std::string> Select(const Graph& graph, const Request& request, const Rules& rules)
{
    const int rank = TierRank(request.Tier);
    if (rank < 1 || rank > 2)
    {
        return std::unexpected("影响选择仅支持 fast 和 precommit");
    }
    for (const auto& area : request.Manual)
    {
        if (!HasEligibleRegistration(graph, area, rank))
        {
            return std::unexpected("手选领域在当前层级没有注册 [" + area + "]");
        }
    }

    std::map<std::string, char> paths;
    for (const auto& [status, path] : request.Changes)
    {
        if (!IsRepositoryPath(path) || path.ends_with('/') || !std::string_view{"AMDTUS"}.contains(status))
        {
            return std::unexpected("影响选择收到无效变更 [" + path + "]");
        }
        if (auto [entry, inserted] = paths.emplace(path, status); !inserted && entry->second != status)
        {
            return std::unexpected("同一路径有冲突的变更类型 [" + path + "]");
        }
    }

    Decision decision{
        .Mode = "selected",
        .Strategy = request.Strategy,
        .BaseOid = request.BaseOid,
        .ChangedCount = paths.size(),
        .Manual = request.Manual,
    };
    TextSet reasons;
    TextSet excluded;
    const bool rulesChanged = paths.contains("cmake/Testing/AffectedRules.json");
    for (const auto& [path, status] : paths)
    {
        Hits hits;
        const Change change{.Status = status, .Path = path};
        auto fallback = ClassifyPath(graph, rules, change, request, rulesChanged, hits, decision.Limited);
        // 补充跨图与源码扫描关系前，先确认该路径具有已有测试归属。
        if (fallback.empty() && !hits.empty())
        {
            for (const auto& rule : rules.Consumers)
            {
                if (rule.Supplemental && Matches(path, rule.Path))
                {
                    fallback =
                        AddRegistrations(graph, rule.Areas, rule.Registrations, path + " -> rule " + rule.Path, hits);
                    if (!fallback.empty())
                    {
                        break;
                    }
                }
            }
            if (fallback.empty() && !rules.PlatformMacroUsage.empty() && IsPlatformMacroScanInput(path))
            {
                fallback = AddRegistrations(graph, {}, {rules.PlatformMacroUsage}, path + " -> 平台宏扫描", hits);
            }
        }
        if (!fallback.empty())
        {
            decision.Mode = "fallback";
            std::string reason = path;
            reason.append(" -> ").append(fallback);
            reasons.insert(std::move(reason));
        }
        else if (hits.empty())
        {
            if (IsDocumentation(request, change))
            {
                reasons.insert(path + " -> 普通说明文档");
            }
            else
            {
                decision.Mode = "fallback";
                reasons.insert(path + " -> 无已知测试归属");
            }
        }
        for (const auto& [index, chains] : hits)
        {
            const auto& registration = graph.Registrations.at(index);
            if (TierRank(registration.Tier) <= rank)
            {
                decision.Automatic.insert(registration.Area);
                for (const auto& chain : chains)
                {
                    reasons.insert(chain + " -> " + registration.Area);
                }
            }
            else
            {
                const auto area = registration.Area + " (" + registration.Tier + ")";
                auto reason = path;
                reason.append(" -> ").append(registration.Name).append(" -> ").append(area);
                excluded.insert(std::move(reason));
                decision.ExcludedAreas.insert(area);
            }
        }
    }

    decision.Excluded.assign(excluded.begin(), excluded.end());
    if (decision.Limited)
    {
        reasons.insert("fast 私有实现采用有限传播");
    }
    decision.Reasons.assign(reasons.begin(), reasons.end());
    if (decision.Mode == "fallback")
    {
        return decision;
    }
    decision.Areas = decision.Automatic;
    decision.Areas.insert(decision.Manual.begin(), decision.Manual.end());
    if (decision.Areas.empty())
    {
        if (!excluded.empty())
        {
            return std::unexpected("变更只命中更高层级 [" + *excluded.begin() + "]");
        }
        decision.Mode = "skip";
        if (decision.Reasons.empty())
        {
            decision.Reasons.emplace_back("没有变更");
        }
    }
    for (const auto& area : decision.Areas)
    {
        if (const auto tiers = graph.AreaTargets.find(area); tiers != graph.AreaTargets.end())
        {
            for (const auto& [tier, targets] : tiers->second)
            {
                if (TierRank(tier) <= rank)
                {
                    decision.Targets.insert(targets.begin(), targets.end());
                }
            }
        }
    }
    return decision;
}
} // namespace pg::build::affected
