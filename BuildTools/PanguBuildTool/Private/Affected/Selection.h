#pragma once

#include "Affected/Graph.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace pg::build::affected
{
struct Change
{
    char Status;
    std::string Path;
};

struct Request
{
    std::string Tier;
    std::string Strategy;
    std::string BaseOid;
    std::vector<Change> Changes;
    std::set<std::string> Manual;
    // 由调用者从与脚本共享的白名单读取，目录前缀以斜线结尾。
    std::set<std::string> Documentation;
};

struct ModuleRule
{
    std::string Root;
    std::set<std::string> Targets;
    std::set<std::string> Areas;
    std::set<std::string> PublicRoots;
    std::set<std::string> PrivateRoots;
    std::set<std::string> ExclusiveInputs;
};

struct ConsumerRule
{
    std::string Path;
    std::set<std::string> Areas;
    std::set<std::string> Registrations;
    bool Supplemental = false;
};

struct FallbackRule
{
    std::string Path;
    std::string Reason;
};

struct Rules
{
    std::vector<ModuleRule> Modules;
    std::vector<ConsumerRule> Consumers;
    std::vector<FallbackRule> Fallback;
    std::string PlatformMacroUsage;
};

struct Decision
{
    std::string Mode;
    std::string Strategy;
    std::string BaseOid;
    std::size_t ChangedCount = 0;
    std::set<std::string> Automatic;
    std::set<std::string> Manual;
    std::set<std::string> Areas;
    std::set<std::string> Targets;
    std::vector<std::string> Excluded;
    std::set<std::string> ExcludedAreas;
    std::vector<std::string> Reasons;
    bool Limited = false;
};

[[nodiscard]] std::expected<Rules, std::string> ReadRules(const std::filesystem::path& path);
[[nodiscard]] std::expected<Decision, std::string> Select(const Graph& graph, const Request& request,
                                                          const Rules& rules);
} // namespace pg::build::affected
