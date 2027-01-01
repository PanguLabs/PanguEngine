#include "ProjectManifest.h"
#include "BuiltinCook.h"
#include "PathEncoding.h"
#include "PluginJson.h"
#include "PluginManifest.h"
#include "PreviewStage.h"
#include "StageRequest.h"
#include "WindowSettings.h"
#include <WindowTypes.h>

// toml++ 通过公开的聚合头提供解析接口，include-cleaner 无法识别该边界。
#include <toml++/toml.h> // IWYU pragma: keep

#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetScan.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build::project
{
namespace
{
namespace fs = std::filesystem;
using asset::detail::FoldName;
using asset::detail::IsReservedDeviceName;
using asset::detail::IsValidUtf8;
using asset_tools::FoldAssetPath;
using plugin::AppendQuoted;
using plugin::PathToUtf8;

struct PluginRequest
{
    std::string Id;
    std::vector<std::string> Modules;
};

struct ProjectManifest
{
    fs::path Path;
    std::string Name;
    std::string Game;
    std::optional<std::string> Editor;
    std::string StageId;
    std::optional<fs::path> AssetPolicy;
    std::vector<PluginRequest> GamePlugins;
    std::vector<PluginRequest> EditorPlugins;
    window::Settings Window;
};

[[nodiscard]] std::unexpected<std::string> Failure(const fs::path& path, std::string_view reason)
{
    return std::unexpected(PathToUtf8(path, true) + ": " + std::string(reason));
}

[[nodiscard]] bool IsSafeName(std::string_view value)
{
    return !value.empty() &&
           value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
               std::string_view::npos &&
           !IsReservedDeviceName(value);
}

[[nodiscard]] bool IsModuleNamespace(std::string_view value)
{
    // Module Query 使用清单名作为 C++23 命名空间，项目显示名不受此约束。
    constexpr auto kKeywords = std::to_array<std::string_view>({
        "alignas",     "alignof",   "and",        "and_eq",    "asm",      "auto",         "bitand",
        "bitor",       "bool",      "break",      "case",      "catch",    "char",         "char8_t",
        "char16_t",    "char32_t",  "class",      "compl",     "concept",  "const",        "consteval",
        "constexpr",   "constinit", "const_cast", "continue",  "co_await", "co_return",    "co_yield",
        "decltype",    "default",   "delete",     "do",        "double",   "dynamic_cast", "else",
        "enum",        "explicit",  "export",     "extern",    "false",    "float",        "for",
        "friend",      "goto",      "if",         "inline",    "int",      "long",         "mutable",
        "namespace",   "new",       "noexcept",   "not",       "not_eq",   "nullptr",      "operator",
        "or",          "or_eq",     "private",    "protected", "public",   "register",     "reinterpret_cast",
        "requires",    "return",    "short",      "signed",    "sizeof",   "static",       "static_assert",
        "static_cast", "struct",    "switch",     "template",  "this",     "thread_local", "throw",
        "true",        "try",       "typedef",    "typeid",    "typename", "union",        "unsigned",
        "using",       "virtual",   "void",       "volatile",  "wchar_t",  "while",        "xor",
        "xor_eq",
    });
    const bool startsWithDigit = value.find_first_of("0123456789") == 0;
    const bool reservedPrefix = value.starts_with('_') && value.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 1;
    return IsSafeName(value) && !startsWithDigit && !reservedPrefix && !value.contains('-') && !value.contains("__") &&
           !std::ranges::contains(kKeywords, value);
}

// NOLINTNEXTLINE(misc-include-cleaner)
[[nodiscard]] auto Field(const toml::table* table, std::string_view key)
{
    // NOLINTNEXTLINE(misc-include-cleaner)
    return toml::node_view{table == nullptr ? nullptr : table->get(key)};
}

[[nodiscard]] std::expected<std::vector<PluginRequest>, std::string>
ParsePluginRequests(toml::node_view<const toml::node> node, // NOLINT(misc-include-cleaner)
                    std::string_view field, const fs::path& path)
{
    std::vector<PluginRequest> requests;
    if (!node)
    {
        return requests;
    }
    const auto* entries = node.as_array();
    if (entries == nullptr)
    {
        return Failure(path, std::string(field) + " must be an array");
    }
    for (const auto& entry : *entries)
    {
        const auto* request = entry.as_table();
        auto id = Field(request, "id").value<std::string>();
        const auto* modules = Field(request, "modules").as_array();
        if (!id || !plugin::IsValidPluginId(*id) || modules == nullptr)
        {
            return Failure(path, std::string(field) + " requires a plugin id and a modules array");
        }
        PluginRequest parsed{.Id = *std::move(id), .Modules = {}};
        for (const auto& module : *modules)
        {
            auto name = module.value<std::string>();
            if (!name || !IsSafeName(*name))
            {
                return Failure(path, std::string(field) + " modules must contain safe module names");
            }
            parsed.Modules.push_back(*std::move(name));
        }
        requests.push_back(std::move(parsed));
    }
    return requests;
}

[[nodiscard]] std::expected<void, std::string> CheckEmptyProject(const fs::path& root)
{
    std::error_code error;
    if (fs::symlink_status(root, error).type() == fs::file_type::not_found)
    {
        return {};
    }
    const fs::recursive_directory_iterator end;
    for (fs::recursive_directory_iterator it(root, error); !error && it != end; it.increment(error))
    {
        const auto name = it->path().filename();
        const auto spelling = asset_tools::TryAssetPathUtf8(name);
        if (!spelling)
        {
            return Failure(root, "Cannot classify an asset path with invalid encoding");
        }
        const auto key =
            asset_tools::HasPortableAssetPath(name) ? PathToUtf8(fs::path(FoldAssetPath(name))) : FoldName(*spelling);
        const auto role = asset_tools::ClassifyAssetFile(key);
        if ((role == asset_tools::FileRole::kNativeSource || role == asset_tools::FileRole::kSidecar ||
             role == asset_tools::FileRole::kExternalSource) &&
            !it->is_directory(error))
        {
            return Failure(it->path(), "Author assets require AssetStage.json");
        }
    }
    if (error)
    {
        return Failure(root, error.message());
    }
    return {};
}

[[nodiscard]] std::expected<ProjectManifest, std::string> ParseManifest(const fs::path& path, bool requireStage = false,
                                                                        const fs::path& explicitPolicy = {},
                                                                        std::string_view target = kPreviewPlatform)
{
    // POSIX 路径可含任意非空字节，必须先验证写入 JSON 的根路径。
    if (!IsValidUtf8(PathToUtf8(path, true)))
    {
        return Failure(path, "Project manifest path is not valid UTF-8");
    }
    std::error_code error;
    if (!fs::is_regular_file(path, error))
    {
        return Failure(path, error ? error.message() : "Project manifest must be a regular file");
    }
    // NOLINTNEXTLINE(misc-include-cleaner)
    const auto parsed = toml::parse_file(path.u8string());
    if (!parsed)
    {
        return Failure(path, parsed.error().description());
    }
    const auto& root = parsed.table();
    const auto policy = (path.parent_path() / (explicitPolicy.empty() ? fs::path("AssetStage.json") : explicitPolicy))
                            .lexically_normal();
    const bool assetStage =
        requireStage || !explicitPolicy.empty() || fs::symlink_status(policy, error).type() != fs::file_type::not_found;
    auto window = ParseWindowSettings(root);
    if (!window)
    {
        return Failure(path, window.error());
    }
    const auto project = Field(&root, "project");
    auto name = Field(project.as_table(), "name").value<std::string>();
    if (!name || !IsSafeName(*name))
    {
        return Failure(path, "[project].name must be a safe build name and path component");
    }
    const auto modules = Field(&root, "modules");
    auto game = Field(modules.as_table(), "game").value<std::string>();
    if (!game || !IsModuleNamespace(*game))
    {
        return Failure(path, "[modules].game must be a safe path component and non-reserved C++ namespace identifier");
    }
    const auto editorNode = Field(modules.as_table(), "editor");
    auto editor = editorNode.value<std::string>();
    if (editorNode && (!editor || !IsModuleNamespace(*editor)))
    {
        return Failure(path,
                       "[modules].editor must be a safe path component and non-reserved C++ namespace identifier");
    }
    for (const auto* module : {&*game, editor ? &*editor : nullptr})
    {
        if (module == nullptr)
        {
            continue;
        }
        const auto moduleDir = path.parent_path() / "Source" / *module;
        if (!fs::is_directory(moduleDir, error))
        {
            return Failure(path, "Missing module directory " + PathToUtf8(moduleDir, true) +
                                     (error ? ": " + error.message() : ""));
        }
    }
    const auto plugins = Field(&root, "plugins");
    if (plugins && !plugins.is_table())
    {
        return Failure(path, "[plugins] must be a table");
    }
    auto gamePlugins = ParsePluginRequests(Field(plugins.as_table(), "game"), "plugins.game", path);
    if (!gamePlugins)
    {
        return std::unexpected(std::move(gamePlugins).error());
    }
    auto editorPlugins = ParsePluginRequests(Field(plugins.as_table(), "editor"), "plugins.editor", path);
    if (!editorPlugins)
    {
        return std::unexpected(std::move(editorPlugins).error());
    }
    if (assetStage)
    {
        const auto id = asset_tools::ParseAssetId(Field(project.as_table(), "id").value_or(std::string_view{}));
        if (!id || path.filename() != "Project.toml")
        {
            return Failure(path, "Stage requires Project.toml with a persistent nonzero [project].id");
        }
        if (!IsValidUtf8(PathToUtf8(policy, true)) ||
            fs::symlink_status(policy, error).type() != fs::file_type::regular)
        {
            return Failure(policy, "Asset Stage policy must be a regular file");
        }
        const auto settings = ReadProjectAssetSettings(policy, path.parent_path(), *id, target);
        if (!settings)
        {
            return Failure(policy, settings.error().Key + " " + settings.error().Reason);
        }
        return ProjectManifest{
            .Path = path,
            .Name = *std::move(name),
            .Game = *std::move(game),
            .Editor = std::move(editor),
            .StageId = asset_tools::FormatAssetId(*id),
            .AssetPolicy = policy,
            .GamePlugins = *std::move(gamePlugins),
            .EditorPlugins = *std::move(editorPlugins),
            .Window = *settings,
        };
    }
    if (Field(project.as_table(), "id"))
    {
        return Failure(path, "Stage project identity requires AssetStage.json");
    }
    if (auto checked = CheckEmptyProject(path.parent_path() / "Assets"); !checked)
    {
        return std::unexpected(checked.error());
    }
    return ProjectManifest{
        .Path = path,
        .Name = *std::move(name),
        .Game = *std::move(game),
        .Editor = std::move(editor),
        .GamePlugins = *std::move(gamePlugins),
        .EditorPlugins = *std::move(editorPlugins),
        .Window = std::move(*window),
    };
}

[[nodiscard]] std::expected<std::vector<fs::path>, std::string> FindManifestPaths(const fs::path& engineRoot)
{
    std::error_code error;
    const auto engine = fs::absolute(engineRoot, error).lexically_normal();
    if (error || !fs::is_directory(engine, error))
    {
        return Failure(engineRoot, error ? error.message() : "Engine root must be a directory");
    }
    const auto projects = engine / "Projects";
    if (!fs::exists(projects, error))
    {
        if (error)
        {
            return Failure(projects, error.message());
        }
        return std::vector<fs::path>{};
    }
    std::vector<fs::path> paths;
    const fs::directory_iterator end;
    for (auto child = fs::directory_iterator(projects, error); !error && child != end; child.increment(error))
    {
        if (!child->is_directory(error))
        {
            continue;
        }
        const auto path = child->path() / "Project.toml";
        if (fs::exists(path, error))
        {
            paths.push_back(path);
        }
        if (error)
        {
            return Failure(path, error.message());
        }
    }
    if (error)
    {
        return Failure(projects, error.message());
    }
    std::ranges::sort(paths);
    return paths;
}

[[nodiscard]] std::expected<void, std::string> CheckDuplicates(std::span<const ProjectManifest> projects)
{
    std::map<std::string, fs::path> names;
    std::map<std::string, fs::path> modules;
    for (const auto& project : projects)
    {
        const auto [previous, inserted] = names.try_emplace(FoldName(project.Name), project.Path);
        if (!inserted)
        {
            return Failure(project.Path, "Duplicate project name " + project.Name + " also declared in " +
                                             PathToUtf8(previous->second, true));
        }
        for (const auto* module : {&project.Game, project.Editor ? &*project.Editor : nullptr})
        {
            if (module == nullptr)
            {
                continue;
            }
            const auto [owner, added] = modules.try_emplace(FoldName(*module), project.Path);
            if (!added)
            {
                return Failure(project.Path, "Duplicate module name " + *module + " also declared in " +
                                                 PathToUtf8(owner->second, true));
            }
        }
    }
    return {};
}

void AppendStrings(std::string& output, std::span<const std::string> values)
{
    output += '[';
    for (const auto& value : values)
    {
        if (output.back() != '[')
        {
            output += ',';
        }
        AppendQuoted(output, value);
    }
    output += ']';
}

void AppendRequests(std::string& output, std::span<const PluginRequest> requests)
{
    output += '[';
    for (const auto& request : requests)
    {
        if (output.back() != '[')
        {
            output += ',';
        }
        output += R"({"id":)";
        AppendQuoted(output, request.Id);
        output += R"(,"modules":)";
        AppendStrings(output, request.Modules);
        output += '}';
    }
    output += ']';
}

[[nodiscard]] std::string ToJson(std::span<const ProjectManifest> projects)
{
    std::string output{"["};
    for (const auto& project : projects)
    {
        if (output.back() != '[')
        {
            output += ',';
        }
        output += R"({"root":)";
        AppendQuoted(output, PathToUtf8(project.Path.parent_path(), true));
        output += R"(,"manifest":)";
        AppendQuoted(output, PathToUtf8(project.Path, true));
        output += R"(,"name":)";
        AppendQuoted(output, project.Name);
        output += R"(,"game":)";
        AppendQuoted(output, project.Game);
        output += R"(,"editor":)";
        if (project.Editor)
        {
            AppendQuoted(output, *project.Editor);
        }
        else
        {
            output += "null";
        }
        output += R"(,"assetPolicy":)";
        if (project.AssetPolicy)
        {
            AppendQuoted(output, PathToUtf8(*project.AssetPolicy, true));
            output += R"(,"projectId":)";
            AppendQuoted(output, project.StageId);
        }
        else
        {
            output += "null";
        }
        output += R"(,"window":{"title":)";
        AppendQuoted(output, project.Window.Title);
        output += R"(,"width":)" + std::to_string(project.Window.Content.Width);
        output += R"(,"height":)" + std::to_string(project.Window.Content.Height);
        output += R"(,"mode":)";
        AppendQuoted(output, project.Window.Display == window::Mode::kWindowed ? "Windowed" : "Borderless");
        output += project.Window.Resizable ? R"(,"resizable":true})" : R"(,"resizable":false})";
        output += R"(,"plugins":{"game":)";
        AppendRequests(output, project.GamePlugins);
        output += R"(,"editor":)";
        AppendRequests(output, project.EditorPlugins);
        output += "}}";
    }
    return output + ']';
}
} // namespace

std::expected<std::string, std::string> DiscoverProjectsJson(const fs::path& engineRoot,
                                                             const std::optional<fs::path>& projectSelection,
                                                             bool assetStage, const fs::path& explicitPolicy,
                                                             std::string_view target)
{
    if (target.empty())
    {
        target = kPreviewPlatform;
    }
    if (!detail::IsBuiltinCookTarget(target))
    {
        return Failure(engineRoot, "Unsupported asset target");
    }
    std::vector<ProjectManifest> projects;
    if (projectSelection)
    {
        std::error_code error;
        auto path = fs::absolute(*projectSelection, error).lexically_normal();
        if (error)
        {
            return Failure(*projectSelection, error.message());
        }
        if (fs::is_directory(path, error))
        {
            path /= "Project.toml";
        }
        auto project = ParseManifest(path, assetStage, explicitPolicy, target);
        if (!project)
        {
            return std::unexpected(std::move(project).error());
        }
        projects.push_back(*std::move(project));
    }
    else
    {
        const auto paths = FindManifestPaths(engineRoot);
        if (!paths)
        {
            return std::unexpected(paths.error());
        }
        projects.reserve(paths->size());
        for (const auto& path : *paths)
        {
            auto project = ParseManifest(path, false, {}, target);
            if (!project)
            {
                return std::unexpected(std::move(project).error());
            }
            projects.push_back(*std::move(project));
        }
    }
    if (const auto checked = CheckDuplicates(projects); !checked)
    {
        return std::unexpected(checked.error());
    }
    return ToJson(projects);
}
} // namespace pg::build::project
