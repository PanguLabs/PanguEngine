#include "AssetMigration.h"
#include "AssetAnalysis.h"
#include "AssetAnalysisJson.h"
#include "AssetFileSystem.h"
#include "MigrationDocuments.h"
#include "MigrationJournal.h"
#include "SceneDocumentCodec.h"
#include "SceneJson.h"
#include "StageDirectory.h"
#include <AssetAnalysisTypes.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetScan.h>
#include <DerivedDataKey.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <nlohmann/json.hpp>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <toml++/toml.h> // IWYU pragma: keep
#include <utility>
#include <variant>
#include <vector>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
namespace disk = asset_tools::detail;
using disk::Json;
using Path = fs::path;
using Strings = std::map<std::string, std::string>;
using asset_tools::AssetPathUtf8;
using asset_tools::FoldAssetPath;
using asset_tools::FormatAssetId;
using asset_tools::ParseAssetId;

Path FromUtf8(std::string_view name) { return {std::u8string(name.begin(), name.end())}; }

std::string Digest(std::string_view bytes) { return ddc::HashBytes(std::as_bytes(std::span{bytes})).ToHex(); }

std::string IssueText(const asset_tools::AssetIssue& issue)
{
    return issue.Key + " " + issue.Location + " " + issue.Reason;
}

struct Inventory
{
    struct ReservedPath
    {
        std::string Name;
        bool IsDirectory{};
    };

    MigrationPlan Plan;
    Strings Files;
    std::map<disk::PhysicalIdentity, std::string> Physical;
    std::map<std::u32string, ReservedPath> Paths;
    Strings Owners;
    bool HasAssets{};
    scene::FieldSchema Schema = scene::BuiltinSceneSchema();

    void Reserve(const std::string& key, bool directory = false)
    {
        const auto [prior, added] = Paths.try_emplace(FoldAssetPath(FromUtf8(key)), key, directory);
        if (!added && (!directory || !prior->second.IsDirectory || prior->second.Name != key))
        {
            Plan.Conflicts.push_back(key + " 与 " + prior->second.Name + " 路径冲突");
        }
    }

    void ReserveOutput(const std::string& key)
    {
        // 多个输出可以共享父目录，前提是每一层的拼写和类型都一致。
        for (auto parent = FromUtf8(key).parent_path(); !parent.empty(); parent = parent.parent_path())
        {
            Reserve(AssetPathUtf8(parent), true);
        }
        Reserve(key);
    }

    void KeepId(const std::string& target, const std::string& id, const std::string& location)
    {
        const auto parsed = ParseAssetId(id);
        if (!parsed)
        {
            Plan.Conflicts.push_back(location + " 无效 ID " + id);
            return;
        }
        const auto canonical = FormatAssetId(*parsed);
        const auto [prior, added] = Owners.emplace(canonical, location);
        if (!added)
        {
            Plan.Conflicts.push_back(location + " 与 " + prior->second + " 重复 ID " + canonical);
        }
        Plan.OldIds.emplace(target, canonical);
    }

    void ReadFileBytes(const disk::AssetFile& file, const std::string& key)
    {
        const auto identity = file.Identity();
        if (!identity)
        {
            Plan.Conflicts.push_back(key + " 无法验证文件身份");
            return;
        }
        const auto [prior, added] = Physical.emplace(*identity, key);
        if (!added)
        {
            Plan.Conflicts.push_back(key + " 与 " + prior->second + " 指向同一文件");
        }
        std::array<char, 16384> buffer{};
        std::string bytes;
        for (;;)
        {
            const auto count = file.Read(buffer);
            if (!count)
            {
                Plan.Conflicts.push_back(key + " 文件读取失败");
                return;
            }
            if (*count == 0)
            {
                break;
            }
            bytes.append(buffer.data(), *count);
        }
        Plan.Inputs.emplace(key, Digest(bytes));
        Files.emplace(key, std::move(bytes));
    }

    void Walk(const disk::Directory& root)
    {
        std::vector<std::pair<disk::Directory, Path>> pending;
        pending.emplace_back(root, Path{});
        while (!pending.empty())
        {
            auto [parent, directory] = std::move(pending.back());
            pending.pop_back();
            const auto entries = disk::ListDirectory(*parent);
            if (entries.Error)
            {
                Plan.Conflicts.push_back(AssetPathUtf8(directory) + " 目录读取失败");
                continue;
            }
            for (const auto& entry : entries.Entries)
            {
                if (directory.empty() && entry.Name != "Assets" && entry.Name != "Source" && entry.Name != "Shaders" &&
                    entry.Name != "Tests" && entry.Name != "CMakeLists.txt" && entry.Name != "Project.toml")
                {
                    continue;
                }
                const auto relative = directory / entry.Name;
                if (!asset_tools::HasPortableAssetPath(entry.Name))
                {
                    Plan.Conflicts.push_back(AssetPathUtf8(directory) + " 中有不可移植名称");
                    continue;
                }
                const auto key = AssetPathUtf8(relative);
                Reserve(key, entry.Kind == disk::EntryKind::kDirectory);
                if (entry.Kind == disk::EntryKind::kLink || entry.Kind == disk::EntryKind::kOther)
                {
                    Plan.Conflicts.push_back(key + " 副本输入不允许链接或特殊文件");
                    continue;
                }
                auto opened = disk::ResolveEntry(root, parent, Plan.Project.parent_path(), entry.Name, key, key,
                                                 entry.Kind != disk::EntryKind::kDirectory);
                if (!opened)
                {
                    Plan.Conflicts.push_back(IssueText(opened.error()));
                }
                else if (opened->Folder)
                {
                    HasAssets = HasAssets || key == "Assets";
                    pending.emplace_back(std::move(opened->Folder), relative);
                }
                else
                {
                    ReadFileBytes(opened->File, key);
                }
            }
        }
    }
};

auto Field(const toml::table* table, std::string_view key)
{
    return toml::node_view{table == nullptr ? nullptr : table->get(key)};
}

void ReadManifest(Inventory& inventory)
{
    auto& plan = inventory.Plan;
    // toml++ 的聚合头公开解析接口。
    // NOLINTNEXTLINE(misc-include-cleaner)
    const auto manifest = toml::parse(inventory.Files.at("Project.toml"));
    if (!manifest)
    {
        plan.Conflicts.emplace_back("Project.toml 无法解析");
        return;
    }
    const auto* project = Field(&manifest.table(), "project").as_table();
    const auto* assets = Field(&manifest.table(), "assets").as_table();
    plan.Name = Field(project, "name").value_or(std::string{});
    if (plan.Name.empty() || assets == nullptr)
    {
        plan.Conflicts.emplace_back("Project.toml 缺少 project.name 或 assets");
    }
    if (const auto id = Field(project, "id"))
    {
        inventory.KeepId("Project.toml", id.value_or(std::string{}), "Project.toml project.id");
    }
    const auto registerKey = [&](const std::string& key, std::string_view suffix, std::string_view name)
    {
        const auto location = "Project.toml assets." + std::string(name) + " " + key;
        if (key.empty() || !plan.Registered.emplace(key).second || !key.ends_with(suffix))
        {
            plan.Conflicts.push_back(location + " 路径为空、类型错误或重复登记");
        }
        if (!key.empty() && !inventory.Files.contains("Assets/" + key))
        {
            plan.Conflicts.push_back(location + " 登记文件缺失");
        }
    };
    if (const auto schema = Field(assets, "sceneSchema"))
    {
        plan.Schema = schema.value_or(std::string{});
        registerKey(plan.Schema, ".json", "sceneSchema");
        if (const auto it = inventory.Files.find("Assets/" + plan.Schema); it != inventory.Files.end())
        {
            auto decoded = scene::detail::DecodeSceneSchema(it->second);
            if (decoded)
            {
                inventory.Schema = std::move(*decoded);
            }
            else
            {
                plan.Conflicts.push_back(plan.Schema + " 无效 Schema");
            }
        }
    }
    for (const auto& [name, suffix] : Strings{
             {"meshes", ".gltf"},
             {"baseColorTextures", ".png"},
             {"scenes", ".scene.json"},
             {"prefabs", ".prefab.json"},
             {"inputMappings", ".input.json"},
             {"materials", ".material.json"},
         })
    {
        const auto list = Field(assets, name);
        if (!list)
        {
            continue;
        }
        if (!list.is_array())
        {
            plan.Conflicts.push_back("Project.toml assets." + name + " 需要数组");
            continue;
        }
        for (const auto& node : *list.as_array())
        {
            const bool external = suffix == ".png" || suffix == ".gltf";
            const auto key =
                external ? node.value_or(std::string{}) : Field(node.as_table(), "path").value_or(std::string{});
            registerKey(key, suffix, name);
            if (!external && key.ends_with(".json"))
            {
                inventory.KeepId(key.substr(0, key.size() - 5), Field(node.as_table(), "id").value_or(std::string{}),
                                 key);
            }
            if (external)
            {
                plan.UnusedRegistered.emplace(key);
            }
        }
    }
}

void ReadExternal(Inventory& inventory)
{
    auto& plan = inventory.Plan;
    const auto assets = plan.Project.parent_path() / "Assets";
    const std::array mounts{asset_tools::AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = assets, .Owner = "game"}};
    const auto scan = asset_tools::ScanAssets(mounts);
    for (const auto& issue : scan.Issues)
    {
        if (issue.Category != asset_tools::AssetIssueCategory::kMissingSidecar)
        {
            plan.Conflicts.push_back(IssueText(issue));
        }
    }
    for (const auto& file : scan.Files)
    {
        if (file.Role != asset_tools::FileRole::kExternalSource)
        {
            continue;
        }
        const auto key = AssetPathUtf8(file.OriginalPath);
        const bool mesh = file.Key.ends_with(".gltf");
        (mesh ? plan.Meshes : plan.Textures).emplace(key);
        const auto source = inventory.Files.find("Assets/" + key);
        if (source == inventory.Files.end())
        {
            plan.Conflicts.push_back(key + " 来源不在本轮输入中");
            continue;
        }
        asset_tools::SourceAnalysis analysis;
        if (!file.PairedKey.empty())
        {
            analysis = asset_tools::AnalyzeSource(file, {.Files = scan.Files});
            if (!inventory.Files.contains("Assets/" + key + ".meta"))
            {
                plan.Conflicts.push_back(key + " 伴随文件拼写不符");
            }
        }
        else
        {
            inventory.ReserveOutput("Assets/" + key + ".meta");
            if (mesh)
            {
                disk::ReadGltfInputs(analysis, file, source->second, scan.Files);
            }
        }
        for (const auto& issue : analysis.Issues)
        {
            plan.Conflicts.push_back(IssueText(issue));
        }
        for (const auto& input : analysis.AuxiliaryInputs)
        {
            if (input.File.Role == asset_tools::FileRole::kAuxiliary)
            {
                plan.Buffers[key].emplace(AssetPathUtf8(input.File.OriginalPath.lexically_normal()));
            }
        }
    }
}

void RecordField(Inventory& inventory, const std::string& key, const std::string& pointer, scene::ComponentId component,
                 scene::FieldId field, const scene::FieldValue& value)
{
    auto& plan = inventory.Plan;
    const auto group = inventory.Schema.find(component);
    const bool declared = group != inventory.Schema.end() && group->second.contains(field) &&
                          group->second.at(field).Kind == scene::FieldKind::kResource;
    if (!declared && value.Type != scene::kSceneResourceKeyType && component != scene::kSceneRenderableComponent)
    {
        return;
    }
    const auto* literal = std::get_if<std::string>(&value.Data);
    if (!declared || component != scene::kSceneRenderableComponent || value.Type != scene::kSceneResourceKeyType ||
        literal == nullptr)
    {
        plan.Conflicts.push_back(key + pointer + " 未知资源字段");
        return;
    }
    const auto source = Json::parse(*literal, nullptr, false);
    const auto* path = source.get_ptr<const std::string*>();
    const bool mesh = field == scene::kSceneMeshField;
    if (path == nullptr || !(mesh ? plan.Meshes : plan.Textures).contains(*path))
    {
        plan.Conflicts.push_back(key + pointer + " 资源缺失或类型不符 " + *literal);
        return;
    }
    plan.UnusedRegistered.erase(*path);
    std::string target = *path;
    if (!mesh)
    {
        target = "Materials/" + AssetPathUtf8(FromUtf8(*path).stem()) + ".material";
        if (plan.Materials.emplace(*path, target).second)
        {
            inventory.ReserveOutput("Assets/" + target);
        }
    }
    plan.Fields.push_back({.Document = key, .Pointer = pointer, .Source = *path, .Target = target});
}

void ReadScene(Inventory& inventory, const std::string& key, const std::string& bytes)
{
    const auto scene = scene::detail::DecodeSceneDocument(bytes);
    auto& plan = inventory.Plan;
    if (!scene || (scene->Kind == scene::DocumentKind::kScene) != key.ends_with(".scene.json"))
    {
        plan.Conflicts.push_back(key + " 场景文档格式错误");
        return;
    }
    for (std::size_t n = 0; n < scene->Nodes.size(); ++n)
    {
        const auto& components = scene->Nodes.at(n).Components;
        for (std::size_t c = 0; c < components.size(); ++c)
        {
            const auto& component = components.at(c);
            for (std::size_t f = 0; f < component.Fields.size(); ++f)
            {
                const auto pointer = "/nodes/" + std::to_string(n) + "/components/" + std::to_string(c) + "/fields/" +
                                     std::to_string(f) + "/value";
                RecordField(inventory, key, pointer, component.Id, component.Fields.at(f).Id,
                            component.Fields.at(f).Value);
            }
        }
    }
    for (std::size_t index = 0; index < scene->Overrides.size(); ++index)
    {
        const auto& record = scene->Overrides.at(index);
        RecordField(inventory, key, "/overrides/" + std::to_string(index) + "/original", record.Key.Component,
                    record.Key.Field, record.OriginalValue);
    }
}

void ReadDocuments(Inventory& inventory)
{
    auto& plan = inventory.Plan;
    for (const auto& [file, bytes] : inventory.Files)
    {
        if (!file.starts_with("Assets/"))
        {
            continue;
        }
        const auto key = file.substr(7);
        if (!plan.Registered.contains(key))
        {
            plan.Unregistered.emplace(key);
        }
        const bool legacyScene = key.ends_with(".scene.json") || key.ends_with(".prefab.json");
        const bool legacy = legacyScene || key.ends_with(".input.json") || key.ends_with(".material.json");
        const bool meta = key.ends_with(".meta");
        if (!legacy && !meta && !key.ends_with(".material") && !key.ends_with(".input") && !key.ends_with(".scene") &&
            !key.ends_with(".prefab") && !key.ends_with(".importpreset"))
        {
            continue;
        }
        auto target = key;
        if (legacy)
        {
            target.resize(key.size() - 5);
            plan.Documents.emplace(key, target);
            inventory.ReserveOutput("Assets/" + target);
        }
        if (meta)
        {
            target.resize(key.size() - 5);
        }
        const auto root = scene::detail::ParseSceneJson(bytes, 128);
        if (!root || !root->is_object() || (legacy && disk::Member(*root, "version") != 1))
        {
            plan.Conflicts.push_back(key + " 无效作者文档");
            continue;
        }
        const auto* id = disk::Member(*root, "asset").get_ptr<const std::string*>();
        if (legacy && plan.Registered.contains(key))
        {
            const auto parsed = ParseAssetId(id != nullptr ? *id : "");
            if ((!key.ends_with(".input.json") || root->contains("asset")) &&
                (!parsed || !plan.OldIds.contains(target) || FormatAssetId(*parsed) != plan.OldIds.at(target)))
            {
                plan.Conflicts.push_back(key + " 文档 ID 与登记不符");
            }
        }
        else
        {
            inventory.KeepId(target, id != nullptr ? *id : "", key);
        }
        if (legacyScene)
        {
            ReadScene(inventory, key, bytes);
        }
    }
    for (const auto& key : plan.UnusedRegistered)
    {
        plan.ExtraReasons.emplace(key, "旧清单登记，场景未引用");
    }
}

// 代码调用点仅供审阅。只有 Schema 判定的资源值才进入 Fields。
void ReadCallSites(Inventory& inventory)
{
    auto& plan = inventory.Plan;
    for (const auto& [file, bytes] : inventory.Files)
    {
        if (file.starts_with("Assets/") || file == "Project.toml")
        {
            continue;
        }
        std::size_t cursor{};
        while ((cursor = bytes.find('"', cursor)) != std::string::npos)
        {
            const auto start = ++cursor;
            const auto end = bytes.find_first_of("\"\r\n", start);
            if (end == std::string::npos)
            {
                break;
            }
            cursor = end + 1;
            const auto value = bytes.substr(start, end - start);
            if (bytes.at(end) == '"' &&
                (plan.Registered.contains(value) || plan.Unregistered.contains(value) || file.starts_with("Shaders/") ||
                 value.ends_with(".recipe") || value.ends_with(".inputs.json")))
            {
                plan.CallSites.push_back({.File = file, .Offset = start, .Value = value});
            }
        }
    }
}

Json Describe(const MigrationPlan& plan)
{
    Json fields = Json::array();
    for (const auto& field : plan.Fields)
    {
        fields.push_back({
            {"document", field.Document},
            {"pointer", field.Pointer},
            {"source", field.Source},
            {"target", field.Target},
        });
    }
    Json sites = Json::array();
    for (const auto& site : plan.CallSites)
    {
        sites.push_back({{"file", site.File}, {"offset", site.Offset}, {"value", site.Value}});
    }
    return {
        {"version", 1},
        {"project", plan.Name},
        {"schema", plan.Schema},
        {"inputs", plan.Inputs},
        {"fingerprint", plan.Fingerprint},
        {"registered", plan.Registered},
        {"unregistered", plan.Unregistered},
        {"unusedRegistered", plan.UnusedRegistered},
        {"meshes", plan.Meshes},
        {"textures", plan.Textures},
        {"documents", plan.Documents},
        {"materials", plan.Materials},
        {"extraReasons", plan.ExtraReasons},
        {"buffers", plan.Buffers},
        {"fields", std::move(fields)},
        {"callSites", std::move(sites)},
        {"conflicts", plan.Conflicts},
        {"oldIds", plan.OldIds},
        {"ids", plan.Ids},
    };
}

std::set<std::string> Candidates(const MigrationPlan& plan)
{
    auto targets = plan.Meshes;
    targets.insert(plan.Textures.begin(), plan.Textures.end());
    targets.emplace("Project.toml");
    for (const auto& [source, material] : plan.Materials)
    {
        targets.emplace(material);
    }
    for (const auto& [key, id] : plan.OldIds)
    {
        targets.emplace(key);
    }
    return targets;
}

} // namespace

std::string migration::GenerateId()
{
    std::random_device entropy;
    std::uniform_int_distribution<unsigned> digit(0, 15);
    std::string value(32, '0');
    for (auto& character : value)
    {
        character = std::string_view("0123456789abcdef").at(digit(entropy));
    }
    return value;
}

namespace
{
[[nodiscard]] ToolResult<MigrationPlan> ValidatePlan(MigrationPlan plan, const Json& json)
{
    const auto& ids = disk::Member(json, "ids");
    std::set<std::string> unique;
    for (const auto& key : Candidates(plan))
    {
        const auto* text = disk::Member(ids, key).get_ptr<const std::string*>();
        const auto parsed = ParseAssetId(text != nullptr ? *text : "");
        if (!parsed || FormatAssetId(*parsed) != *text || !unique.emplace(*text).second ||
            (plan.OldIds.contains(key) && plan.OldIds.at(key) != *text))
        {
            return std::unexpected(key + " 迁移 ID 无效或重复");
        }
        plan.Ids.emplace(key, *text);
    }
    if (json != Describe(plan))
    {
        return std::unexpected("迁移方案或输入已变化，请显式导出到新的构建目录");
    }
    return plan;
}

[[nodiscard]] ToolResult<MigrationPlan> RestoreIds(MigrationPlan plan, const Path& planFile)
{
    std::error_code error;
    if (!plan.Conflicts.empty() || !fs::is_regular_file(fs::symlink_status(planFile, error)))
    {
        return std::unexpected("迁移输入存在冲突或方案文件无效");
    }
    std::ifstream stream(planFile, std::ios::binary);
    const std::string bytes(std::istreambuf_iterator<char>{stream}, {});
    const auto json = scene::detail::ParseSceneJson(bytes, 32);
    if (stream.bad() || !json)
    {
        return std::unexpected("迁移方案格式错误");
    }
    return ValidatePlan(std::move(plan), *json);
}

[[nodiscard]] ToolResult<Path> IsolatedRoot(const Path& project, const Path& buildRoot)
{
    std::error_code error;
    const auto absolute = fs::absolute(buildRoot, error);
    if (error)
    {
        return std::unexpected("无法定位构建根目录");
    }
    auto build = fs::weakly_canonical(absolute, error);
    if (buildRoot.empty() || error || build.empty())
    {
        return std::unexpected("无效的构建根目录");
    }
    const auto parent = project.parent_path();
    const auto relative = Path(FoldAssetPath(build)).lexically_relative(Path(FoldAssetPath(parent)));
    if (!relative.empty() && *relative.begin() != ".." && *relative.begin() != "build")
    {
        return std::unexpected("迁移方案不得写入作者源目录");
    }
    return build;
}

[[nodiscard]] ToolResult<Path> Destination(const Path& project, const Path& buildRoot)
{
    const auto build = IsolatedRoot(project, buildRoot);
    if (!build)
    {
        return std::unexpected(build.error());
    }
    std::error_code error;
    const auto directory = *build / "Migration";
    if (fs::weakly_canonical(directory, error) != directory || error)
    {
        return std::unexpected("迁移目录越界");
    }
    return directory / "plan.json";
}
[[nodiscard]] ToolResult<MigrationPlan> Inspect(const Path& project, Inventory& inventory)
{
    std::error_code error;
    const auto absolute = fs::absolute(project, error);
    if (error || absolute.filename() != "Project.toml")
    {
        return std::unexpected("需要 Project.toml");
    }
    const auto folder = fs::canonical(absolute.parent_path(), error);
    if (error)
    {
        return std::unexpected("无法定位项目");
    }
    const auto root = disk::OpenRoot(folder);
    if (!root)
    {
        return std::unexpected("无法打开项目目录");
    }
    auto& plan = inventory.Plan;
    plan.Project = folder / "Project.toml";
    inventory.Walk(*root);
    if (!inventory.Files.contains("Project.toml"))
    {
        return std::unexpected("无法读取 Project.toml");
    }
    plan.Fingerprint = Digest(Json(plan.Inputs).dump());
    ReadManifest(inventory);
    if (inventory.HasAssets)
    {
        ReadExternal(inventory);
    }
    else
    {
        plan.Conflicts.emplace_back("缺少 Assets 目录");
    }
    ReadDocuments(inventory);
    ReadCallSites(inventory);
    std::ranges::sort(plan.Conflicts);
    return std::move(inventory.Plan);
}
} // namespace

ToolResult<MigrationPlan> InspectMigration(const Path& project)
{
    Inventory inventory;
    return Inspect(project, inventory);
}

ToolResult<migration::Snapshot> migration::ReadInputs(const MigrationPlan& plan, const Path& stagingRoot)
{
    // 只转写本轮核验过的内存快照，避免按方案中的路径再次打开文件。
    Inventory inventory;
    auto current = Inspect(plan.Project, inventory);
    if (!current || !current->Conflicts.empty())
    {
        return std::unexpected("迁移输入存在冲突");
    }
    auto root = IsolatedRoot(current->Project, stagingRoot);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    if (auto checked = ValidatePlan(std::move(*current), Describe(plan)); !checked)
    {
        return std::unexpected(checked.error());
    }
    return Snapshot{.Root = std::move(*root), .Inputs = std::move(inventory.Files)};
}

ToolResult<MigrationPlan> LoadMigration(const Path& project, const Path& planFile)
{
    auto current = InspectMigration(project);
    if (!current)
    {
        return std::unexpected(current.error());
    }
    return RestoreIds(std::move(*current), planFile);
}

ToolResult<void> ExportMigration(const MigrationPlan& plan, const Path& buildRoot)
{
    if (!plan.Conflicts.empty())
    {
        return std::unexpected("仅可导出无冲突的预演结果");
    }
    auto current = InspectMigration(plan.Project);
    if (!current || !current->Conflicts.empty() || current->Fingerprint != plan.Fingerprint)
    {
        return std::unexpected("预演后输入发生变化");
    }
    if (plan.Ids.empty())
    {
        if (Describe(*current) != Describe(plan))
        {
            return std::unexpected("预演内容已变化");
        }
    }
    else
    {
        current = ValidatePlan(std::move(*current), Describe(plan));
        if (!current)
        {
            return std::unexpected(current.error());
        }
    }
    const auto path = Destination(current->Project, buildRoot);
    if (!path)
    {
        return std::unexpected(path.error());
    }
    std::error_code error;
    if (fs::exists(*path, error))
    {
        const auto loaded = RestoreIds(std::move(*current), *path);
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        if (!plan.Ids.empty() && plan.Ids != loaded->Ids)
        {
            return std::unexpected("目标已有其他 ID 映射");
        }
        return {};
    }
    current->Ids.insert(current->OldIds.begin(), current->OldIds.end());
    std::set<std::string> ids;
    for (const auto& [key, id] : current->Ids)
    {
        ids.emplace(id);
    }
    for (const auto& key : Candidates(*current))
    {
        if (!current->Ids.contains(key))
        {
            auto id = migration::GenerateId();
            while (!ParseAssetId(id) || !ids.emplace(id).second)
            {
                id = migration::GenerateId();
            }
            current->Ids.emplace(key, std::move(id));
        }
    }
    fs::create_directories(path->parent_path(), error);
    if (error)
    {
        return std::unexpected("无法创建迁移目录");
    }
    const auto directory = StageDirectory::Open(path->parent_path());
    if (!directory)
    {
        return std::unexpected("无法固定迁移目录 " + directory.error().Reason);
    }
    const auto bytes = Describe(*current).dump(2) + '\n';
    if (auto written = directory->Write(AssetPathUtf8(path->filename()), std::as_bytes(std::span{bytes})); !written)
    {
        return std::unexpected("无法写入迁移方案 " + written.error().Reason);
    }
    return {};
}

int RunAssetMigration(std::span<const std::string_view> args)
{
    const bool apply = args.size() == 7 && args.front() == "apply" && args.subspan(5).front() == "--request";
    const bool recover = args.size() == 5 && args.front() == "recover";
    if ((apply || recover) && args.subspan(1).front() == "--plan" && args.subspan(3).front() == "--copy-root")
    {
        const auto file = FromUtf8(args.subspan(2).front());
        const auto copy = FromUtf8(args.subspan(4).front());
        const auto result = apply ? ApplyMigration(file, copy, FromUtf8(args.back())) : RecoverMigration(file, copy);
        if (!result)
        {
            std::cerr << result.error() << '\n';
            return 1;
        }
        return 0;
    }
    const bool inspect = args.size() == 3 && args.front() == "inspect";
    const bool save = args.size() == 5 && args.front() == "export" && args.subspan(3).front() == "--build-root";
    if ((!inspect && !save) || args.subspan(1).front() != "--project")
    {
        std::cerr << "Usage: PanguBuildTool migrate-assets inspect|export --project <Project.toml> [--build-root "
                     "<directory>]\n       PanguBuildTool migrate-assets apply|recover --plan <plan.json> "
                     "--copy-root <Copy> [--request <request.json>]\n";
        return 2;
    }
    const auto plan = InspectMigration(FromUtf8(args.subspan(2).front()));
    if (!plan)
    {
        std::cerr << plan.error() << '\n';
        return 1;
    }
    if (inspect || !plan->Conflicts.empty())
    {
        std::cout << Describe(*plan).dump(2) << '\n';
        return plan->Conflicts.empty() ? 0 : 1;
    }
    if (const auto result = ExportMigration(*plan, FromUtf8(args.back())); !result)
    {
        std::cerr << result.error() << '\n';
        return 1;
    }
    return 0;
}
} // namespace pg::build
