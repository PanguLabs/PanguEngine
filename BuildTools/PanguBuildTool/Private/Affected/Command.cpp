#include "Affected/Command.h"

#include "Affected/Graph.h"
#include "Affected/Selection.h"
#include "PathEncoding.h"

#include <DerivedDataKey.h>
#include <algorithm>
#include <cstddef>
#ifdef __APPLE__
#include <cstdio>
#include <memory>
#endif
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build::affected
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Result = std::expected<void, std::string>;
using Options = std::map<std::string, fs::path>;
using pg::build::plugin::PathToUtf8;

constexpr std::string_view kLowerAlnum = "abcdefghijklmnopqrstuvwxyz0123456789";
constexpr std::string_view kTargetChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.+-";
constexpr std::string_view kIdChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
constexpr std::string_view kHex = "0123456789abcdef";

struct Invocation
{
    fs::path Manifest;
    fs::path Report;
    std::string RunId;
    std::string Tier;
    std::string Platform;
    std::string Config;
    std::string Kind;
    std::string LinkMode;
    std::set<std::string> Manual;
    bool Preview = false;
};

struct Snapshot
{
    Request Selection;
    std::string Branch;
    std::string BranchHex;
    std::string HeadOid;
};

[[nodiscard]] const Json& Field(const Json& object, std::string_view key)
{
    static const Json kAbsent;
    const auto entry = object.find(key);
    return entry == object.end() ? kAbsent : *entry;
}

[[nodiscard]] std::string_view Text(const Json& value)
{
    const auto* text = value.get_ptr<const std::string*>();
    return text != nullptr && !text->contains('\0') ? std::string_view{*text} : std::string_view{};
}

[[nodiscard]] fs::path Path(std::string_view text) { return fs::path{std::u8string{text.begin(), text.end()}}; }

[[nodiscard]] bool Alphabet(std::string_view text, std::string_view symbols)
{
    return !text.empty() && text.find_first_not_of(symbols) == std::string_view::npos;
}

[[nodiscard]] std::vector<std::string_view> Split(std::string_view text, char delimiter)
{
    std::vector<std::string_view> fields;
    for (;;)
    {
        const auto separator = text.find(delimiter);
        fields.push_back(text.substr(0, separator));
        if (separator == std::string_view::npos)
        {
            return fields;
        }
        text.remove_prefix(separator + 1);
    }
}

[[nodiscard]] bool IsArea(std::string_view area)
{
    return !area.empty() && kLowerAlnum.contains(area.front()) &&
           area.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string_view::npos;
}

[[nodiscard]] std::expected<Invocation, std::string> ParseOptions(std::span<const fs::path> args)
{
    const std::set<std::string> required{"--manifest", "--tier", "--platform", "--config", "--kind", "--mode"};
    const std::set<std::string> optional{"--area", "--run-id", "--report"};
    Options options;
    bool preview = false;
    while (!args.empty())
    {
        const auto key = PathToUtf8(args.front());
        args = args.subspan(1);
        if (key == "--preview" && !preview)
        {
            preview = true;
            continue;
        }
        if ((!required.contains(key) && !optional.contains(key)) || args.empty() || args.front().empty() ||
            PathToUtf8(args.front()).starts_with("--") || !options.try_emplace(key, args.front()).second)
        {
            return std::unexpected("影响测试参数无效 [" + key + "]");
        }
        args = args.subspan(1);
    }
    for (const auto& key : required)
    {
        if (!options.contains(key))
        {
            return std::unexpected("缺少影响测试参数 [" + key + "]");
        }
    }
    if (options.contains("--run-id") != !preview || options.contains("--report") != !preview)
    {
        return std::unexpected("正式分析需要 --run-id 和 --report，预览仅使用 --preview");
    }

    Invocation command{
        .Manifest = options.at("--manifest"),
        .Tier = PathToUtf8(options.at("--tier")),
        .Platform = PathToUtf8(options.at("--platform")),
        .Config = PathToUtf8(options.at("--config")),
        .Kind = PathToUtf8(options.at("--kind")),
        .LinkMode = PathToUtf8(options.at("--mode")),
        .Preview = preview,
    };
    if (!preview)
    {
        command.RunId = PathToUtf8(options.at("--run-id"));
        command.Report = options.at("--report");
    }
    if ((command.Tier != "fast" && command.Tier != "precommit") ||
        (command.Platform != "windows" && command.Platform != "linux" && command.Platform != "macos") ||
        !Alphabet(command.Config, kIdChars) || (command.Kind != "Editor" && command.Kind != "Game") ||
        (command.LinkMode != "Modular" && command.LinkMode != "Monolithic") ||
        (!preview && !Alphabet(command.RunId, kIdChars)))
    {
        return std::unexpected("影响测试参数值无效");
    }
    if (const auto area = options.find("--area"); area != options.end())
    {
        const auto csv = PathToUtf8(area->second);
        for (const auto name : Split(csv, ','))
        {
            if (!IsArea(name) || !command.Manual.emplace(name).second)
            {
                return std::unexpected("手选领域无效或重复 [" + std::string{name} + "]");
            }
        }
    }
    return command;
}

[[nodiscard]] bool IsOid(std::string_view oid) { return (oid.size() == 40 || oid.size() == 64) && Alphabet(oid, kHex); }

[[nodiscard]] std::string DecodeHex(std::string_view hex)
{
    if (hex.size() % 2 != 0 || !Alphabet(hex, kHex))
    {
        return {};
    }
    std::string bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t index = 0; index < hex.size(); index += 2)
    {
        bytes.push_back(static_cast<char>((kHex.find(hex.at(index)) * 16) + kHex.find(hex.at(index + 1))));
    }
    return bytes;
}

[[nodiscard]] bool IsRepositoryPath(std::string_view path)
{
    if (path.contains('\0'))
    {
        return false;
    }
    return std::ranges::none_of(Split(path, '/'),
                                [](std::string_view part) { return part.empty() || part == "." || part == ".."; });
}

[[nodiscard]] bool ReadLine(std::istream& input, std::string& line)
{
    if (!std::getline(input, line) || input.eof())
    {
        return false;
    }
    if (line.ends_with('\r'))
    {
        line.pop_back();
    }
    return true;
}

[[nodiscard]] std::expected<Snapshot, std::string> ReadSnapshot(std::istream& input, const Invocation& command)
{
    std::string line;
    if (!ReadLine(input, line))
    {
        return std::unexpected("Git 快照缺少头部");
    }
    const auto header = Split(line, '\t');
    if (header.size() != 5 || header.at(0) != "v1" || !IsOid(header.at(2)) || !IsOid(header.at(4)) ||
        header.at(2).size() != header.at(4).size())
    {
        return std::unexpected("Git 快照头部无效");
    }
    auto branch = header.at(1) == "detached" ? std::string{"detached"} : DecodeHex(header.at(1));
    const auto strategy = header.at(3);
    if ((branch != "detached" && (!branch.starts_with("refs/") || branch.size() <= 5 ||
                                  branch.find_first_of("\0\r\n\t", 0, 4) != std::string::npos)) ||
        (strategy != "explicit" && !(strategy == "head" && command.Tier == "fast" && header.at(2) == header.at(4)) &&
         !(strategy == "merge-base" && command.Tier == "precommit")))
    {
        return std::unexpected("Git 快照分支或基线策略无效");
    }
    Snapshot snapshot{
        .Selection =
            {
                .Tier = command.Tier,
                .Strategy = std::string{strategy},
                .BaseOid = std::string{header.at(4)},
                .Manual = command.Manual,
            },
        .Branch = std::move(branch),
        .BranchHex = std::string{header.at(1)},
        .HeadOid = std::string{header.at(2)},
    };

    std::string previous;
    while (ReadLine(input, line))
    {
        const auto fields = Split(line, '\t');
        if (fields.size() != 2)
        {
            break;
        }
        if (fields.at(0) == "end" && fields.at(1) == std::to_string(snapshot.Selection.Changes.size()) &&
            input.peek() == std::char_traits<char>::eof() && !input.bad())
        {
            return snapshot;
        }
        const auto status = fields.at(0);
        auto path = DecodeHex(fields.at(1));
        if (status.size() != 1 || !std::string_view{"AMDTUS"}.contains(status.front()) || !IsRepositoryPath(path) ||
            fields.at(1) <= previous)
        {
            break;
        }
        previous = fields.at(1);
        snapshot.Selection.Changes.push_back({.Status = status.front(), .Path = std::move(path)});
    }
    return std::unexpected("Git 快照记录无效、重复、未排序或缺少结束记录");
}

[[nodiscard]] bool PublishedFile(const fs::path& file, const fs::path& directory, std::string_view prefix)
{
    const auto name = PathToUtf8(file.filename());
    return file.is_absolute() && file == file.lexically_normal() && file.parent_path() == directory &&
           name.starts_with(prefix) && name.ends_with(".json") && Alphabet(name, kTargetChars);
}

[[nodiscard]] bool SamePath(const fs::path& first, const fs::path& second)
{
    std::error_code error;
    return fs::equivalent(first, second, error) && !error;
}

[[nodiscard]] bool RegularFile(const fs::path& path)
{
    std::error_code error;
    return fs::is_regular_file(path, error) && !error;
}

[[nodiscard]] bool MatchesResponse(const Json& query, std::size_t position, std::string_view kind, unsigned int version,
                                   const fs::path& path)
{
    const auto& requests = Field(query, "requests");
    const auto& responses = Field(query, "responses");
    if (!requests.is_array() || requests.size() != 2 || !responses.is_array() || responses.size() != 2)
    {
        return false;
    }
    const auto& request = requests.at(position);
    const auto& response = responses.at(position);
    return Text(Field(request, "kind")) == kind && Field(request, "version") == version &&
           Text(Field(response, "kind")) == kind && Field(Field(response, "version"), "major") == version &&
           Field(response, "jsonFile") == PathToUtf8(path.filename());
}

[[nodiscard]] std::expected<Json, std::string> ValidatePublication(const Invocation& command, const Json& manifest)
{
    if (!Field(manifest, "version").is_number_unsigned() || Field(manifest, "version") != 1 ||
        !Field(manifest, "toolVersion").is_number_unsigned() || Field(manifest, "toolVersion") != 1)
    {
        return std::unexpected("影响图发布版本不匹配");
    }
    const auto runId = Text(Field(manifest, "runId"));
    const auto source = Path(Text(Field(manifest, "sourceRoot")));
    const auto graph = Path(Text(Field(manifest, "graphRoot")));
    const auto tool = Path(Text(Field(manifest, "toolPath")));
    const auto rules = Path(Text(Field(manifest, "rules")));
    if (!Alphabet(runId, kIdChars) || (!command.Preview && command.RunId != runId) ||
        command.Platform != Text(Field(manifest, "platform")) || command.Config != Text(Field(manifest, "config")) ||
        command.Kind != Text(Field(manifest, "kind")) || command.LinkMode != Text(Field(manifest, "linkMode")))
    {
        return std::unexpected("影响图的运行标识或配置身份不匹配");
    }

    std::error_code error;
    const auto cwd = fs::current_path(error);
    if (error || !source.is_absolute() || !graph.is_absolute() || !tool.is_absolute() || !RegularFile(tool) ||
        !SamePath(cwd, source) || !SamePath(command.Manifest, graph / "Affected/Manifest.json") ||
        !SamePath(rules, source / "cmake/Testing/AffectedRules.json") ||
        Path(Text(Field(manifest, "registrations"))).lexically_normal() != graph / "Affected/Registrations.json")
    {
        return std::unexpected("影响图的源码根、构建根、工具或规则路径不匹配");
    }

    const auto reply = graph / ".cmake/api/v1/reply";
    const auto index = Path(Text(Field(manifest, "index")));
    const auto model = Path(Text(Field(manifest, "codemodel")));
    const auto cmakeFiles = Path(Text(Field(manifest, "cmakeFiles")));
    if (!PublishedFile(index, reply, "index-") || !PublishedFile(model, reply, "codemodel-v2-") ||
        !PublishedFile(cmakeFiles, reply, "cmakeFiles-v1-"))
    {
        return std::unexpected("影响图的 File API 应答路径无效");
    }
    fs::directory_iterator entries{reply, error};
    for (; !error && entries != fs::directory_iterator{}; entries.increment(error))
    {
        const auto& path = entries->path();
        if (PublishedFile(path, reply, "index-") && path != index)
        {
            return std::unexpected("影响图的 File API 索引已被替换");
        }
    }
    if (error)
    {
        return std::unexpected("无法检查当前 File API 索引");
    }
    const auto indexDocument = ReadAffectedDocument(index);
    const auto requestDocument = ReadAffectedDocument(graph / ".cmake/api/v1/query/client-pangu-affected/query.json");
    const auto configurationInputs = ReadAffectedDocument(cmakeFiles);
    if (!indexDocument || !requestDocument || !configurationInputs)
    {
        return std::unexpected("影响图缺少 File API 查询、应答或配置输入");
    }
    const auto& query = Field(Field(Field(*indexDocument, "reply"), "client-pangu-affected"), "query.json");
    const auto& paths = Field(*configurationInputs, "paths");
    const auto& originalGlobs = Field(*configurationInputs, "globsDependent");
    if (Text(Field(Field(query, "client"), "runId")) != runId ||
        Field(*requestDocument, "client") != Field(query, "client") ||
        Field(*requestDocument, "requests") != Field(query, "requests") ||
        !MatchesResponse(query, 0, "codemodel", 2, model) || !MatchesResponse(query, 1, "cmakeFiles", 1, cmakeFiles) ||
        Field(*configurationInputs, "kind") != "cmakeFiles" ||
        Field(Field(*configurationInputs, "version"), "major") != 1 ||
        Text(Field(paths, "source")) != Text(Field(manifest, "sourceRoot")) ||
        Text(Field(paths, "build")) != Text(Field(manifest, "graphRoot")) ||
        (originalGlobs.is_null() ? !Field(manifest, "globs").empty() : originalGlobs != Field(manifest, "globs")))
    {
        return std::unexpected("影响图的 File API 请求、应答或生成标识不一致");
    }
    return configurationInputs;
}

[[nodiscard]] bool MatchesPart(std::string_view pattern, std::string_view name)
{
    return std::ranges::equal(pattern, name, [](char token, char value) { return token == '?' || token == value; });
}

[[nodiscard]] bool MatchesGlob(std::string_view pattern, std::string_view name)
{
    const auto wildcard = pattern.find('*');
    if (wildcard == std::string_view::npos)
    {
        return MatchesPart(pattern, name);
    }
    const auto prefix = pattern.substr(0, wildcard);
    const auto suffix = pattern.substr(wildcard + 1);
    return name.size() >= prefix.size() + suffix.size() && MatchesPart(prefix, name.substr(0, prefix.size())) &&
           MatchesPart(suffix, name.substr(name.size() - suffix.size()));
}

[[nodiscard]] std::string GlobCase(std::string text)
{
#if defined(_WIN32) || defined(__APPLE__)
    for (auto& value : text)
    {
        if (value >= 'A' && value <= 'Z')
        {
            value = static_cast<char>(value - 'A' + 'a');
        }
    }
#endif
    return text;
}

[[nodiscard]] bool GlobUnchanged(const Json& glob)
{
    const auto expression = Path(Text(Field(glob, "expression")));
    const auto directory = expression.parent_path();
    const auto pattern = GlobCase(PathToUtf8(expression.filename()));
    const auto& paths = Field(glob, "paths");
    const auto& directories = Field(glob, "listDirectories");
    if (!expression.is_absolute() || directory.empty() ||
        PathToUtf8(directory).find_first_of("*?[") != std::string::npos ||
        pattern.find_first_of("[]\\") != std::string::npos ||
        !Alphabet(pattern, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._- *?") ||
        std::ranges::count(pattern, '*') > 1 || !paths.is_array() || !directories.is_boolean() ||
        Field(glob, "recurse") == true || Field(glob, "followSymlinks") == true || !Field(glob, "relative").is_null())
    {
        return false;
    }

    std::set<fs::path> expected;
    for (const auto& entry : paths)
    {
        const auto path = Path(Text(entry));
        if (!path.is_absolute() || path.parent_path() != directory || !expected.insert(path).second)
        {
            return false;
        }
    }
    std::error_code error;
    fs::directory_iterator entries{directory, error};
    for (; !error && entries != fs::directory_iterator{}; entries.increment(error))
    {
        const auto& entry = *entries;
        if (MatchesGlob(pattern, GlobCase(PathToUtf8(entry.path().filename()))) &&
            (directories == true || !entry.is_directory(error)) && !error && expected.erase(entry.path()) == 0)
        {
            return false;
        }
    }
    return !error && expected.empty();
}

[[nodiscard]] std::expected<std::string, std::string> ReadInputBytes(const fs::path& path)
{
    std::ifstream file{path, std::ios::binary};
    if (!file)
    {
        return std::unexpected("无法读取影响图的输入 [" + PathToUtf8(path) + "]");
    }
    std::string bytes{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    if (file.bad())
    {
        return std::unexpected("无法完整读取影响图的输入 [" + PathToUtf8(path) + "]");
    }
    return bytes;
}

[[nodiscard]] bool HasAnalyzerInputs(const fs::path& source, const std::set<fs::path>& seen)
{
    const auto toolSource = source / "BuildTools/PanguBuildTool";
    std::error_code error;
    // 隔离 CMake 夹具未必包含宿主工具源码，此时发布也没有这组输入。
    if (!fs::exists(toolSource, error))
    {
        return !error;
    }
    if (!seen.contains(toolSource / "CMakeLists.txt") || !seen.contains(toolSource / "Private/Main.cpp"))
    {
        return false;
    }
    // 与 AffectedGraph.cmake 发布的两个单目录 glob 保持一致。
    fs::directory_iterator entries{toolSource / "Private/Affected", error};
    for (; !error && entries != fs::directory_iterator{}; entries.increment(error))
    {
        const auto& path = entries->path();
        const auto name = GlobCase(PathToUtf8(path.filename()));
        if ((name.ends_with(".cpp") || name.ends_with(".h")) && !seen.contains(path))
        {
            return false;
        }
    }
    return !error;
}

[[nodiscard]] bool HasRequiredInputs(const Json& manifest, const Json& cmakeFiles, const std::set<fs::path>& seen)
{
    const auto source = Path(Text(Field(manifest, "sourceRoot")));
    const auto graph = Path(Text(Field(manifest, "graphRoot")));
    if (!seen.contains(Path(Text(Field(manifest, "toolPath"))).lexically_normal()) ||
        !seen.contains(Path(Text(Field(manifest, "rules"))).lexically_normal()) ||
        !seen.contains(graph / "CMakeCache.txt") || !seen.contains(source / "cmake/Testing/AffectedDocs.txt") ||
        !HasAnalyzerInputs(source, seen))
    {
        return false;
    }
    const auto& cmakeInputs = Field(cmakeFiles, "inputs");
    return cmakeInputs.is_array() && !cmakeInputs.empty() &&
           std::ranges::all_of(cmakeInputs,
                               [&](const Json& entry)
                               {
                                   const auto path = Path(Text(Field(entry, "path")));
                                   return !path.empty() && seen.contains((source / path).lexically_normal());
                               });
}

[[nodiscard]] std::string HashInput(const std::string& bytes)
{
    return pg::ddc::HashBytes(std::as_bytes(std::span{bytes})).ToHex();
}

[[nodiscard]] bool MatchesPublishedRules(const Json& manifest, const fs::path& rulesPath, const std::string& ruleBytes)
{
    const auto& inputs = Field(manifest, "inputs");
    if (!inputs.is_array())
    {
        return false;
    }
    const auto record = std::ranges::find_if(
        inputs, [&](const Json& entry) { return Path(Text(Field(entry, "path"))).lexically_normal() == rulesPath; });
    return record != inputs.end() && Text(Field(*record, "sha256")) == HashInput(ruleBytes);
}

[[nodiscard]] Result ValidatePreview(const Json& manifest, const Json& cmakeFiles, const fs::path& rulesPath)
{
    const auto& inputs = Field(manifest, "inputs");
    const auto& globs = Field(manifest, "globs");
    if (Field(manifest, "previewComplete") != true || !inputs.is_array() || inputs.empty() || !globs.is_array())
    {
        return std::unexpected("影响图缺少完整的预览输入证明");
    }
    std::set<fs::path> seen;
    for (const auto& input : inputs)
    {
        const auto path = Path(Text(Field(input, "path"))).lexically_normal();
        const auto expected = Text(Field(input, "sha256"));
        if (!path.is_absolute() || !seen.insert(path).second || expected.size() != 64 || !Alphabet(expected, kHex) ||
            !RegularFile(path))
        {
            return std::unexpected("影响图的预览输入缺失或无效 [" + PathToUtf8(path) + "]");
        }
        if (path == rulesPath)
        {
            continue;
        }
        const auto bytes = ReadInputBytes(path);
        if (!bytes || HashInput(*bytes) != expected)
        {
            return std::unexpected("影响图的预览输入已变化或无法读取 [" + PathToUtf8(path) + "]");
        }
    }
    if (!HasRequiredInputs(manifest, cmakeFiles, seen))
    {
        return std::unexpected("影响图缺少必要的预览输入摘要");
    }
    if (!std::ranges::all_of(globs, GlobUnchanged))
    {
        return std::unexpected("影响图的配置目录成员已变化或无法验证");
    }
    return {};
}

[[nodiscard]] Result ReadDocumentation(const fs::path& source, Request& request)
{
    std::ifstream file{source / "cmake/Testing/AffectedDocs.txt", std::ios::binary};
    if (!file)
    {
        return std::unexpected("无法读取普通文档白名单");
    }
    std::string line;
    while (std::getline(file, line))
    {
        if (line.ends_with('\r'))
        {
            line.pop_back();
        }
        const auto path = line.ends_with('/') ? std::string_view{line}.substr(0, line.size() - 1) : line;
        if (!IsRepositoryPath(path) ||
            !Alphabet(path, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._/-") ||
            (line != "README.md" && !line.starts_with("docs/") && !line.starts_with("wiki/")) ||
            (!line.ends_with('/') && !line.ends_with(".md")) || !request.Documentation.insert(line).second)
        {
            return std::unexpected("普通文档白名单无效");
        }
    }
    if (file.bad() || request.Documentation.empty())
    {
        return std::unexpected("普通文档白名单为空或无法读取");
    }
    return {};
}

[[nodiscard]] std::expected<Decision, std::string> StalePublication(const Invocation& command, const Request& request,
                                                                    std::string reason)
{
    if (!command.Preview)
    {
        return std::unexpected(std::move(reason));
    }
    Decision decision{
        .Mode = "fallback",
        .Strategy = request.Strategy,
        .BaseOid = request.BaseOid,
        .ChangedCount = request.Changes.size(),
        .Reasons = {std::move(reason)},
    };
    if (!request.Manual.empty())
    {
        decision.Reasons.emplace_back("当前图发布不可用，手选领域尚未验证");
    }
    return decision;
}

[[nodiscard]] Result ReadAreaBuildTargets(const Invocation& command, const Graph& graph, Decision& decision)
{
    std::ifstream catalog{graph.GraphRoot / "PanguTestAreas.txt"};
    std::map<std::string, std::string> targets;
    for (std::string line; std::getline(catalog, line);)
    {
        std::istringstream row{line};
        std::string area;
        std::string tier;
        std::string target;
        std::string extra;
        if (!(row >> area >> tier >> target) || (row >> extra) || !Alphabet(target, kTargetChars))
        {
            return std::unexpected("测试领域目录行无效");
        }
        if (tier == command.Tier && decision.Areas.contains(area) && !targets.emplace(area, target).second)
        {
            return std::unexpected("测试领域目录有重复条目 [" + area + "]");
        }
    }
    if (catalog.bad() || targets.size() != decision.Areas.size())
    {
        return std::unexpected("测试领域目录缺少本层级的领域");
    }
    decision.Targets.clear();
    for (const auto& [area, target] : targets)
    {
        const auto ids = graph.IdsByName.find(target);
        if (ids == graph.IdsByName.end() || ids->second.size() != 1 ||
            graph.TargetsById.at(*ids->second.begin()).Type != "UTILITY" || !decision.Targets.insert(target).second)
        {
            return std::unexpected("测试领域目录指定无效的聚合目标 [" + area + "]");
        }
    }
    return {};
}

[[nodiscard]] std::expected<Decision, std::string> Analyze(const Invocation& command, Request& request)
{
    const auto manifest = ReadAffectedDocument(command.Manifest);
    if (!manifest)
    {
        return StalePublication(command, request, manifest.error());
    }
    const auto configurationInputs = ValidatePublication(command, *manifest);
    if (!configurationInputs)
    {
        return StalePublication(command, request, configurationInputs.error());
    }
    const auto rulesPath = Path(Text(Field(*manifest, "rules"))).lexically_normal();
    auto ruleBytes = ReadInputBytes(rulesPath);
    if (!ruleBytes)
    {
        return StalePublication(command, request, ruleBytes.error());
    }
    if (!MatchesPublishedRules(*manifest, rulesPath, *ruleBytes))
    {
        return StalePublication(command, request, "影响图的规则缺少发布摘要或已变化 [" + PathToUtf8(rulesPath) + "]");
    }
    if (command.Preview)
    {
        const auto freshness = ValidatePreview(*manifest, *configurationInputs, rulesPath);
        if (!freshness)
        {
            return StalePublication(command, request, freshness.error());
        }
    }

    const auto graph = ReadGraph(*manifest, command.Manifest);
    if (!graph)
    {
        return StalePublication(command, request, graph.error());
    }
    if (const auto docs = ReadDocumentation(graph->SourceRoot, request); !docs)
    {
        return std::unexpected(docs.error());
    }
    std::istringstream stream{std::move(*ruleBytes)};
    const auto document = ParseAffectedDocument(stream, rulesPath);
    if (!document)
    {
        return std::unexpected(document.error());
    }
    const auto rules = ParseRules(*document);
    if (!rules)
    {
        return std::unexpected(rules.error());
    }
    auto decision = Select(*graph, request, *rules);
    if (decision && decision->Mode == "selected")
    {
        if (const auto targets = ReadAreaBuildTargets(command, *graph, *decision); !targets)
        {
            return StalePublication(command, request, targets.error());
        }
    }

    // 发布者在修改生成文件之前撤销 Manifest，仅在成功生成后发布新一代。
    // 如果读取期间发生重配置，舍弃这次结果，即使此前读到的目标和注册均能解析。
    const auto current = ReadAffectedDocument(command.Manifest);
    if (!current || *current != *manifest)
    {
        return StalePublication(command, request, "分析期间影响图发布已变化，请重试");
    }
    return decision;
}

[[nodiscard]] std::string Csv(const std::set<std::string>& values)
{
    std::string result;
    for (const auto& value : values)
    {
        if (!result.empty())
        {
            result.push_back(',');
        }
        result.append(value);
    }
    return result;
}

[[nodiscard]] Result WriteReport(const Invocation& command, const Snapshot& snapshot, const Decision& decision)
{
    const Json report{
        {"version", 1},
        {"runId", command.RunId},
        {"mode", decision.Mode},
        {"areas", decision.Areas},
        {"targets", decision.Targets},
        {"tier", command.Tier},
        {"platform", command.Platform},
        {"config", command.Config},
        {"kind", command.Kind},
        {"linkMode", command.LinkMode},
        {"branch", snapshot.Branch},
        {"branchHex", snapshot.BranchHex},
        {"headOid", snapshot.HeadOid},
        {"strategy", decision.Strategy},
        {"baseOid", decision.BaseOid},
        {"changedCount", decision.ChangedCount},
        {"automatic", decision.Automatic},
        {"manual", decision.Manual},
        {"excluded", decision.Excluded},
        {"reasons", decision.Reasons},
        {"limited", decision.Limited},
    };
    auto temporary = command.Report;
    temporary += "." + command.RunId + ".tmp";
    std::error_code error;
    if (fs::exists(command.Report, error) || error)
    {
        return std::unexpected("本次影响测试报告路径已存在或无法检查");
    }
    // Git 在 POSIX 上允许非 UTF-8 文件名。控制协议不传路径，文本报告用替换字符显示。
    const auto contents = report.dump(-1, ' ', true, Json::error_handler_t::replace) + '\n';
#ifdef __APPLE__
    // 系统 libc++ 不支持 noreplace，沿用 C 库的独占创建模式。
    std::unique_ptr<std::FILE, decltype(&std::fclose)> output(std::fopen(temporary.c_str(), "wbx"), &std::fclose);
    if (!output)
    {
        return std::unexpected("无法创建影响测试临时报告");
    }
    const auto bytes = std::fwrite(contents.data(), 1, contents.size(), output.get());
    const bool written = std::fclose(output.release()) == 0 && bytes == contents.size();
#else
    // openmode 由标准库定义，Windows STL 的标志位类型可能为有符号。
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    std::ofstream output{temporary, std::ios::binary | std::ios::noreplace};
    if (!output)
    {
        return std::unexpected("无法创建影响测试临时报告");
    }
    output << contents;
    output.close();
    const bool written = static_cast<bool>(output);
#endif
    if (written)
    {
        fs::rename(temporary, command.Report, error);
        if (!error)
        {
            return {};
        }
    }
    fs::remove(temporary, error);
    return std::unexpected("无法发布影响测试报告");
}

void WriteDiagnostic(const Invocation& command, const Decision& decision)
{
    std::cerr << command.Tier << " | " << decision.Strategy << ' ' << decision.BaseOid << " | " << decision.ChangedCount
              << " 个变更\n";
    for (const auto& reason : decision.Reasons)
    {
        std::cerr << reason << '\n';
    }
    if (!decision.ExcludedAreas.empty())
    {
        std::cerr << "排除更高层级领域 " << Csv(decision.ExcludedAreas) << '\n';
    }
    if (decision.Mode == "fallback")
    {
        std::cerr << "回退至完整 " << command.Tier << " 层级\n";
    }
    else
    {
        std::cerr << "执行领域 " << Csv(decision.Areas) << '\n';
    }
}
} // namespace

int RunAffectedTests(std::span<const fs::path> args)
{
    const auto command = ParseOptions(args);
    if (!command)
    {
        std::cerr << command.error() << '\n';
        return 2;
    }
    auto snapshot = ReadSnapshot(std::cin, *command);
    if (!snapshot)
    {
        std::cerr << snapshot.error() << '\n';
        return 1;
    }
    auto decision = Analyze(*command, snapshot->Selection);
    if (!decision)
    {
        std::cerr << decision.error() << '\n';
        return 1;
    }
    if (decision->Mode == "skip")
    {
        std::cerr << "无变更或普通文档变更应在调用分析器前处理\n";
        return 1;
    }
    for (const auto& area : decision->Manual)
    {
        decision->Reasons.push_back("手选 -> " + area);
    }
    if (decision->Mode == "fallback")
    {
        decision->Areas.clear();
        decision->Targets.clear();
    }
    if (!command->Preview)
    {
        if (const auto written = WriteReport(*command, *snapshot, *decision); !written)
        {
            std::cerr << written.error() << '\n';
            return 1;
        }
    }
    WriteDiagnostic(*command, *decision);
    std::cout << "v1|" << decision->Mode << '|' << Csv(decision->Areas) << '|' << Csv(decision->Targets) << '\n';
    return 0;
}
} // namespace pg::build::affected
