#include <SceneWorkspace.h>

#include <PanguPlatform.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <ScenePlaySession.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace scene;
using Reason = EditErrorReason;
using DocumentsByAsset = std::map<AssetId, SceneDocument>;

[[nodiscard]] std::unexpected<EditError> Failure(Reason reason, AssetId asset)
{
    return std::unexpected(EditError{.Reason = reason, .Document = asset, .Content = {}, .Collision = {}});
}

[[nodiscard]] std::unexpected<EditError> ContentFailure(AssetId asset, ContentIssue issue)
{
    return std::unexpected(
        EditError{.Reason = Reason::kContent, .Document = asset, .Content = std::move(issue), .Collision = {}});
}

[[nodiscard]] ContentIssue IssueAt(AssetId asset, ContentIssueReason reason, const FieldKey& key = {})
{
    ContentIssue issue{};
    issue.Reason = reason;
    issue.Document = asset;
    issue.SourceAsset = asset;
    issue.Placements = key.Object.Placements;
    issue.Node = key.Object.Node;
    issue.Component = key.Component;
    issue.Field = key.Field;
    return issue;
}

class StagedSource final : public ContentSource
{
public:
    StagedSource(const DocumentsByAsset& documents, ContentSource& workspace)
        : Documents(&documents)
        , Workspace(&workspace)
    {
    }

    [[nodiscard]] std::expected<SceneDocument, ContentIssue> Read(AssetId asset) override
    {
        const auto found = Documents->find(asset);
        if (found != Documents->end())
        {
            return found->second;
        }
        return Workspace->Read(asset);
    }

private:
    const DocumentsByAsset* Documents;
    ContentSource* Workspace;
};

class TemporaryFile
{
public:
    explicit TemporaryFile(const std::filesystem::path& path)
        : Path(&path)
    {
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;
    TemporaryFile(TemporaryFile&&) = delete;
    TemporaryFile& operator=(TemporaryFile&&) = delete;

    ~TemporaryFile()
    {
        if (Path != nullptr)
        {
            std::error_code ignored;
            std::filesystem::remove(*Path, ignored);
        }
    }

    void Release() noexcept { Path = nullptr; }

private:
    const std::filesystem::path* Path;
};

using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

[[nodiscard]] File OpenExclusive(const std::filesystem::path& path)
{
    // macOS 系统 libc++ 可能不接受 fstream::noreplace，C 运行库支持独占创建。
#if PG_PLATFORM_WINDOWS
    std::FILE* output = nullptr;
    // UCRT 通过 <cstdio> 提供此宽字符扩展。
    // NOLINTNEXTLINE(misc-include-cleaner)
    const auto opened = _wfopen_s(&output, path.c_str(), L"wbx");
    return {opened == 0 ? output : nullptr, std::fclose};
#else
    return {std::fopen(path.c_str(), "wbx"), std::fclose};
#endif
}

[[nodiscard]] bool ReplaceFile(const std::filesystem::path& path, std::string_view bytes)
{
    static std::atomic<std::uint64_t> nextTemp{};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto number = nextTemp.fetch_add(1, std::memory_order_relaxed);
    const auto temp = path.parent_path() / std::format(".pangu-scene-{}-{}.tmp", ticks, number);

    auto output = OpenExclusive(temp);
    if (!output)
    {
        return false;
    }
    TemporaryFile cleanup(temp);
    const auto written = std::fwrite(bytes.data(), 1, bytes.size(), output.get());
    const auto closed = std::fclose(output.release());
    if (written != bytes.size() || closed != 0)
    {
        return false;
    }

    std::error_code error;
    std::filesystem::rename(temp, path, error);
    if (error)
    {
        return false;
    }
    cleanup.Release();
    return true;
}

[[nodiscard]] OverrideRecord AsOverride(const FieldKey& key, const FieldValue& value)
{
    auto relative = key;
    const auto top = relative.Object.Placements.front();
    relative.Object.Placements.erase(relative.Object.Placements.begin());
    return {.TopPlacement = top, .Key = std::move(relative), .OriginalValue = value};
}

[[nodiscard]] auto FindOverride(SceneDocument& document, const OverrideRecord& addressed)
{
    return std::ranges::find_if(
        document.Overrides, [&addressed](const OverrideRecord& record)
        { return record.TopPlacement == addressed.TopPlacement && record.Key == addressed.Key; });
}

[[nodiscard]] DocumentField* FindLocalField(SceneDocument& document, const FieldKey& key)
{
    const auto node = std::ranges::find(document.Nodes, key.Object.Node, &DocumentNode::Id);
    if (node == document.Nodes.end())
    {
        return nullptr;
    }
    const auto component = std::ranges::find(node->Components, key.Component, &DocumentComponent::Id);
    if (component == node->Components.end())
    {
        return nullptr;
    }
    const auto field = std::ranges::find(component->Fields, key.Field, &DocumentField::Id);
    return field == component->Fields.end() ? nullptr : &*field;
}

[[nodiscard]] const FieldDescription* DescribeField(const FieldSchema& schema, const FieldKey& key)
{
    const auto component = schema.find(key.Component);
    if (component == schema.end())
    {
        return nullptr;
    }
    const auto field = component->second.find(key.Field);
    return field == component->second.end() ? nullptr : &field->second;
}

[[nodiscard]] bool SamePlacement(const FieldKey& from, const FieldKey& to)
{
    return from != to && !from.Object.Placements.empty() && !to.Object.Placements.empty() &&
           from.Object.Placements.front() == to.Object.Placements.front();
}

[[nodiscard]] bool HasChoice(CollisionChoice choice)
{
    return choice == CollisionChoice::kReport || choice == CollisionChoice::kKeepTarget ||
           choice == CollisionChoice::kUseIncoming;
}

[[nodiscard]] bool AuthoredParentCycle(const SceneDocument& before, const SceneDocument& after, NodeId node)
{
    // Compose 将问题定位到环内一条边。沿环检查事务是否写入了任一条边。
    const auto start = node;
    for (auto remaining = after.Nodes.size(); remaining != 0; --remaining)
    {
        const auto current = std::ranges::find(after.Nodes, node, &DocumentNode::Id);
        if (current == after.Nodes.end())
        {
            return false;
        }
        const auto parent = current->Parent;
        if (!parent)
        {
            return false;
        }
        const auto previous = std::ranges::find(before.Nodes, node, &DocumentNode::Id);
        if (previous == before.Nodes.end() || previous->Parent != parent)
        {
            return true;
        }
        node = *parent;
        if (node == start)
        {
            break;
        }
    }
    return false;
}

[[nodiscard]] Status ValidateParents(const SceneDocument& before, const SceneDocument& after, ContentSource& source,
                                     const FieldSchema& schema)
{
    const auto composed = Compose(after.Asset, source, schema);
    for (const auto& issue : composed.Issues)
    {
        if (issue.Reason == ContentIssueReason::kParentCycle && issue.Document == after.Asset &&
            issue.Placements.empty() && AuthoredParentCycle(before, after, issue.Node))
        {
            return ContentFailure(after.Asset, issue);
        }
    }
    return {};
}

class TransactionWriter
{
public:
    TransactionWriter(ContentSource& source, const FieldSchema& schema)
        : Source(&source)
        , Schema(&schema)
    {
    }

    [[nodiscard]] Status Write(SceneDocument& document, const SetField& edit) const;
    [[nodiscard]] static Status Write(SceneDocument& document, const RestoreInheritance& edit);
    [[nodiscard]] static Status Write(SceneDocument& document, const DeleteNode& edit);
    [[nodiscard]] static Status Write(SceneDocument& document, const RestoreNode& edit);
    [[nodiscard]] static Status Write(SceneDocument& document, const DeletePlacement& edit);
    [[nodiscard]] static Status Write(SceneDocument& document, const RestorePlacement& edit);
    [[nodiscard]] static Status Write(SceneDocument& document, const DiscardOverride& edit);
    [[nodiscard]] Status Write(SceneDocument& document, const OverrideRebind& edit) const;
    [[nodiscard]] Status Write(SceneDocument& document, const RewriteReference& edit) const;

private:
    [[nodiscard]] Status WriteField(SceneDocument& document, const SetField& edit, bool resolveReference) const;
    [[nodiscard]] Status ValidateField(AssetId asset, const FieldKey& key, bool resolveReference) const;

    ContentSource* Source;
    const FieldSchema* Schema;
};

Status TransactionWriter::ValidateField(AssetId asset, const FieldKey& key, bool resolveReference) const
{
    const auto composition = Compose(asset, *Source, *Schema);
    for (const auto& issue : composition.Issues)
    {
        if (issue.Document != asset || issue.Placements != key.Object.Placements || issue.Node != key.Object.Node ||
            issue.Component != key.Component || issue.Field != key.Field)
        {
            continue;
        }
        switch (issue.Reason)
        {
        case ContentIssueReason::kUnresolvedReference:
        case ContentIssueReason::kReferenceTypeMismatch:
            if (!resolveReference)
            {
                continue;
            }
            return ContentFailure(asset, issue);
        case ContentIssueReason::kDuplicateOverride:
        case ContentIssueReason::kIncompatibleField:
        case ContentIssueReason::kInvalidIdentity:
        case ContentIssueReason::kInvalidValue:
        case ContentIssueReason::kMissingOverrideTarget:
        case ContentIssueReason::kUnknownField:
            return ContentFailure(asset, issue);
        default:
            break;
        }
    }
    return {};
}

Status TransactionWriter::WriteField(SceneDocument& document, const SetField& edit, bool resolveReference) const
{
    const auto* description = DescribeField(*Schema, edit.Key);
    if (description == nullptr || description->Type != edit.Value.Type)
    {
        return ContentFailure(document.Asset,
                              IssueAt(document.Asset, ContentIssueReason::kIncompatibleField, edit.Key));
    }
    if (edit.Key.Object.Placements.empty())
    {
        auto* field = FindLocalField(document, edit.Key);
        if (field == nullptr || field->Value.Type != edit.Value.Type)
        {
            return ContentFailure(document.Asset,
                                  IssueAt(document.Asset, ContentIssueReason::kIncompatibleField, edit.Key));
        }
        field->Value = edit.Value;
    }
    else
    {
        auto candidate = AsOverride(edit.Key, edit.Value);
        const auto found = FindOverride(document, candidate);
        if (found == document.Overrides.end())
        {
            document.Overrides.push_back(std::move(candidate));
        }
        else
        {
            found->OriginalValue = edit.Value;
        }
    }
    return ValidateField(document.Asset, edit.Key, resolveReference);
}

Status TransactionWriter::Write(SceneDocument& document, const SetField& edit) const
{
    return WriteField(document, edit, false);
}

Status TransactionWriter::Write(SceneDocument& document, const RestoreInheritance& edit)
{
    return Write(document, DiscardOverride{.Key = edit.Key});
}

Status TransactionWriter::Write(SceneDocument& document, const DiscardOverride& edit)
{
    if (edit.Key.Object.Placements.empty())
    {
        return Failure(Reason::kInvalidOperation, document.Asset);
    }
    const auto found = FindOverride(document, AsOverride(edit.Key, {}));
    if (found == document.Overrides.end())
    {
        return ContentFailure(document.Asset,
                              IssueAt(document.Asset, ContentIssueReason::kMissingOverrideTarget, edit.Key));
    }
    document.Overrides.erase(found);
    return {};
}

Status TransactionWriter::Write(SceneDocument& document, const OverrideRebind& edit) const
{
    if (!SamePlacement(edit.From, edit.To) || !HasChoice(edit.Choice))
    {
        return Failure(Reason::kInvalidOperation, document.Asset);
    }
    const auto source = FindOverride(document, AsOverride(edit.From, {}));
    if (source == document.Overrides.end())
    {
        return ContentFailure(document.Asset,
                              IssueAt(document.Asset, ContentIssueReason::kMissingOverrideTarget, edit.From));
    }

    auto replacement = AsOverride(edit.To, source->OriginalValue);
    const auto target = FindOverride(document, replacement);
    if (target == document.Overrides.end())
    {
        *source = std::move(replacement);
        return ValidateField(document.Asset, edit.To, false);
    }
    if (edit.Choice == CollisionChoice::kReport)
    {
        return std::unexpected(EditError{
            .Reason = Reason::kOverrideCollision,
            .Document = document.Asset,
            .Content = {},
            .Collision = OverrideCollision{.Incoming = *source, .Target = *target},
        });
    }
    if (edit.Choice == CollisionChoice::kUseIncoming)
    {
        *target = std::move(replacement);
        const auto valid = ValidateField(document.Asset, edit.To, false);
        if (!valid)
        {
            return valid;
        }
    }
    document.Overrides.erase(source);
    return {};
}

Status TransactionWriter::Write(SceneDocument& document, const RewriteReference& edit) const
{
    const auto* description = DescribeField(*Schema, edit.Key);
    if (description == nullptr)
    {
        return ContentFailure(document.Asset, IssueAt(document.Asset, ContentIssueReason::kUnknownField, edit.Key));
    }
    return WriteField(document, {.Key = edit.Key, .Value = {.Type = description->Type, .Data = edit.Value}}, true);
}

Status TransactionWriter::Write(SceneDocument& document, const DeleteNode& edit)
{
    if (std::ranges::find(document.Nodes, edit.Node, &DocumentNode::Id) == document.Nodes.end())
    {
        return Failure(Reason::kInvalidOperation, document.Asset);
    }

    std::set<NodeId> removed{edit.Node};
    for (auto count = std::size_t{}; count != removed.size();)
    {
        count = removed.size();
        for (const auto& node : document.Nodes)
        {
            if (node.Parent && removed.contains(*node.Parent))
            {
                removed.insert(node.Id);
            }
        }
    }
    std::erase_if(document.Nodes, [&removed](const DocumentNode& node) { return removed.contains(node.Id); });
    std::erase_if(document.Placements, [&removed](const DocumentPlacement& placement)
                  { return placement.Parent && removed.contains(*placement.Parent); });
    return {};
}

Status TransactionWriter::Write(SceneDocument& document, const RestoreNode& edit)
{
    document.Nodes.push_back(edit.Node);
    return {};
}

Status TransactionWriter::Write(SceneDocument& document, const DeletePlacement& edit)
{
    const auto count = std::erase_if(document.Placements,
                                     [&edit](const DocumentPlacement& value) { return value.Id == edit.Placement; });
    return count == 1 ? Status{} : Failure(Reason::kInvalidOperation, document.Asset);
}

Status TransactionWriter::Write(SceneDocument& document, const RestorePlacement& edit)
{
    document.Placements.push_back(edit.Placement);
    return {};
}
} // namespace

Status RebindOverride(EditTransaction& edit, const FieldKey& from, const FieldKey& to, CollisionChoice choice)
{
    if (!edit.Document.IsValid() || !SamePlacement(from, to) || !HasChoice(choice))
    {
        return Failure(Reason::kInvalidOperation, edit.Document);
    }
    edit.Operations.push_back(
        {.Document = edit.Document, .Change = OverrideRebind{.From = from, .To = to, .Choice = choice}});
    return {};
}

SceneWorkspace::SceneWorkspace(FieldSchema schema)
    : Schema(std::move(schema))
{
}

Status SceneWorkspace::Register(AssetId id, const std::filesystem::path& path, std::optional<DocumentKind> kind)
{
    if (!id.IsValid() || path.empty())
    {
        return Failure(Reason::kInvalidOperation, id);
    }
    std::error_code error;
    const auto absolute = std::filesystem::absolute(path, error);
    if (error)
    {
        return Failure(Reason::kReadFailed, id);
    }
    const auto boundPath = std::filesystem::weakly_canonical(absolute, error);
    if (error)
    {
        return Failure(Reason::kReadFailed, id);
    }
    const auto [entry, inserted] =
        Documents.try_emplace(id, Entry{.Path = boundPath, .Kind = kind, .Current = {}, .Saved = {}});
    if (!inserted && (entry->second.Path != boundPath || (kind && entry->second.Kind && kind != entry->second.Kind)))
    {
        return Failure(Reason::kAlreadyOpen, id);
    }
    if (kind)
    {
        if (entry->second.Current && entry->second.Current->Kind != *kind)
        {
            return ContentFailure(id, IssueAt(id, ContentIssueReason::kInvalidKind));
        }
        entry->second.Kind = kind;
    }
    return {};
}

Status SceneWorkspace::Open(AssetId id, const std::filesystem::path& path)
{
    const bool registered = Documents.contains(id);
    const auto result = Register(id, path);
    if (!result)
    {
        return result;
    }
    const auto loaded = Load(id, Documents.at(id));
    if (!loaded && !registered)
    {
        Documents.erase(id);
    }
    return loaded;
}

Status SceneWorkspace::Load(AssetId id, Entry& entry)
{
    if (entry.Current)
    {
        return {};
    }
    std::error_code error;
    if (!std::filesystem::is_regular_file(entry.Path, error))
    {
        return Failure(Reason::kReadFailed, id);
    }
    std::ifstream input(entry.Path, std::ios::binary);
    if (!input)
    {
        return Failure(Reason::kReadFailed, id);
    }
    std::string bytes;
    std::array<char, 8192> buffer{};
    while (input.read(buffer.data(), static_cast<std::streamsize>(buffer.size())))
    {
        if (bytes.size() > kMaxSceneSourceBytes - buffer.size())
        {
            return Failure(Reason::kReadFailed, id);
        }
        bytes.append(buffer.data(), buffer.size());
    }
    const auto remaining = static_cast<std::size_t>(input.gcount());
    if (input.bad() || !input.eof() || remaining > kMaxSceneSourceBytes - bytes.size())
    {
        return Failure(Reason::kReadFailed, id);
    }
    bytes.append(buffer.data(), remaining);

    auto decoded = DecodeDocument(bytes);
    if (!decoded)
    {
        return ContentFailure(id, std::move(decoded.error()));
    }
    if (decoded->Asset != id)
    {
        auto issue = IssueAt(id, ContentIssueReason::kAssetMismatch);
        issue.SourceAsset = decoded->Asset;
        return ContentFailure(id, std::move(issue));
    }
    if (entry.Kind && decoded->Kind != *entry.Kind)
    {
        auto issue = IssueAt(id, ContentIssueReason::kInvalidKind);
        issue.Path = "/kind";
        return ContentFailure(id, std::move(issue));
    }
    entry.Current = std::make_shared<const SceneDocument>(std::move(*decoded));
    entry.Saved = entry.Current;
    return {};
}

Status SceneWorkspace::Close(AssetId id)
{
    if (IsDirty(id))
    {
        return Failure(Reason::kDirtyDocument, id);
    }
    if (Documents.erase(id) == 0)
    {
        return Failure(Reason::kNotOpen, id);
    }
    return {};
}

Status SceneWorkspace::Save(AssetId id)
{
    const auto found = Documents.find(id);
    if (found == Documents.end())
    {
        return Failure(Reason::kNotOpen, id);
    }
    auto& entry = found->second;
    const auto loaded = Load(id, entry);
    if (!loaded)
    {
        return loaded;
    }
    auto encoded = EncodeDocument(*entry.Current);
    if (!encoded)
    {
        return ContentFailure(id, std::move(encoded.error()));
    }
    if (!ReplaceFile(entry.Path, *encoded))
    {
        return Failure(Reason::kSaveFailed, id);
    }
    entry.Saved = entry.Current;
    return {};
}

bool SceneWorkspace::IsDirty(AssetId id) const
{
    const auto found = Documents.find(id);
    return found != Documents.end() && found->second.Current != found->second.Saved &&
           *found->second.Current != *found->second.Saved;
}

std::expected<SceneDocument, ContentIssue> SceneWorkspace::Read(AssetId asset)
{
    const auto found = Documents.find(asset);
    if (found == Documents.end())
    {
        return std::unexpected(IssueAt(asset, ContentIssueReason::kMissingAsset));
    }
    auto loaded = Load(asset, found->second);
    if (!loaded)
    {
        auto& detail = loaded.error().Content;
        return std::unexpected(detail ? std::move(*detail) : IssueAt(asset, ContentIssueReason::kMissingAsset));
    }
    return *found->second.Current;
}

Composition SceneWorkspace::Preview(AssetId root) { return Compose(root, *this, Schema); }

void SceneWorkspace::RefreshPreviews()
{
    const auto previews = Previews;
    for (auto* preview : previews)
    {
        if (std::ranges::contains(Previews, preview))
        {
            preview->WorkspaceChanged();
        }
    }
}

Status SceneWorkspace::Apply(const EditTransaction& edit)
{
    DocumentsByAsset staged;
    for (const auto& operation : edit.Operations)
    {
        const auto found = Documents.find(operation.Document);
        if (found == Documents.end())
        {
            return Failure(Reason::kNotOpen, operation.Document);
        }
        const auto loaded = Load(operation.Document, found->second);
        if (!loaded)
        {
            return loaded;
        }
        staged.try_emplace(operation.Document, *found->second.Current);
    }
    StagedSource source(staged, *this);
    const TransactionWriter writer(source, Schema);
    std::set<AssetId> restoredNodes;
    for (const auto& operation : edit.Operations)
    {
        auto& document = staged.at(operation.Document);
        const auto written =
            std::visit([&](const auto& change) { return writer.Write(document, change); }, operation.Change);
        if (!written)
        {
            return written;
        }
        if (std::holds_alternative<RestoreNode>(operation.Change))
        {
            restoredNodes.insert(operation.Document);
        }
    }

    std::erase_if(staged, [this](const auto& entry) { return *Documents.at(entry.first).Current == entry.second; });
    for (const auto& [id, candidate] : staged)
    {
        auto encoded = EncodeDocument(candidate);
        if (!encoded)
        {
            return ContentFailure(id, std::move(encoded.error()));
        }
    }
    for (const auto id : restoredNodes)
    {
        const auto candidate = staged.find(id);
        if (candidate != staged.end())
        {
            const auto parents = ValidateParents(*Documents.at(id).Current, candidate->second, source, Schema);
            if (!parents)
            {
                return parents;
            }
        }
    }
    if (staged.empty())
    {
        return {};
    }

    std::vector<DocumentChange> changes;
    changes.reserve(staged.size());
    for (auto& [id, candidate] : staged)
    {
        const auto& entry = Documents.at(id);
        changes.push_back({
            .Asset = id,
            .Path = entry.Path,
            .Before = entry.Current,
            .After = std::make_shared<const SceneDocument>(std::move(candidate)),
        });
    }
    History.push_back(std::move(changes));
    for (const auto& change : History.back())
    {
        Documents.at(change.Asset).Current = change.After;
    }
    RefreshPreviews();
    return {};
}

Status SceneWorkspace::Undo()
{
    if (History.empty())
    {
        return Failure(Reason::kNothingToUndo, {});
    }
    for (const auto& change : History.back())
    {
        const auto found = Documents.find(change.Asset);
        if (found == Documents.end())
        {
            return Failure(Reason::kNotOpen, change.Asset);
        }
        // 关闭后重开可能读到外部改过的版本。
        if (found->second.Path != change.Path || !found->second.Current || *found->second.Current != *change.After)
        {
            return Failure(Reason::kVersionChanged, change.Asset);
        }
    }
    for (const auto& change : History.back())
    {
        Documents.at(change.Asset).Current = change.Before;
    }
    History.pop_back();
    RefreshPreviews();
    return {};
}
} // namespace pg::editor
