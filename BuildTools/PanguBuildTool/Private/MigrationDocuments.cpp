#include "MigrationDocuments.h"

#include "AssetMigration.h"
#include "BuiltinCookCommand.h"
#include "SceneJson.h"
#include "StageCommand.h"
#include "StageDirectory.h"

#include <AssetPath.h>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <toml++/toml.h> // IWYU pragma: keep
#include <utility>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using Path = fs::path;
using Json = nlohmann::json;
using asset_tools::AssetPathUtf8;
using migration::Files;

[[nodiscard]] ToolResult<void> ConvertDocuments(const MigrationPlan& plan, Files& files)
{
    for (const auto& [oldName, newName] : plan.Documents)
    {
        auto source = files.extract("Assets/" + oldName);
        if (!newName.ends_with(".material"))
        {
            auto doc = Json::parse(source.mapped(), nullptr, false);
            if (!doc.is_object())
            {
                return std::unexpected(oldName + " 无效作者文档");
            }
            doc.update(Json{{"version", 2}, {"asset", plan.Ids.at(newName)}});
            for (const auto& field : plan.Fields)
            {
                if (field.Document != oldName)
                {
                    continue;
                }
                // Pointer 来自本轮 Schema 盘点，不能由外部任意指定。
                auto& value = doc.at(Json::json_pointer(field.Pointer));
                value.at("json") = Json{{"asset", plan.Ids.at(field.Target)}, {"subId", 0}}.dump();
                value.at("reference") = nullptr;
            }
            source.mapped() = doc.dump(2) + "\n";
        }
        source.key() = "Assets/" + newName;
        if (!files.insert(std::move(source)).inserted)
        {
            return std::unexpected(newName + " 目标已存在");
        }
    }
    for (const auto& [texture, material] : plan.Materials)
    {
        const Json doc{{"version", 1}, {"asset", plan.Ids.at(material)}, {"baseColorTexture", plan.Ids.at(texture)}};
        files.emplace("Assets/" + material, doc.dump(2) + "\n");
    }
    for (const auto* sources : {&plan.Meshes, &plan.Textures})
    {
        for (const auto& key : *sources)
        {
            const Json meta{
                {"version", 1},
                {"asset", plan.Ids.at(key)},
                {"importer", sources == &plan.Meshes ? "StaticMesh" : "BaseColorTexture"},
                {"settings", Json::object()},
            };
            files.try_emplace("Assets/" + key + ".meta", meta.dump(2) + "\n");
        }
    }
    return {};
}

// 盘点也包含注释里的路径提示。仅匹配实际代码中的四种表达式，忽略代码空白，保留字面量内的空白。
[[nodiscard]] std::string CodeBeforeLiteral(std::string_view text)
{
    std::string code;
    while (!text.empty())
    {
        if (text.starts_with("//") || text.starts_with("/*"))
        {
            const bool block = text.starts_with("/*");
            const auto end = text.find(block ? "*/" : "\n", 2);
            if (end == std::string_view::npos)
            {
                return {};
            }
            text.remove_prefix(end + (block ? 2U : 1U));
            continue;
        }
        const auto first = text.front();
        if (first == '"' || first == '\'')
        {
            std::size_t end = 1;
            while (end < text.size() && text.at(end) != first)
            {
                end += text.at(end) == '\\' ? 2U : 1U;
            }
            if (end >= text.size())
            {
                return {};
            }
            code += text.substr(0, end + 1);
            text.remove_prefix(end + 1);
            continue;
        }
        if (!std::string_view(" \t\r\n\v\f").contains(first))
        {
            code += first;
        }
        text.remove_prefix(1);
    }
    return code;
}

struct Entrypoint
{
    std::string_view File;
    std::string_view Expression;
    std::string_view Document;
    bool Virtual{};
    bool Applied{};

    [[nodiscard]] bool Matches(std::string_view prefix) const
    {
        if (!prefix.ends_with(Expression))
        {
            return false;
        }
        prefix.remove_suffix(Expression.size());
        // 不把 other_game.Start 或 other_workspace.Register 当作目标对象。
        return Expression.starts_with('(') || prefix.empty() ||
               (prefix.back() != '_' && std::isalnum(static_cast<unsigned char>(prefix.back())) == 0);
    }
};

[[nodiscard]] ToolResult<void> UpdateEntrypoints(const MigrationPlan& plan, Files& files)
{
    constexpr std::string_view kModule = "Source/OriginGame/OriginGameModule.cpp";
    constexpr std::string_view kTests = "Tests/DoorTrajectoryTests.cpp";
    constexpr std::string_view kScene = "Scenes/origin.scene.json";
    std::array entries{
        Entrypoint{.File = kModule, .Expression = "(scene==", .Document = kScene, .Virtual = true},
        Entrypoint{.File = kTests, .Expression = "game.Start(\"OriginGame\",", .Document = kScene, .Virtual = true},
        Entrypoint{.File = kTests, .Expression = "workspace.Register(kScene,assets/", .Document = kScene},
        Entrypoint{
            .File = kTests,
            .Expression = "workspace.Register(kPanel,assets/",
            .Document = "Prefabs/panel.prefab.json",
        },
    };
    // 逆序替换使所有字节偏移始终相对原文件。只处理已经确认语义的选择项和工作区登记。
    for (auto site = plan.CallSites.rbegin(); site != plan.CallSites.rend(); ++site)
    {
        const auto found = plan.Documents.find(site->Value);
        if (found == plan.Documents.end() || (site->File != kModule && site->File != kTests))
        {
            continue;
        }
        auto& bytes = files.at(site->File);
        if (site->Offset == 0 || site->Offset > bytes.size() ||
            bytes.compare(site->Offset - 1, site->Value.size() + 2, "\"" + site->Value + "\"") != 0)
        {
            return std::unexpected(site->File + " 调用点已变化");
        }
        const auto before = CodeBeforeLiteral(std::string_view(bytes).substr(0, site->Offset - 1));
        for (auto& entry : entries)
        {
            if (site->File != entry.File || site->Value != entry.Document || !entry.Matches(before))
            {
                continue;
            }
            if (entry.Applied)
            {
                return std::unexpected(site->File + " 迁移入口不唯一 " + site->Value);
            }
            bytes.replace(site->Offset, site->Value.size(), (entry.Virtual ? "/Game/" : "") + found->second);
            entry.Applied = true;
        }
    }
    for (const auto& entry : entries)
    {
        if (!entry.Applied)
        {
            return std::unexpected(std::string(entry.File) + " 缺少迁移入口 " + std::string(entry.Expression));
        }
    }
    return {};
}

[[nodiscard]] ToolResult<void> ConvertProject(const MigrationPlan& plan, Files& files)
{
    auto& text = files.at("Project.toml");
    // toml++ 聚合头提供解析和源码位置。
    const auto parsed = toml::parse(text); // NOLINT(misc-include-cleaner)
    if (!parsed)
    {
        return std::unexpected("Project.toml 无法解析");
    }
    const auto& root = parsed.table();
    const auto* assets = root.get_as<toml::table>("assets");
    const auto* project = root.get_as<toml::table>("project");
    const auto* name = project == nullptr ? nullptr : project->get("name");
    const auto* activation = root.get_as<toml::table>("input");
    const auto* initialNode = activation == nullptr ? nullptr : activation->get("initialMappings");
    const auto* mappings = initialNode == nullptr ? nullptr : initialNode->as_array();
    if (assets == nullptr || name == nullptr || mappings == nullptr)
    {
        return std::unexpected("Project.toml 缺少迁移所需的项目或初始映射");
    }
    Json initial = Json::array();
    for (const auto& item : *mappings)
    {
        const auto* row = item.as_table();
        if (row == nullptr || !row->contains("id") || !row->contains("priority"))
        {
            return std::unexpected("Project.toml input.initialMappings 需要表");
        }
        const auto id = row->get("id")->value<std::string>();
        const auto priority = row->get("priority")->value<std::int32_t>();
        if (!id || !priority)
        {
            return std::unexpected("Project.toml input.initialMappings 无效");
        }
        initial.push_back({{"id", *id}, {"priority", *priority}});
    }
    std::set<std::size_t> remove;
    for (const auto* key : migration::kLegacyRegistrations)
    {
        const auto it = assets->find(key);
        if (it == assets->end())
        {
            continue;
        }
        for (auto line = it->first.source().begin.line; line <= it->second.source().end.line; ++line)
        {
            remove.insert(line);
        }
    }
    // 按 TOML 源区间保留其他配置、空行与注释，不重新排版项目清单。
    std::istringstream input(text);
    std::string line;
    std::string output;
    for (std::size_t row = 1; std::getline(input, line); ++row)
    {
        if (remove.contains(row))
        {
            const auto comment = line.find('#');
            if (comment == std::string::npos)
            {
                continue;
            }
            line.erase(0, comment);
        }
        output += line + "\n";
        if (row == name->source().end.line && !plan.OldIds.contains("Project.toml"))
        {
            output += "id = \"" + plan.Ids.at("Project.toml") + "\"\n";
        }
    }
    text = std::move(output);
    Json roots = Json::array();
    for (const auto& key : plan.Registered)
    {
        if (key.ends_with(".scene.json"))
        {
            roots.push_back(plan.Ids.at(plan.Documents.at(key)));
        }
        else if (plan.ExtraReasons.contains(key))
        {
            roots.push_back(plan.Ids.at(key));
        }
    }
    Json policy{
        {"version", 1},
        {"strategy", "shipping"},
        {"mounts", Json::array({{{"virtualPrefix", "/Game"}, {"physicalRoot", "Assets"}, {"owner", "game"}}})},
        {"owners", Json::array({{{"domain", "Project"}, {"id", "game"}, {"declarationKey", "/Project.toml"}}})},
        {"initialMappings", std::move(initial)},
        {"cook", {{"roots", std::move(roots)}}},
        {"cache", {{"mode", "readWrite"}}},
        {"exportedTags", Json::array()},
        {"raw", Json::array()},
        {"window", {{"title", plan.Name}, {"width", 640}, {"height", 480}, {"mode", "Windowed"}, {"resizable", true}}},
    };
    if (!plan.Schema.empty())
    {
        policy.emplace("sceneSchema", "/Game/" + plan.Schema);
    }
    files.emplace("AssetStage.json", policy.dump(2) + "\n");
    return {};
}

[[nodiscard]] bool IsValidationBase(const Path& base)
{
    // 请求本身也可能在旧项目深处。从规范路径逐级检查每个外层项目，只允许其顶层 Build 子树。
    Path child;
    std::error_code error;
    for (auto cursor = base;; cursor = cursor.parent_path())
    {
        if ((fs::exists(cursor / "Project.toml", error) && child != "Build") || error)
        {
            return false;
        }
        if (cursor == cursor.root_path())
        {
            return true;
        }
        child = cursor.filename();
    }
}

[[nodiscard]] bool IsValidationOutput(const Path& path, const Path& parent)
{
    std::error_code error;
    const auto absolute = fs::weakly_canonical(path, error);
    if (error || path.empty() || path.lexically_normal() != absolute)
    {
        return false;
    }
    const auto relative = absolute.lexically_relative(parent);
    if (relative.empty() || relative == "." || *relative.begin() == "..")
    {
        return false;
    }
    // 同级可能还有等待应用的旧项目。禁止在其任一子目录中创建验证输出。
    auto cursor = parent;
    for (const auto& part : relative)
    {
        cursor /= part;
        if (fs::exists(cursor / "Project.toml", error) || error)
        {
            return false;
        }
    }
    return true;
}

[[nodiscard]] ToolResult<void> CheckRequest(const Path& stage, const Path& path)
{
    using cook_request::Field;
    const auto policyBytes = cook_request::ReadRequest(stage / "AssetStage.json");
    const auto requestBytes = cook_request::ReadRequest(path);
    if (!policyBytes || !requestBytes)
    {
        return std::unexpected("缺少 AssetStage.json 或独立 Stage 请求");
    }
    const auto policy = scene::detail::ParseSceneJson(*policyBytes, 64);
    auto request = scene::detail::ParseSceneJson(*requestBytes, 64);
    if (!policy || !policy->is_object() || !request || !request->is_object() || request->contains("buildGraph") ||
        Field(*request, "layout") != "bundle" || Field(*request, "strategy") != "shipping")
    {
        return std::unexpected("需要独立的 Shipping Bundle 请求");
    }
    const auto base = path.parent_path();
    const auto resolve = [&](const Json& object, const char* key) { return cook_request::Path(object, key, base); };
    const auto& mounts = Field(*request, "mounts");
    std::error_code error;
    if (!fs::equivalent(resolve(*request, "projectRoot"), stage, error) || error || !mounts.is_array() ||
        mounts.size() != 1 || !fs::equivalent(resolve(mounts.at(0), "physicalRoot"), stage / "Assets", error) || error)
    {
        return std::unexpected("Stage 请求的项目或挂载与暂存副本不符");
    }
    const auto build = resolve(*request, "buildRoot");
    if (!IsValidationBase(base) || !IsValidationOutput(build, base) ||
        !IsValidationOutput(resolve(*request, "workRoot"), build.lexically_normal()) ||
        !IsValidationOutput(resolve(*request, "destination"), base) ||
        Field(*request, "cache").contains("analysisDirectory"))
    {
        return std::unexpected("验证输出必须隔离在请求目录内");
    }
    // 完整请求只允许重定位来源和补足构建参数，不能绕过原副本的入口、Schema 和发布集合。
    request->at("mounts").at(0).at("physicalRoot") = "Assets";
    for (const auto* key : {
             "projectRoot",
             "projectId",
             "engineRoot",
             "buildRoot",
             "workRoot",
             "destination",
             "target",
             "targetId",
             "layout",
             "tools",
             "supportFiles",
         })
    {
        request->erase(key);
    }
    if (*request != *policy)
    {
        return std::unexpected("独立请求与 AssetStage.json 的策略不一致");
    }
    return {};
}
} // namespace

ToolResult<void> migration::Convert(const MigrationPlan& plan, Files& files)
{
    if (auto converted = ConvertDocuments(plan, files); !converted)
    {
        return converted;
    }
    if (auto updated = UpdateEntrypoints(plan, files); !updated)
    {
        return updated;
    }
    return ConvertProject(plan, files);
}

ToolResult<void> StageMigration(const MigrationPlan& plan, const Path& stagingRoot)
{
    auto snapshot = migration::ReadInputs(plan, stagingRoot);
    if (!snapshot)
    {
        return std::unexpected(snapshot.error());
    }
    auto& [root, files] = *snapshot;
    if (auto converted = migration::Convert(plan, files); !converted)
    {
        return converted;
    }
    std::error_code error;
    fs::create_directories(root, error);
    if (error || !fs::is_directory(root, error) || !fs::is_empty(root, error) || error)
    {
        return std::unexpected("暂存目录必须为空");
    }
    const auto directory = StageDirectory::Open(root);
    if (!directory)
    {
        return std::unexpected("无法固定暂存目录 " + directory.error().Reason);
    }
    for (const auto& [key, content] : files)
    {
        if (auto written = directory->Write(key, std::as_bytes(std::span{content})); !written)
        {
            return std::unexpected(key + " 无法写入暂存副本 " + written.error().Reason);
        }
    }
    return {};
}

ToolResult<StageReceipt> migration::ValidateBundle(const Path& stagingRoot, const Path& request)
{
    std::error_code error;
    const auto stage = fs::canonical(stagingRoot, error);
    if (error)
    {
        return std::unexpected("无法定位暂存目录");
    }
    const auto path = fs::canonical(request, error);
    if (error)
    {
        return std::unexpected("无法定位独立 Stage 请求");
    }
    if (auto checked = CheckRequest(stage, path); !checked)
    {
        return std::unexpected(checked.error());
    }
    const auto receipt = RunStageRequest(path, migration::GenerateId());
    if (!receipt)
    {
        return std::unexpected(receipt.error().Key + " " + AssetPathUtf8(receipt.error().Path) + " " +
                               receipt.error().Reason);
    }
    return *receipt;
}

ToolResult<void> ValidateMigration(const Path& stagingRoot, const Path& request)
{
    const auto result = migration::ValidateBundle(stagingRoot, request);
    if (!result)
    {
        return std::unexpected(result.error());
    }
    return {};
}
} // namespace pg::build
