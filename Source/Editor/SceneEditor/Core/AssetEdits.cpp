#include "AssetEdits.h"
#include "AssetFileTransaction.h"
#include "AuthorReferences.h"
#include "EditorAssetIndex.h"
#include "SceneWorkspace.h"
#include <AssetAnalysisJson.h>
#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetFileSystem.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <Error.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace detail
{
namespace fs = std::filesystem;
namespace files = asset_tools::detail;
using asset_tools::AssetId;
using asset_tools::AssetPathUtf8;
using asset_tools::FileRecord;
using asset_tools::FileRole;
using asset_tools::FoldAssetPath;
using Op = AssetEditOperation;
using Decision = AssetIdentityDecision;
using files::Json;

namespace
{
constexpr std::string_view kPrefix = "/Game/";

[[nodiscard]] std::string Fold(const fs::path& path) { return AssetPathUtf8(fs::path(FoldAssetPath(path))); }

[[nodiscard]] fs::path Relative(std::string_view key)
{
    if (!key.starts_with(kPrefix) || !asset::detail::IsValidUtf8(key) || key.contains('\0') || key.contains('\\') ||
        key.contains("//"))
    {
        return {};
    }
    key.remove_prefix(kPrefix.size());
    const fs::path path(std::u8string(key.begin(), key.end()));
    return asset_tools::HasPortableAssetPath(path) && path.lexically_normal() == path && path.has_filename() &&
                   path != "."
               ? path
               : fs::path{};
}

[[nodiscard]] std::string LogicalKey(std::string_view key)
{
    const auto relative = Relative(key);
    return relative.empty() ? std::string{} : std::string(kPrefix) + Fold(relative);
}

[[nodiscard]] fs::path Destination(const fs::path& root, std::string_view key)
{
    const auto relative = Relative(key);
    if (relative.empty())
    {
        return {};
    }
    // 逻辑键折叠大小写，实体目录逐段匹配唯一拼写，不创建未知父目录。
    auto path = root;
    for (const auto& part : relative.parent_path())
    {
        const auto directory = files::OpenRoot(path);
        if (!directory)
        {
            return {};
        }
        const auto list = ListDirectory(**directory);
        if (list.Error)
        {
            return {};
        }
        fs::path actual;
        for (const auto& entry : list.Entries)
        {
            if (asset_tools::TryAssetPathUtf8(entry.Name) && FoldAssetPath(entry.Name) == FoldAssetPath(part))
            {
                if (!actual.empty() || entry.Kind != files::EntryKind::kDirectory)
                {
                    return {};
                }
                actual = entry.Name;
            }
        }
        if (actual.empty())
        {
            return {};
        }
        path /= actual;
    }
    return path / relative.filename();
}

[[nodiscard]] fs::path Meta(fs::path source)
{
    source += ".meta";
    return source;
}

[[nodiscard]] std::optional<Json> ReadObject(const FileRecord& file)
{
    const auto bytes = ReadAssetInput(file, scene::kMaxSceneSourceBytes);
    asset_tools::SourceAnalysis analysis{};
    auto json = bytes ? files::ReadAnalysisJson(analysis, file.Key, *bytes) : std::nullopt;
    if (!json || !json->is_object())
    {
        return {};
    }
    return json;
}

[[nodiscard]] AssetId Identity(const Json& json)
{
    const auto* value = files::Member(json, "asset").get_ptr<const std::string*>();
    return value != nullptr ? asset_tools::ParseAssetId(*value).value_or(AssetId{}) : AssetId{};
}

[[nodiscard]] AssetId NewId()
{
    std::random_device entropy;
    std::uniform_int_distribution<std::uint64_t> bits;
    return {
        .High = (bits(entropy) & 0xffffffffffff0fffULL) | 0x4000ULL,
        .Low = (bits(entropy) & 0x3fffffffffffffffULL) | 0x8000000000000000ULL,
    };
}

[[nodiscard]] bool CheckMesh(const FileRecord& source, const fs::path& target)
{
    if (Fold(source.OriginalPath.extension()) != ".gltf")
    {
        return true;
    }
    const auto bytes = ReadAssetInput(source, scene::kMaxSceneSourceBytes);
    if (!bytes)
    {
        return false;
    }
    const auto images = GltfImageInputs(source, *bytes);
    if (!images)
    {
        return false;
    }
    asset_tools::SourceAnalysis analysis{};
    files::ReadGltfInputs(analysis, source, *bytes, {});
    return analysis.Issues.empty() && ((images->empty() && analysis.AuxiliaryInputs.empty()) ||
                                       (source.Root / source.OriginalPath).parent_path() == target.parent_path());
}

[[nodiscard]] const FileRecord* SingleFile(const asset_tools::RegistrySnapshot& disk, std::string_view key)
{
    const auto rows = disk.FindFile(key);
    return rows.size() == 1 ? rows.front() : nullptr;
}

// 大小写不敏感卷上不同拼写可能指向同一实体。沿两侧完整祖先链核对，任何目录无法验证即拒绝。
[[nodiscard]] bool Outside(fs::path path, const EditIdentity& root)
{
    for (;;)
    {
        const auto dir = files::OpenRoot(path);
        if (!dir || (*dir)->Identity == root)
        {
            return false;
        }
        if (path == path.root_path())
        {
            return true;
        }
        path = path.parent_path();
    }
}

[[nodiscard]] bool Disjoint(const fs::path& root, const EditIdentity& identity, const fs::path& other)
{
    const auto dir = files::OpenRoot(other);
    return dir && Outside(root, (*dir)->Identity) && Outside(other, identity);
}

[[nodiscard]] bool HasPathDependency(const std::vector<AuthorUse>& uses)
{
    return std::ranges::any_of(uses, [](const auto& use)
                               { return use.Reason == AuthorUseReason::kAuxiliaryInput && use.Location != "/preset"; });
}

[[nodiscard]] bool Writable(const asset_tools::AuthorProject& project, const fs::path& root,
                            const EditIdentity& identity)
{
    if (project.ProjectRoot() / "Assets" != root || !project.InputsUnchanged() || project.RequiresExternalValidation())
    {
        return false;
    }
    const auto selection = project.Selection();
    const auto mount = std::ranges::find(selection.Mounts, "/Game", &asset_tools::AssetMount::VirtualPrefix);
    return mount != selection.Mounts.end() && mount->PhysicalRoot == root &&
           std::ranges::any_of(selection.Domains.Owners,
                               [&](const auto& owner)
                               {
                                   return owner.Enabled && owner.Owner.Id == mount->Owner &&
                                          owner.Owner.Domain == asset_tools::AssetDomain::kProject;
                               }) &&
           std::ranges::none_of(
               selection.Mounts, [&](const auto& other)
               { return other.VirtualPrefix != "/Game" && !Disjoint(root, identity, other.PhysicalRoot); });
}

[[nodiscard]] bool Unchanged(const fs::path& path, const EditIdentity& id)
{
    const auto live = files::OpenRoot(path);
    return live && (*live)->Identity == id;
}
} // namespace

struct AssetEditData
{
    std::shared_ptr<const SceneWorkspace::EditHost> Host;
    std::shared_ptr<const asset_tools::RegistrySnapshot> Disk;
    std::uint64_t Epoch{};
    std::uint64_t Revision{};
    AssetEdit Request;
    AssetId Id{};
    std::string Key;
    std::vector<AssetPathUse> Paths;
    std::vector<FileRecord> Inputs;
    std::vector<FileChange> Changes;
    std::vector<fs::path> Vacant;
    pg::Error Failure = MakeAssetEditError(AssetEditFailure::kInvalidRequest);

    [[nodiscard]] bool Reject(AssetEditFailure reason)
    {
        Failure = MakeAssetEditError(reason);
        return false;
    }

    [[nodiscard]] std::optional<FileRecord> Observe(const fs::path& path)
    {
        auto file = InspectEditFile(path);
        if (file)
        {
            Inputs.push_back(*file);
        }
        return file;
    }

    [[nodiscard]] std::optional<FileRecord> Observe(const FileRecord& file)
    {
        if (file.Root != Host->Root || file.RootIdentity != Host->Identity || file.OriginalPath != file.ResolvedPath)
        {
            return {};
        }
        auto input = Observe(file.Root / file.OriginalPath);
        if (!input || input->PhysicalIdentity != file.PhysicalIdentity || input->Digest != file.Digest ||
            input->Length != file.Length)
        {
            return {};
        }
        return input;
    }

    [[nodiscard]] bool Add(const fs::path& target, std::string bytes = {}, std::optional<FileRecord> from = {})
    {
        const auto parent = files::OpenRoot(target.parent_path());
        if (!parent || !asset_tools::HasPortableAssetPath(target.filename()))
        {
            return Reject(AssetEditFailure::kTargetPath);
        }
        const bool replacing = std::ranges::any_of(
            Changes, [&](const auto& change)
            { return change.From && change.To.empty() && change.From->Root / change.From->OriginalPath == target; });
        if (!replacing)
        {
            if (const auto available = NameAvailable(target); !available)
            {
                Failure = available.error();
                return false;
            }
            Vacant.push_back(target);
        }
        Changes.push_back(
            {.From = std::move(from), .To = target, .Parent = (*parent)->Identity, .Bytes = std::move(bytes)});
        return true;
    }

    [[nodiscard]] bool Unique() const
    {
        const auto existing = Disk->FindSource(Id);
        const bool recovering = Request.Decision == Decision::kRestore && existing.size() == 1 &&
                                existing.front()->Analysis.Key == Key &&
                                existing.front()->Status == asset_tools::AssetStatus::kInvalid;
        if (!Id.IsValid() || (!existing.empty() && !recovering))
        {
            return false;
        }
        // 孤立伴随文件没有 RegistrySource，同样保留已声明的身份。
        for (const auto& file : Disk->ObservedFiles())
        {
            if (file.Role != FileRole::kSidecar || !file.PairedKey.empty())
            {
                continue;
            }
            const auto json = ReadObject(file);
            if (json && Identity(*json) == Id &&
                !std::ranges::any_of(Changes, [&](const auto& change)
                                     { return change.From && change.From->PhysicalIdentity == file.PhysicalIdentity; }))
            {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool Import(const EditorAssetIndex& index)
    {
        const auto& edit = Request;
        const bool existing = !edit.Source.empty();
        Key = LogicalKey(existing ? edit.Source : edit.Target);
        const bool mesh = Key.ends_with(".gltf");
        if ((!mesh && !Key.ends_with(".png")) || edit.Decision == Decision::kUnknown ||
            (existing && !edit.Target.empty()) || (!existing && edit.External.empty()))
        {
            return false;
        }
        fs::path target;
        if (existing)
        {
            const auto* source = SingleFile(*Disk, Key);
            if (source == nullptr || source->Role != FileRole::kExternalSource || !Observe(*source))
            {
                return Reject(AssetEditFailure::kSource);
            }
            target = source->Root / source->OriginalPath;
            if (!CheckMesh(*source, target))
            {
                return Reject(AssetEditFailure::kReferences);
            }
            if (!source->PairedKey.empty())
            {
                // 仅在明确恢复损坏的伴随文件时准许替换，不允许更改一个有效或冲突的身份。
                const auto* row = Disk->FindSourceAt(Key);
                const auto* meta = SingleFile(*Disk, source->PairedKey);
                if (edit.Decision != Decision::kRestore || row == nullptr ||
                    row->Status != asset_tools::AssetStatus::kInvalid || meta == nullptr)
                {
                    return Reject(AssetEditFailure::kMetadataPresent);
                }
                if (row->Analysis.Id.IsValid() && row->Analysis.Id != edit.Expected)
                {
                    return Reject(AssetEditFailure::kIdentityMismatch);
                }
                const auto old = Observe(*meta);
                if (!old)
                {
                    return Reject(AssetEditFailure::kMetadata);
                }
                Changes.push_back({.From = *old, .Bytes = {}});
            }
        }
        else
        {
            target = Destination(Host->Root, edit.Target);
            if (target.empty())
            {
                return Reject(AssetEditFailure::kTargetPath);
            }
            if (!edit.External.is_absolute() || edit.External.lexically_normal() != edit.External ||
                Fold(edit.External.extension()) != Fold(target.extension()) ||
                std::ranges::any_of(index.Author()->Scan().Mounts, [&](const auto& mount)
                                    { return std::ranges::starts_with(edit.External, mount.PhysicalRoot); }))
            {
                return Reject(AssetEditFailure::kSource);
            }
            const auto input = Observe(edit.External);
            if (!input || !CheckMesh(*input, target))
            {
                return Reject(AssetEditFailure::kSource);
            }
            const auto bytes = ReadAssetInput(*input);
            if (!bytes || !Add(target, *bytes))
            {
                return false;
            }
            if (edit.Decision != Decision::kRestore)
            {
                Vacant.push_back(Meta(edit.External));
                if (const auto available = NameAvailable(Vacant.back()); !available)
                {
                    Failure = available.error() == MakeAssetEditError(AssetEditFailure::kTargetOccupied)
                                  ? MakeAssetEditError(AssetEditFailure::kMetadataPresent)
                                  : available.error();
                    return false;
                }
            }
        }
        const auto prior = index.PreviousIdentity(Key);
        const auto* const importer = mesh ? "StaticMesh" : "BaseColorTexture";
        if (edit.Decision == Decision::kNew)
        {
            if (edit.Expected.IsValid() || (existing && (prior.IsValid() || !edit.External.empty())))
            {
                return Reject(AssetEditFailure::kKnownSource);
            }
            Id = NewId();
        }
        else
        {
            Id = edit.Expected;
            if (!Id.IsValid() || (existing && prior.IsValid() && prior != Id))
            {
                return Reject(AssetEditFailure::kIdentityMismatch);
            }
        }
        if (edit.Decision == Decision::kRestore)
        {
            const auto path = existing ? edit.External : Meta(edit.External);
            if (!path.is_absolute() || path.lexically_normal() != path || Fold(path.extension()) != ".meta")
            {
                return Reject(AssetEditFailure::kMetadata);
            }
            const auto old = Observe(path);
            const auto json = old ? ReadObject(*old) : std::nullopt;
            if (!json || files::Member(*json, "importer") != importer || files::Member(*json, "version") != 1)
            {
                return Reject(AssetEditFailure::kMetadata);
            }
            if (Identity(*json) != Id)
            {
                return Reject(AssetEditFailure::kIdentityMismatch);
            }
            for (const auto& file : Disk->ObservedFiles())
            {
                if (file.PhysicalIdentity == old->PhysicalIdentity)
                {
                    return file.Root == Host->Root && file.Role == FileRole::kSidecar && file.PairedKey.empty() &&
                           Add(Meta(target), {}, *old);
                }
            }
            const auto bytes = ReadAssetInput(*old, scene::kMaxSceneSourceBytes);
            return bytes && Add(Meta(target), *bytes);
        }
        if (existing && !edit.External.empty())
        {
            return false;
        }
        const Json meta{
            {"version", 1},
            {"asset", asset_tools::FormatAssetId(Id)},
            {"importer", importer},
            {"settings", Json::object()},
        };
        return Add(Meta(target), meta.dump());
    }

    [[nodiscard]] bool CheckPaths(const EditorAssetIndex& index, const SceneWorkspace& workspace,
                                  const asset_tools::SourceAnalysis& source, const FileRecord& file)
    {
        const auto uses = FindAuthorUses(index, workspace, source.Id);
        if (!uses)
        {
            return false;
        }
        for (const auto& use : Host->Paths)
        {
            const auto key = LogicalKey(use.Key);
            if (!use.Resolved || key.empty() || use.Location.empty())
            {
                return false;
            }
            if (key == source.Key || key == file.PairedKey)
            {
                Paths.push_back(use);
            }
        }
        if (source.Key == "/Game/scenes/origin.scene")
        {
            Paths.push_back({.Key = source.Key, .Location = "/Project/StartupScene"});
            Paths.push_back({.Key = source.Key, .Location = "/CommandLine/Scene"});
        }
        if (Request.Operation != Op::kMove)
        {
            return index.Disk().CanCheckDeletion() && Disk->ReferencesChecked() && uses->empty() && Paths.empty() &&
                   source.Kind != asset_tools::AssetKind::kInputMapping;
        }
        if (HasPathDependency(*uses))
        {
            return false;
        }
        auto moved = file;
        moved.Key = Key;
        moved.OriginalPath = Relative(Request.Target);
        auto updated = source;
        updated.Key = Key;
        const auto selection = index.Author()->Selection();
        const auto before = MatchingCookRules(selection, file, source);
        const auto after = MatchingCookRules(selection, moved, updated);
        if (!before || !after)
        {
            return false;
        }
        if (*before != *after)
        {
            for (const auto& rule : *before)
            {
                Paths.push_back({.Key = source.Key, .Location = rule});
            }
            for (const auto& rule : *after)
            {
                Paths.push_back({.Key = Key, .Location = rule});
            }
        }
        return true;
    }

    [[nodiscard]] bool Existing(const EditorAssetIndex& index, const SceneWorkspace& workspace)
    {
        const auto& edit = Request;
        const auto op = edit.Operation;
        const bool repair = op == Op::kRepairCopy;
        const bool remove = op == Op::kDelete || op == Op::kMoveOut;
        const auto key = LogicalKey(edit.Source);
        const auto* row = Disk->FindSourceAt(key);
        const auto* source = SingleFile(*Disk, key);
        if (row == nullptr || source == nullptr ||
            row->Status != (repair ? asset_tools::AssetStatus::kConflict : asset_tools::AssetStatus::kValid))
        {
            return Reject(AssetEditFailure::kSource);
        }
        if (!edit.Expected.IsValid() || edit.Expected != row->Analysis.Id)
        {
            return Reject(AssetEditFailure::kIdentityMismatch);
        }
        if (workspace.IsDirty(edit.Expected))
        {
            return Reject(AssetEditFailure::kDirty);
        }
        if ((remove || repair) != edit.Target.empty() || (op == Op::kMoveOut) == edit.External.empty() ||
            edit.Decision != Decision::kUnknown)
        {
            return false;
        }
        const auto input = Observe(*source);
        if (!input)
        {
            return Reject(AssetEditFailure::kSource);
        }
        const auto& analysis = row->Analysis;
        Id = edit.Expected;
        Key = remove || repair ? key : LogicalKey(edit.Target);
        fs::path target;
        if (!remove && !repair)
        {
            target = Destination(Host->Root, edit.Target);
            if (target.empty() || key == Key)
            {
                return Reject(AssetEditFailure::kTargetPath);
            }
        }
        if (op == Op::kCreateMaterial)
        {
            if (analysis.Kind != asset_tools::AssetKind::kTexture || !Key.ends_with(".material"))
            {
                return false;
            }
            Id = NewId();
            const Json material{
                {"version", 1},
                {"asset", asset_tools::FormatAssetId(Id)},
                {"baseColorTexture", asset_tools::FormatAssetId(edit.Expected)},
            };
            return Add(target, material.dump());
        }
        if (remove || op == Op::kMove)
        {
            const auto found = workspace.Documents.find(Id);
            if (found != workspace.Documents.end() &&
                ((!found->second.Writable || found->second.Path != source->Root / source->OriginalPath) ||
                 (remove && found->second.Current)))
            {
                return false;
            }
            if (!CheckPaths(index, workspace, analysis, *source))
            {
                return Reject(AssetEditFailure::kReferences);
            }
        }
        if (op == Op::kMoveOut)
        {
            target = edit.External;
            if (target.parent_path() != Host->Out || target.lexically_normal() != target)
            {
                return false;
            }
        }
        if (!target.empty() &&
            (Fold(target.extension()) != Fold(source->OriginalPath.extension()) || !CheckMesh(*source, target)))
        {
            return false;
        }
        const bool paired = source->Role == FileRole::kExternalSource;
        auto document = input;
        if (paired)
        {
            const auto* meta = SingleFile(*Disk, source->PairedKey);
            if (meta == nullptr || meta->PairedKey != key)
            {
                return false;
            }
            document = Observe(*meta);
            if (!document)
            {
                return false;
            }
        }
        if (op == Op::kCopy || repair)
        {
            auto json = ReadObject(*document);
            if (!json || Identity(*json) != Id)
            {
                return false;
            }
            Id = NewId();
            json->at("asset") = asset_tools::FormatAssetId(Id);
            if (repair)
            {
                Changes.push_back({.From = *document, .Bytes = {}});
                target = document->Root / document->OriginalPath;
            }
            else if (paired)
            {
                const auto bytes = ReadAssetInput(*input);
                if (!bytes || !Add(target, *bytes))
                {
                    return false;
                }
                target = Meta(target);
            }
            return Add(target, json->dump());
        }
        if (op == Op::kDelete)
        {
            Changes.push_back({.From = *input, .Bytes = {}});
            if (paired)
            {
                Changes.push_back({.From = *document, .Bytes = {}});
            }
            return true;
        }
        return (op == Op::kMove || op == Op::kMoveOut) && Add(target, {}, *input) &&
               (!paired || Add(Meta(target), {}, *document));
    }

    [[nodiscard]] bool Bound(const EditorAssetIndex& index, const SceneWorkspace& workspace) const
    {
        const auto* author = index.Author();
        return author != nullptr && Host && Host == workspace.Host && Epoch == index.Epoch() &&
               Revision == workspace.Revision() && !index.Disk().Stale && Disk && Disk == index.Disk().Snapshot &&
               Disk->ReferencesChecked() &&
               (!workspace.AuthorProjectId.IsValid() || author->ProjectId() == workspace.AuthorProjectId) &&
               Writable(*author, Host->Root, Host->Identity) && Unchanged(Host->Root, Host->Identity) &&
               (Request.Operation != Op::kMoveOut ||
                (!Host->Out.empty() && Unchanged(Host->Out, Host->OutIdentity) &&
                 std::ranges::all_of(author->Scan().Mounts, [&](const auto& mount)
                                     { return Disjoint(Host->Out, Host->OutIdentity, mount.PhysicalRoot); })));
    }

    [[nodiscard]] pg::Status Verify(const EditorAssetIndex& index, const SceneWorkspace& workspace) const
    {
        if (!Bound(index, workspace) ||
            !std::ranges::all_of(Inputs, [](const auto& file) { return VerifyAssetInput(file).has_value(); }))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kInputsChanged));
        }
        for (const auto& target : Vacant)
        {
            if (auto available = NameAvailable(target); !available)
            {
                return available;
            }
        }
        // 从全部挂载根重建当前来源集合，包含预检后新增的引用者和跨类型身份冲突。
        EditorAssetIndex current;
        if (!current.RefreshAuthor(*index.Author()) || current.Disk().Issues != index.Disk().Issues ||
            !std::ranges::equal(current.Disk().Snapshot->ObservedFiles(), Disk->ObservedFiles()))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kInputsChanged));
        }
        if (Request.Operation == Op::kDelete || Request.Operation == Op::kMoveOut)
        {
            const auto uses = FindAuthorUses(current, workspace, Id);
            const auto it = workspace.Documents.find(Id);
            if (!uses || !uses->empty() || (it != workspace.Documents.end() && it->second.Current))
            {
                return std::unexpected(MakeAssetEditError(AssetEditFailure::kReferences));
            }
        }
        if (Request.Operation == Op::kMove)
        {
            const auto uses = FindAuthorUses(current, workspace, Id);
            if (workspace.IsDirty(Id) || !uses || HasPathDependency(*uses))
            {
                return std::unexpected(MakeAssetEditError(AssetEditFailure::kReferences));
            }
        }
        return {};
    }

    [[nodiscard]] bool Refresh(EditorAssetIndex& next, const EditorAssetIndex& index,
                               const SceneWorkspace& workspace) const
    {
        if (!Bound(index, workspace) || !next.RefreshAuthor(*index.Author()))
        {
            return false;
        }
        const auto& snapshot = *next.Disk().Snapshot;
        // 暂存之后还有其他作者写入时，绝不把基于过期输入的副本接纳为成功。
        for (const auto& file : Inputs)
        {
            const auto changed =
                std::ranges::any_of(Changes, [&](const auto& change)
                                    { return change.From && change.From->PhysicalIdentity == file.PhysicalIdentity; });
            if (!changed && !VerifyAssetInput(file))
            {
                return false;
            }
        }
        const auto rows = snapshot.FindSource(Id);
        if (Request.Operation == Op::kDelete || Request.Operation == Op::kMoveOut)
        {
            return rows.empty() && next.Disk().CanCheckDeletion() && snapshot.FindFile(Key).empty();
        }
        if (rows.size() != 1 || rows.front()->Analysis.Key != Key || SingleFile(snapshot, Key) == nullptr ||
            rows.front()->Status != asset_tools::AssetStatus::kValid)
        {
            return false;
        }
        return std::ranges::all_of(next.Disk().Issues, [&](const auto& issue)
                                   { return std::ranges::contains(index.Disk().Issues, issue); });
    }

    void UpdateWorkspace(const EditorAssetIndex& index, SceneWorkspace& workspace) const
    {
        const auto found = workspace.Documents.find(Id);
        if (found == workspace.Documents.end())
        {
            return;
        }
        if (Request.Operation == Op::kDelete || Request.Operation == Op::kMoveOut)
        {
            workspace.Documents.erase(found);
        }
        else if (Request.Operation == Op::kMove)
        {
            auto& entry = found->second;
            const auto& file = *SingleFile(*index.Disk().Snapshot, Key);
            entry.Path = file.Root / file.OriginalPath;
            entry.Origin = file;
            entry.OriginEpoch = index.Epoch();
            if (entry.Version)
            {
                entry.Version->Parent = Changes.front().Parent;
            }
            for (auto& group : workspace.History)
            {
                for (auto& change : group)
                {
                    if (change.Asset == Id)
                    {
                        change.Path = entry.Path;
                    }
                }
            }
        }
    }
};

struct AssetEditAccess
{
    [[nodiscard]] static pg::Result<AssetEditPlan> Plan(const EditorAssetIndex& index, const SceneWorkspace& workspace,
                                                        const AssetEdit& edit)
    {
        auto data = std::make_shared<AssetEditData>();
        data->Host = workspace.Host;
        data->Disk = index.Disk().Snapshot;
        data->Revision = workspace.Revision();
        data->Epoch = index.Epoch();
        data->Request = edit;
        if (!data->Bound(index, workspace))
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kWorkspace));
        }
        if (!(edit.Operation == Op::kImport ? data->Import(index) : data->Existing(index, workspace)))
        {
            return std::unexpected(data->Failure);
        }
        if ((edit.Operation == Op::kImport || edit.Operation == Op::kCopy || edit.Operation == Op::kRepairCopy ||
             edit.Operation == Op::kCreateMaterial) &&
            !data->Unique())
        {
            return std::unexpected(MakeAssetEditError(AssetEditFailure::kDuplicateIdentity));
        }
        return AssetEditPlan(std::move(data));
    }
    [[nodiscard]] static const AssetEditData* Confirmed(const AssetEditPlan& plan)
    {
        return plan.Data && (plan.Data->Paths.empty() || plan.Reviewed) ? plan.Data.get() : nullptr;
    }
    static void RecordRecovery(EditorAssetIndex& index, std::span<const fs::path> recovery)
    {
        index.Recovery.append_range(recovery);
    }
};

pg::Status ApplyWithCheckpoint(EditorAssetIndex& index, SceneWorkspace& workspace, const AssetEditPlan& plan,
                               const EditCheckpoint& checkpoint)
{
    const auto* data = AssetEditAccess::Confirmed(plan);
    if (data == nullptr)
    {
        return std::unexpected(MakeAssetEditError(AssetEditFailure::kPaths));
    }
    auto next = index;
    std::vector<fs::path> recovery;
    auto status = CommitAssetFiles(
        data->Changes, checkpoint, [&] { return data->Verify(index, workspace); },
        [&] { return data->Refresh(next, index, workspace); }, recovery);
    if (status)
    {
        // 清理备份后重新取得成员集合，避免后续 Cook 使用含临时文件的快照。
        if (std::ranges::any_of(data->Changes, [](const auto& change) { return change.To.empty(); }))
        {
            auto cleaned = index;
            if (data->Refresh(cleaned, index, workspace) &&
                std::ranges::equal(cleaned.Disk().Snapshot->ObservedFiles(), next.Disk().Snapshot->ObservedFiles()))
            {
                next = std::move(cleaned);
            }
            else
            {
                next.Invalidate();
            }
        }
        index = std::move(next);
        data->UpdateWorkspace(index, workspace);
    }
    else if (!recovery.empty())
    {
        index.Invalidate();
    }
    AssetEditAccess::RecordRecovery(index, recovery);
    return status;
}
} // namespace detail

AssetEditPlan::AssetEditPlan(std::shared_ptr<const detail::AssetEditData> data)
    : Data(std::move(data))
{
}
asset_tools::AssetId AssetEditPlan::Id() const { return Data->Id; }
std::string_view AssetEditPlan::Key() const { return Data->Key; }
std::size_t AssetEditPlan::WriteCount() const { return Data->Changes.size(); }
std::span<const AssetPathUse> AssetEditPlan::PathUses() const { return Data->Paths; }
bool AssetEditPlan::ConfirmPaths(std::span<const AssetPathUse> reviewed)
{
    Reviewed = std::ranges::equal(reviewed, Data->Paths);
    return Reviewed;
}
pg::Result<AssetEditPlan> PlanAssetEdit(const EditorAssetIndex& index, const SceneWorkspace& workspace,
                                        const AssetEdit& edit)
{
    return detail::AssetEditAccess::Plan(index, workspace, edit);
}
pg::Result<AssetEditPlan> PlanBaseColorMaterial(const EditorAssetIndex& index, const SceneWorkspace& workspace,
                                                asset_tools::ProductId texture, std::string_view targetKey)
{
    if (!index.Disk().Snapshot || texture.SubId != 0)
    {
        return std::unexpected(MakeAssetEditError(AssetEditFailure::kTexture));
    }
    const auto products = index.Disk().Snapshot->FindProduct(texture);
    if (products.size() != 1 || products.front().Declaration->Kind != AssetKind::kTexture)
    {
        return std::unexpected(MakeAssetEditError(AssetEditFailure::kTexture));
    }
    // 与其他作者事务共享 /Game 域、实体根、身份、目标空闲和提交复核。
    return PlanAssetEdit(index, workspace,
                         {
                             .Operation = AssetEditOperation::kCreateMaterial,
                             .Source = products.front().Source->Analysis.Key,
                             .Target = std::string(targetKey),
                             .Expected = texture.Asset,
                         });
}
pg::Status ApplyAssetEdit(EditorAssetIndex& index, SceneWorkspace& workspace, const AssetEditPlan& plan)
{
    return detail::ApplyWithCheckpoint(index, workspace, plan, {});
}
} // namespace pg::editor
