#include "MigrationJournal.h"

#include "AssetFileSystem.h"
#include "AssetMigration.h"
#include "BuiltinCookCommand.h"
#include "CacheLocks.h"
#include "DeploymentManifest.h"
#include "MigrationDocuments.h"
#include "SceneJson.h"
#include "StageBatch.h"
#include "StageCommand.h"
#include "StageDirectory.h"
#include "StageRequest.h"

#include <AssetPath.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using Path = fs::path;
using Json = nlohmann::json;
using asset_tools::AssetPathUtf8;
using cook_request::Utf8Path;
using ddc::detail::Guard;
using ddc::detail::LockMode;
using migration::Files;
using migration::kPending;

constexpr std::string_view kCommitted = ".pangu-migrated";
constexpr std::string_view kPreparing = "preparing.json";
constexpr std::string_view kStaged = "Staged";
constexpr std::string_view kReceipt = "Build/StageReceipt.json";
constexpr std::string_view kManifest = "Project.toml";
constexpr std::size_t kMaxRecordBytes = 1024UZ * 1024UZ;

[[nodiscard]] auto Bytes(std::string_view value) { return std::as_bytes(std::span{value}); }
[[nodiscard]] std::string Hash(std::string_view value) { return ddc::HashBytes(Bytes(value)).ToHex(); }

struct Workspace
{
    StageDirectory Copy;
    StageDirectory Migration;
    std::vector<Guard> Locks;
};

// 固定目录拼写和物理归属，不能仅凭任意 plan.json 的祖先路径授权改写原项目。
[[nodiscard]] bool Canonical(const Path& path, const Path& expected)
{
    std::error_code error;
    return !path.empty() && fs::absolute(path, error).lexically_normal() == expected && !error &&
           fs::canonical(path, error) == expected && !error;
}

[[nodiscard]] bool OutsideProject(Path location)
{
    Path child;
    std::error_code error;
    while (true)
    {
        if ((fs::exists(location / kManifest, error) && child != "Build") || error)
        {
            return false;
        }
        if (location == location.root_path())
        {
            return true;
        }
        child = location.filename();
        location = location.parent_path();
    }
}

// 与 AssetDatabase 和 Cook 发布使用相同的宿主非阻塞独占锁。验证输出也不能沿旧链接越界。
[[nodiscard]] ToolResult<void> CheckTree(const StageDirectory& root, std::vector<Guard>* locks)
{
    namespace disk = asset_tools::detail;
    const auto base = disk::OpenRoot(root.Path());
    if (!base)
    {
        return std::unexpected("无法固定待检查目录");
    }
    // DDC 文件可能超过 Windows 常规路径长度，始终通过已固定的父目录枚举。
    std::vector<std::pair<disk::Directory, Path>> pending{{*base, {}}};
    while (!pending.empty())
    {
        auto [folder, parent] = std::move(pending.back());
        pending.pop_back();
        const auto entries = disk::ListDirectory(*folder);
        const auto source = deployment::OpenFilesFromHandle(folder->File.Native());
        if (entries.Error || !source)
        {
            return std::unexpected("无法检查迁移构建目录 " + entries.Error.message());
        }
        for (const auto& entry : entries.Entries)
        {
            const auto path = parent / entry.Name;
            const auto key = AssetPathUtf8(path);
            if (entry.Kind == disk::EntryKind::kDirectory)
            {
                auto next = disk::ResolveEntry(*base, folder, root.Path(), entry.Name, key, key, false);
                if (!next || !next->Folder)
                {
                    return std::unexpected("迁移构建子目录冲突 " + key);
                }
                pending.emplace_back(std::move(next->Folder), path);
                continue;
            }
            if (entry.Kind != disk::EntryKind::kFile || !source->ReadFileStamp(AssetPathUtf8(entry.Name)))
            {
                return std::unexpected("迁移构建目录中有链接或特殊文件 " + key);
            }
            if (locks != nullptr && (entry.Name == "writer.lock" || entry.Name == ".pangu-cook.lock"))
            {
                auto lock = ddc::detail::Acquire(root.Path() / path, LockMode::kTryExclusive, false);
                if (!lock)
                {
                    return std::unexpected("副本有活跃写入会话 " + key);
                }
                locks->push_back(std::move(*lock));
            }
        }
    }
    return {};
}

[[nodiscard]] ToolResult<Workspace> OpenWorkspace(const Path& plan, const Path& copy)
{
    std::error_code error;
    const auto build = fs::absolute(plan, error).lexically_normal().parent_path().parent_path();
    if (error || build.empty() || build == build.root_path() || !Canonical(plan, build / "Migration/plan.json") ||
        !Canonical(copy, build / "Copy") || !OutsideProject(build))
    {
        return std::unexpected("必须指定同一构建根下的 Migration/plan.json 和隔离副本 Copy");
    }
    const auto root = StageDirectory::Open(build);
    if (!root)
    {
        return std::unexpected("无法固定构建根");
    }
    auto folder = root->Bind("Migration");
    auto project = root->Bind("Copy");
    if (!folder || !project || !folder->Reader().ReadFileStamp("plan.json"))
    {
        return std::unexpected("方案或副本无法固定");
    }
    auto lock = ddc::detail::Acquire(folder->Path() / "migration.lock", LockMode::kTryExclusive);
    if (!lock)
    {
        return std::unexpected("迁移写入会话忙");
    }
    Workspace workspace{.Copy = std::move(*project), .Migration = std::move(*folder)};
    workspace.Locks.push_back(std::move(*lock));
    const auto kind = workspace.Copy.Inspect("Build");
    if (!kind || *kind == StageMember::kFile)
    {
        return std::unexpected("副本 Build 目录冲突");
    }
    if (*kind == StageMember::kDirectory)
    {
        const auto dir = workspace.Copy.Bind("Build");
        if (!dir)
        {
            return std::unexpected("副本 Build 目录越界");
        }
        if (auto checked = CheckTree(*dir, &workspace.Locks); !checked)
        {
            return std::unexpected(checked.error());
        }
    }
    return workspace;
}

[[nodiscard]] ToolResult<std::string> ReadRecord(const StageDirectory& dir, std::string_view name)
{
    const auto bytes = dir.Reader().Read(name, kMaxRecordBytes);
    if (!bytes)
    {
        return std::unexpected("无法读回迁移记录 " + std::string(name));
    }
    std::string result(bytes->size(), '\0');
    std::ranges::copy(*bytes, std::as_writable_bytes(std::span{result}).begin());
    return result;
}

[[nodiscard]] ToolResult<void> Replace(const StageDirectory& scratch, const StageDirectory& parent,
                                       std::string_view name, std::string_view bytes, StageRenameMode mode,
                                       const migration::Progress& progress = {})
{
    const auto temp = ".migration-" + migration::GenerateId();
    // 候选只在独占事务目录落盘。中断后即使留有半个文件，也不会污染副本或误删同名用户文件。
    if (!scratch.Write(temp, Bytes(bytes)))
    {
        return std::unexpected("无法写入迁移候选 " + std::string(name));
    }
    if (progress)
    {
        progress(name == kPending ? "marker-ready" : "candidate-ready");
    }
    const auto renamed = scratch.MoveTo(temp, parent, name, StageMember::kFile, mode);
    if (!renamed)
    {
        return std::unexpected("无法切换迁移文件 " + std::string(name));
    }
    if (!renamed->Durable)
    {
        return std::unexpected("迁移文件持久化失败 " + std::string(name));
    }
    return {};
}

[[nodiscard]] bool ValidPackage(const Workspace& workspace, const Path& file, const std::string& project)
{
    const auto receipt = ReadStageReceipt(file);
    if (!receipt || !IsStageBatchId(receipt->Batch) || receipt->Identity.ProjectId != project)
    {
        return false;
    }
    const auto expected =
        workspace.Migration.Path() / "Validation/Build/Stage/Batches" / receipt->Batch / kDeploymentManifestName;
    if (receipt->ManifestPath != expected || !Canonical(expected, expected))
    {
        return false;
    }
    const auto batch = OpenBatch(*receipt, receipt->Identity, receipt->Batch);
    return batch && batch->Manifest.Layout == deployment::Layout::kBundle;
}

struct Change
{
    std::string Key;
    std::optional<std::string> Before;
    std::optional<std::string> After;
};

struct Journal
{
    StageDirectory Backup;
    std::vector<Change> Changes;
    std::vector<std::string> Directories;
    std::string Record;
};

// 变更路径只取自重新盘点的备份和内存转换。磁盘记录仅作完整比对，不能提供写入路径。
[[nodiscard]] ToolResult<Journal> Describe(const Workspace& workspace, const StageDirectory& backup,
                                           const Json& directories)
{
    const auto plan = LoadMigration(backup.Path() / kManifest, workspace.Migration.Path() / "plan.json");
    const auto identity = workspace.Copy.Identity();
    if (!plan || !identity)
    {
        return std::unexpected("备份或迁移方案已改变");
    }
    auto snapshot = migration::ReadInputs(*plan, workspace.Migration.Path() / "Staged");
    if (!snapshot)
    {
        return std::unexpected(snapshot.error());
    }
    auto& before = snapshot->Inputs;
    auto after = before;
    if (auto converted = migration::Convert(*plan, after); !converted)
    {
        return std::unexpected(converted.error());
    }
    const auto previous = backup.Inspect("previous.json");
    if (!previous || *previous == StageMember::kDirectory)
    {
        return std::unexpected("旧包回执备份损坏");
    }
    if (*previous == StageMember::kFile)
    {
        auto old = ReadRecord(backup, "previous.json");
        if (!old || !ValidPackage(workspace, backup.Path() / "previous.json", plan->Ids.at("Project.toml")))
        {
            return std::unexpected("旧包身份、成员或回执失效");
        }
        before.emplace(kReceipt, std::move(*old));
    }
    auto next = ReadRecord(backup, "next.json");
    if (!next)
    {
        return std::unexpected(next.error());
    }
    after.emplace(kReceipt, std::move(*next));
    Journal journal{.Backup = backup};
    for (const auto* key : {"Assets/Materials", "Build"})
    {
        if (std::ranges::find(directories, key) != directories.end())
        {
            journal.Directories.emplace_back(key);
        }
    }
    Json rows = Json::array();
    const auto append = [&](const std::string& key)
    {
        Change change{.Key = key};
        if (before.contains(key))
        {
            change.Before = before.at(key);
        }
        if (after.contains(key))
        {
            change.After = after.at(key);
        }
        if (change.Before != change.After)
        {
            rows.push_back({key, change.Before ? Hash(*change.Before) : "", change.After ? Hash(*change.After) : ""});
            journal.Changes.push_back(std::move(change));
        }
    };
    for (const auto& [key, value] : before)
    {
        if (!after.contains(key))
        {
            append(key);
        }
    }
    for (const auto& [key, value] : after)
    {
        if (key != kManifest && key != kReceipt)
        {
            append(key);
        }
    }
    append(std::string(kReceipt));
    append(std::string(kManifest));
    journal.Record =
        Json{
            {"version", 1},
            {"transaction", AssetPathUtf8(backup.Path().filename())},
            {"copy", *identity},
            {"input", plan->Fingerprint},
            {"ids", plan->Ids},
            {"directories", journal.Directories},
            {"changes", std::move(rows)},
        }
            .dump();
    return journal;
}

[[nodiscard]] ToolResult<std::optional<std::string>> Current(const StageDirectory& root, const std::string& key)
{
    auto parent = root;
    const auto path = Utf8Path(key);
    for (const auto& part : path.parent_path())
    {
        const auto name = AssetPathUtf8(part);
        const auto kind = parent.Inspect(name);
        if (kind && *kind == StageMember::kMissing)
        {
            return std::nullopt;
        }
        const auto next = parent.Bind(name);
        if (!kind || !next)
        {
            return std::unexpected("迁移目录冲突 " + key);
        }
        parent = *next;
    }
    const auto name = AssetPathUtf8(path.filename());
    const auto kind = parent.Inspect(name);
    if (kind && *kind == StageMember::kMissing)
    {
        return std::nullopt;
    }
    if (kind && *kind == StageMember::kFile)
    {
        auto bytes = ReadRecord(parent, name);
        if (bytes)
        {
            return std::move(*bytes);
        }
    }
    return std::unexpected("迁移文件冲突 " + key);
}

[[nodiscard]] ToolResult<void> WriteChange(const StageDirectory& root, const StageDirectory& scratch,
                                           const Change& change, bool undo, const migration::Progress& progress = {})
{
    const auto& original = undo ? change.After : change.Before;
    const auto& target = undo ? change.Before : change.After;
    const auto current = Current(root, change.Key);
    if (!current || *current != original)
    {
        return std::unexpected("迁移写入冲突 " + change.Key);
    }
    const auto path = Utf8Path(change.Key);
    const auto parent =
        path.has_parent_path() ? root.Bind(AssetPathUtf8(path.parent_path())) : ddc::Result<StageDirectory>{root};
    if (!parent)
    {
        return std::unexpected("无法固定迁移目标 " + change.Key);
    }
    if (!target)
    {
        std::error_code error;
        if (!fs::remove(parent->Path() / path.filename(), error) || error)
        {
            return std::unexpected("无法移除 " + change.Key);
        }
        return {};
    }
    return Replace(scratch, *parent, AssetPathUtf8(path.filename()), *target,
                   original ? StageRenameMode::kReplace : StageRenameMode::kExclusive, progress);
}

[[nodiscard]] ToolResult<void> SaveCursor(const Journal& journal, std::size_t count, std::string_view action)
{
    const auto data = Json::array({Hash(journal.Record), count, action}).dump();
    return Replace(journal.Backup, journal.Backup, "cursor", data, StageRenameMode::kReplace);
}

// 在 Windows 上改名目录前须关闭该目录的子句柄，保留两端父目录句柄。
[[nodiscard]] ToolResult<deployment::PhysicalFileIdentity>
FolderIdentity(const StageDirectory& parent, std::string_view name,
               StageDirectoryMode mode = StageDirectoryMode::kExisting)
{
    const auto folder = parent.Bind(name, mode);
    if (folder)
    {
        const auto id = folder->Identity();
        if (id)
        {
            return *id;
        }
    }
    return std::unexpected("无法取得迁移目录身份 " + std::string(name));
}

[[nodiscard]] bool MoveFolder(const StageDirectory& source, std::string_view from, const StageDirectory& destination,
                              std::string_view to)
{
    const auto moved = source.MoveTo(from, destination, to, StageMember::kDirectory);
    return moved && moved->Durable;
}

[[nodiscard]] ToolResult<std::string> PreparationRecord(const Workspace& workspace, const StageDirectory& backup,
                                                        const StageDirectory& parent, StageDirectoryMode mode)
{
    const auto copy = workspace.Copy.Identity();
    const auto stage = FolderIdentity(parent, kStaged, mode);
    const auto plan = ReadRecord(workspace.Migration, "plan.json");
    if (!copy || !stage || !plan)
    {
        return std::unexpected("无法核对迁移准备记录");
    }
    return Json{
        {"version", 1},        {"transaction", AssetPathUtf8(backup.Path().filename())},
        {"copy", *copy},       {"stage", *stage},
        {"plan", Hash(*plan)},
    }
        .dump();
}

[[nodiscard]] ToolResult<void> ArchiveStage(const Workspace& workspace, const migration::Progress& progress = {})
{
    const auto& root = workspace.Migration;
    const auto record = ReadRecord(root, kPreparing);
    if (!record)
    {
        return std::unexpected(record.error());
    }
    const auto document = scene::detail::ParseSceneJson(*record, 16);
    const auto id = document ? cook_request::String(cook_request::Field(*document, "transaction")) : std::string_view{};
    if (!IsStageBatchId(id))
    {
        return std::unexpected("迁移准备记录无效");
    }
    const auto backup = root.Bind(id);
    if (!backup || ReadRecord(*backup, "stage-owner.json") != record)
    {
        return std::unexpected("迁移暂存归属记录不符");
    }
    // 迁移启动和收尾均可能中断在改名的任一侧。只接受已登记的同一物理目录。
    const auto inRoot = root.Inspect(kStaged);
    const auto inBackup = backup->Inspect(kStaged);
    const bool published = inRoot == StageMember::kDirectory && inBackup == StageMember::kMissing;
    const bool privateStage = inRoot == StageMember::kMissing && inBackup == StageMember::kDirectory;
    if ((!published && !privateStage) ||
        PreparationRecord(workspace, *backup, published ? root : *backup, StageDirectoryMode::kExisting) != record)
    {
        return std::unexpected("迁移暂存目录已被替换");
    }
    if (published && !MoveFolder(root, kStaged, *backup, kStaged))
    {
        return std::unexpected("无法归档本次迁移暂存目录");
    }
    if (progress)
    {
        progress("archiving");
    }
    const auto finished = root.MoveTo(kPreparing, *backup, "prepared.json", StageMember::kFile);
    if (!finished || !finished->Durable)
    {
        return std::unexpected("无法完成迁移准备记录");
    }
    return {};
}

[[nodiscard]] ToolResult<void> Restore(const Workspace& workspace)
{
    const auto& copy = workspace.Copy;
    const auto pending = copy.Inspect(kPending);
    const auto committed = copy.Inspect(kCommitted);
    if (!pending || !committed || (*pending != StageMember::kMissing && *committed != StageMember::kMissing))
    {
        return std::unexpected("迁移标记冲突");
    }
    const bool complete = *committed != StageMember::kMissing;
    if (workspace.Migration.Inspect(kPreparing) != StageMember::kMissing)
    {
        if (complete || *pending != StageMember::kMissing)
        {
            return std::unexpected("准备和提交阶段标记冲突");
        }
        return ArchiveStage(workspace);
    }
    if (!complete && *pending == StageMember::kMissing)
    {
        return {};
    }
    const auto record = ReadRecord(copy, complete ? kCommitted : kPending);
    if (!record)
    {
        return std::unexpected(record.error());
    }
    const auto document = scene::detail::ParseSceneJson(*record, 16);
    if (!document || !document->is_object())
    {
        return std::unexpected("迁移标记损坏");
    }
    const auto transaction = cook_request::String(cook_request::Field(*document, "transaction"));
    if (!IsStageBatchId(transaction))
    {
        return std::unexpected("迁移事务标识无效");
    }
    const auto backup = workspace.Migration.Bind(transaction);
    if (!backup)
    {
        return std::unexpected("找不到迁移备份");
    }
    const auto journal = Describe(workspace, *backup, cook_request::Field(*document, "directories"));
    if (!journal || journal->Record != *record)
    {
        return std::unexpected(journal ? "副本、方案或迁移记录不匹配" : journal.error());
    }
    const auto text = ReadRecord(*backup, "cursor");
    const auto cursor = text ? Json::parse(*text, nullptr, false) : Json{};
    if (!cursor.is_array() || cursor.size() != 3 || cursor.at(0) != Hash(*record) || !cursor.at(1).is_number_unsigned())
    {
        return std::unexpected("迁移进度损坏");
    }
    const auto& changes = journal->Changes;
    auto count = cursor.at(1).get<std::size_t>();
    const auto action = cook_request::String(cursor.at(2));
    if (count > changes.size() || (complete && (count != changes.size() || action != "done")) ||
        (action != "done" && action != "write" && action != "undo") || (action == "write" && count == changes.size()) ||
        (action == "undo" && count == 0))
    {
        return std::unexpected("迁移进度越界");
    }
    // 只有落盘意图与提交进度之间的单个文件可处于前态或后态。先完整预检再倒序改写。
    if (action != "done")
    {
        const auto& change = changes.at(action == "write" ? count : count - 1);
        const auto current = Current(copy, change.Key);
        if (!current || (*current != change.After && *current != change.Before))
        {
            return std::unexpected("迁移中断后文件冲突 " + change.Key);
        }
        if (action == "write" && *current == change.After)
        {
            ++count;
        }
        else if (action == "undo" && *current == change.Before)
        {
            --count;
        }
    }
    for (std::size_t index{}; index < changes.size(); ++index)
    {
        const auto& change = changes.at(index);
        const auto current = Current(copy, change.Key);
        if (!current || *current != (index < count ? change.After : change.Before))
        {
            return std::unexpected("迁移后文件已修改 " + change.Key);
        }
    }
    if (complete && !copy.Rename(kCommitted, kPending))
    {
        return std::unexpected("无法标记整体回退");
    }
    while (count > 0)
    {
        if (auto saved = SaveCursor(*journal, count, "undo"); !saved)
        {
            return saved;
        }
        if (auto written = WriteChange(copy, *backup, changes.at(count - 1), true); !written)
        {
            return written;
        }
        --count;
    }
    if (auto saved = SaveCursor(*journal, 0, "done"); !saved)
    {
        return saved;
    }
    std::error_code error;
    for (const auto& name : journal->Directories)
    {
        const auto path = copy.Path() / Utf8Path(name);
        // 用户在中断后可能自行建立或替换同名目录。只回收本次创建且仍为空的物理目录。
        const auto owned = [&]
        {
            const auto directory = copy.Bind(name);
            if (!directory)
            {
                return false;
            }
            const auto id = directory->Identity();
            const auto proof = ReadRecord(journal->Backup, "created-" + Hash(name));
            return id && proof && Json(*id).dump() == *proof;
        };
        if (owned() && Canonical(path, path) && fs::is_empty(path, error) && !error)
        {
            if (!fs::remove(path, error) || error)
            {
                return std::unexpected("无法清理迁移目录 " + name);
            }
        }
    }
    if (!fs::remove(copy.Path() / kPending, error) || error)
    {
        return std::unexpected("无法移除未完成标记");
    }
    return {};
}

[[nodiscard]] ToolResult<Journal> Prepare(const Workspace& workspace, const Path& request,
                                          const migration::Progress& progress)
{
    const auto& copy = workspace.Copy;
    const auto& migrationRoot = workspace.Migration;
    const auto planFile = migrationRoot.Path() / "plan.json";
    const auto stage = migrationRoot.Path() / kStaged;
    if (migrationRoot.Inspect(kStaged) != StageMember::kMissing ||
        migrationRoot.Inspect(kPreparing) != StageMember::kMissing)
    {
        return std::unexpected("迁移暂存目录已占用，请先执行 recover");
    }
    const auto validation = migrationRoot.Bind("Validation");
    if (!validation || !Canonical(request, validation->Path() / "request.json") ||
        !validation->Reader().ReadFileStamp("request.json") || copy.Inspect(kPending) != StageMember::kMissing ||
        copy.Inspect(kCommitted) != StageMember::kMissing || copy.Inspect("AssetStage.json") != StageMember::kMissing)
    {
        return std::unexpected("请求越界、副本已有策略或迁移尚未恢复");
    }
    const auto plan = LoadMigration(copy.Path() / kManifest, planFile);
    if (!plan)
    {
        return std::unexpected(plan.error());
    }
    // 盘点只可识别扫描集合内部的别名。外部硬链接也必须在改动第一个文件之前排除。
    for (const auto& [key, digest] : plan->Inputs)
    {
        if (!copy.Reader().ReadFileStamp(key))
        {
            return std::unexpected("迁移输入不能共享外部硬链接 " + key);
        }
    }
    const auto input = ReadRecord(*validation, "request.json");
    const auto policy = input ? Json::parse(*input, nullptr, false) : Json{};
    const auto resolve = [&](std::string_view key)
    { return cook_request::Path(policy, key, validation->Path()).lexically_normal(); };
    const auto build = validation->Path() / "Build";
    if (resolve("buildRoot") != build || resolve("workRoot") != build / "Stage" ||
        resolve("destination") != validation->Path() / "Delivery")
    {
        return std::unexpected("验证目录需要隔离的 Build、Build/Stage 和 Delivery");
    }
    if (auto checked = CheckTree(*validation, nullptr); !checked)
    {
        return std::unexpected(checked.error());
    }
    auto previous = Current(copy, std::string(kReceipt));
    if (!previous || (*previous && !ValidPackage(workspace, copy.Path() / kReceipt, plan->Ids.at("Project.toml"))))
    {
        return std::unexpected("副本旧包不完整或不属于当前项目");
    }
    auto snapshot = migration::ReadInputs(*plan, stage);
    if (!snapshot)
    {
        return std::unexpected(snapshot.error());
    }
    const auto backup = migrationRoot.Bind(migration::GenerateId(), StageDirectoryMode::kCreateExclusive);
    if (!backup)
    {
        return std::unexpected("无法独占备份目录");
    }
    for (const auto& [name, bytes] : snapshot->Inputs)
    {
        if (!backup->Write(name, Bytes(bytes)))
        {
            return std::unexpected("无法备份 " + name);
        }
    }
    if (*previous && !backup->Write("previous.json", Bytes(**previous)))
    {
        return std::unexpected("无法备份旧包回执");
    }
    // 先在事务私有目录中分配 Staged 并固定身份，标记落盘后才允许占用生产请求的固定路径。
    const auto preparing = PreparationRecord(workspace, *backup, *backup, StageDirectoryMode::kCreateExclusive);
    if (!preparing || !backup->Write("stage-owner.json", Bytes(*preparing)) ||
        !Replace(*backup, migrationRoot, kPreparing, *preparing, StageRenameMode::kExclusive))
    {
        return std::unexpected("无法记录迁移准备阶段");
    }
    if (progress)
    {
        progress("preparing");
    }
    if (!MoveFolder(*backup, kStaged, migrationRoot, kStaged))
    {
        return std::unexpected("无法发布迁移暂存目录，请先执行 recover");
    }
    auto staged = StageMigration(*plan, stage);
    if (staged && progress)
    {
        progress("staged");
    }
    const auto receipt =
        staged ? migration::ValidateBundle(stage, request) : ToolResult<StageReceipt>{std::unexpected(staged.error())};
    const bool saved = receipt && backup->Write("next.json", Bytes(EncodeStageReceipt(*receipt)));
    if (saved && progress)
    {
        progress("validating");
    }
    const bool valid = saved && ValidPackage(workspace, backup->Path() / "next.json", plan->Ids.at("Project.toml"));
    if (auto archived = ArchiveStage(workspace, progress); !archived)
    {
        return std::unexpected(archived.error());
    }
    if (!receipt)
    {
        return std::unexpected(receipt.error());
    }
    if (!valid)
    {
        return std::unexpected("无法校验迁移包及其回执");
    }
    const auto current = LoadMigration(copy.Path() / kManifest, planFile);
    if (!current || current->Ids != plan->Ids || current->Fingerprint != plan->Fingerprint)
    {
        return std::unexpected("迁移验证期间源或方案发生变化");
    }
    Json directories = Json::array();
    const auto assets = copy.Bind("Assets");
    if (!assets)
    {
        return std::unexpected("资产目录不可访问");
    }
    if (assets->Inspect("Materials") == StageMember::kMissing)
    {
        directories.push_back("Assets/Materials");
    }
    if (copy.Inspect("Build") == StageMember::kMissing)
    {
        directories.push_back("Build");
    }
    return Describe(workspace, *backup, directories);
}

[[nodiscard]] ToolResult<void> Commit(const Workspace& workspace, const Journal& journal,
                                      const migration::Progress& progress)
{
    const auto& copy = workspace.Copy;
    const auto notify = [&](std::string_view event)
    {
        if (progress)
        {
            progress(event);
        }
    };
    if (auto saved = SaveCursor(journal, 0, "done"); !saved)
    {
        return saved;
    }
    if (auto marker = Replace(journal.Backup, copy, kPending, journal.Record, StageRenameMode::kExclusive, progress);
        !marker)
    {
        return marker;
    }
    notify("backed-up");
    for (const auto& name : journal.Directories)
    {
        const auto key = Hash(name);
        const auto temporary = "folder-" + key;
        const auto identity = FolderIdentity(journal.Backup, temporary, StageDirectoryMode::kCreateExclusive);
        if (!identity)
        {
            return std::unexpected("无法创建迁移目录 " + name);
        }
        notify("directory-created");
        if (!journal.Backup.Write("created-" + key, Bytes(Json(*identity).dump())))
        {
            return std::unexpected("无法记录迁移目录 " + name);
        }
        const auto path = Utf8Path(name);
        const auto parent =
            path.has_parent_path() ? copy.Bind(AssetPathUtf8(path.parent_path())) : ddc::Result<StageDirectory>{copy};
        if (!parent || !MoveFolder(journal.Backup, temporary, *parent, AssetPathUtf8(path.filename())))
        {
            return std::unexpected("无法独占提交迁移目录 " + name);
        }
        notify(name);
    }
    std::size_t count{};
    for (const auto& change : journal.Changes)
    {
        if (change.Key == kReceipt)
        {
            notify("publishing");
        }
        if (change.Key == kManifest)
        {
            notify("switching");
        }
        if (auto saved = SaveCursor(journal, count, "write"); !saved)
        {
            return saved;
        }
        if (auto written = WriteChange(copy, journal.Backup, change, false, progress); !written)
        {
            if (change.Key == kReceipt)
            {
                notify("publish-failed");
            }
            return written;
        }
        if (auto saved = SaveCursor(journal, ++count, "done"); !saved)
        {
            return saved;
        }
        notify(change.Key);
    }
    const auto renamed = copy.Rename(kPending, kCommitted);
    if (!renamed || !renamed->Durable)
    {
        return std::unexpected("无法完成迁移提交");
    }
    return {};
}
} // namespace

bool migration::Pending(const Path& projectRoot)
{
    std::error_code error;
    return fs::symlink_status(projectRoot / kPending, error).type() != fs::file_type::not_found;
}

ToolResult<void> migration::Apply(const Path& planFile, const Path& copyRoot, const Path& request,
                                  const Progress& progress)
{
    const auto workspace = OpenWorkspace(planFile, copyRoot);
    if (!workspace)
    {
        return std::unexpected(workspace.error());
    }
    const auto journal = Prepare(*workspace, request, progress);
    if (!journal)
    {
        return std::unexpected(journal.error());
    }
    for (const auto& change : journal->Changes)
    {
        const auto current = Current(workspace->Copy, change.Key);
        if (!current || *current != change.Before)
        {
            return std::unexpected("提交前迁移目标冲突 " + change.Key);
        }
    }
    const auto result = Commit(*workspace, *journal, progress);
    if (!result)
    {
        if (const auto restored = Restore(*workspace); !restored)
        {
            return std::unexpected(result.error() + "，需要 recover " + restored.error());
        }
    }
    return result;
}

ToolResult<void> ApplyMigration(const Path& planFile, const Path& copyRoot, const Path& request)
{
    return migration::Apply(planFile, copyRoot, request, {});
}

ToolResult<void> RecoverMigration(const Path& planFile, const Path& copyRoot)
{
    const auto workspace = OpenWorkspace(planFile, copyRoot);
    if (!workspace)
    {
        return std::unexpected(workspace.error());
    }
    return Restore(*workspace);
}
} // namespace pg::build
