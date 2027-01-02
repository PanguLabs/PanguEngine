#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace pg::build::affected
{
struct Target
{
    std::string Name;
    std::string Type;
    std::filesystem::path SourceDirectory;
    std::filesystem::path BuildDirectory;
    bool HasBuildRule = true;
};

struct Registration
{
    std::string Kind;
    std::string Name;
    std::string Area;
    std::string Tier;
    std::set<std::string> BuildTargets;
    std::set<std::string> Inputs;
    bool InputsComplete = false;
    std::filesystem::path SourceDirectory;
};

struct Graph
{
    std::filesystem::path SourceRoot;
    std::filesystem::path GraphRoot;
    std::map<std::string, Target> TargetsById;
    std::map<std::string, std::set<std::string>> IdsByName;
    // 路径索引使用相对于源码根的 UTF-8 通用路径。
    std::map<std::string, std::set<std::string>> OwnersByPath;
    std::map<std::string, std::set<std::string>> ConsumersById;
    std::vector<Registration> Registrations;
    std::map<std::string, std::set<std::size_t>> RegistrationsById;
    std::map<std::string, std::set<std::size_t>> RegistrationsByInput;
    // Area → 最低 Tier → 声明的构建目标名称。
    std::map<std::string, std::map<std::string, std::set<std::string>>> AreaTargets;
};

[[nodiscard]] std::expected<Graph, std::string> ReadGraph(const std::filesystem::path& manifest);
} // namespace pg::build::affected
