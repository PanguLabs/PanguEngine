#include "AssetDrop.h"
#include "EditorAssetIndex.h"
#include "SceneDocumentSession.h"
#include "ScenePlaySession.h"
#include "SceneWorkspace.h"
#include <AssetAnalysis.h>
#include <AssetAnalysisTypes.h>
#include <AssetDomains.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <expected>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace pg::editor
{
namespace
{
using Reason = EditErrorReason;
using Json = nlohmann::json;

struct ResourceField
{
    scene::AssetId Source;
    const scene::ResourceKey* Value{};
};

[[nodiscard]] ResourceField ResolveField(const scene::SceneRecipe& recipe, const scene::FieldSchema& schema,
                                         const scene::FieldKey& key)
{
    const auto fields = schema.find(key.Component);
    if (fields == schema.end() || !fields->second.contains(key.Field))
    {
        return {};
    }
    const auto& description = fields->second.at(key.Field);
    if (description.Kind != scene::FieldKind::kResource)
    {
        return {};
    }
    for (const auto& instance : recipe.Instances)
    {
        if (!std::ranges::starts_with(key.Object.Placements, instance.Placement))
        {
            continue;
        }
        const auto relative = std::span{key.Object.Placements}.subspan(instance.Placement.size());
        const auto node = std::ranges::find_if(
            instance.Nodes, [&](const auto& item)
            { return item.Key.Node == key.Object.Node && std::ranges::equal(item.Key.Placements, relative); });
        if (node == instance.Nodes.end())
        {
            continue;
        }
        const auto component = std::ranges::find(node->Components, key.Component, &scene::ComponentRecipe::Id);
        if (component == node->Components.end())
        {
            return {};
        }
        const auto field = std::ranges::find(component->Fields, key.Field, &scene::FieldRecipe::Id);
        if (field != component->Fields.end() && field->Type == description.Type)
        {
            return {.Source = node->SourceAsset, .Value = std::get_if<scene::ResourceKey>(&field->Data)};
        }
        return {};
    }
    return {};
}

[[nodiscard]] bool VerifySource(const asset_tools::RegistrySnapshot& snapshot, const asset_tools::FileRecord& file)
{
    if (!asset_tools::VerifyAssetInput(file))
    {
        return false;
    }
    if (file.Role == asset_tools::FileRole::kNativeSource)
    {
        return true;
    }
    const auto pair = snapshot.FindFile(file.PairedKey);
    return pair.size() == 1 && pair.front()->Role == asset_tools::FileRole::kSidecar &&
           pair.front()->PairedKey == file.Key && asset_tools::VerifyAssetInput(*pair.front());
}

[[nodiscard]] bool CanReference(const EditorAssetIndex& assets, scene::AssetId root, const AssetDrag& drag,
                                const asset_tools::ResourceFieldSchema& field, const Json& value)
{
    const auto& snapshot = *assets.Disk().Snapshot;
    if (!assets.Disk().GlobalIssues.empty() || assets.Author()->RequiresExternalValidation())
    {
        return false;
    }
    const auto selection = assets.Author()->Selection();
    std::vector<asset_tools::AssetIssue> issues;
    const asset_tools::detail::RegistryDomains domains(snapshot, selection.Mounts, selection.Domains, issues);
    const auto scenes = snapshot.FindSource(root);
    if (!issues.empty() || scenes.size() != 1)
    {
        return false;
    }
    asset_tools::ReferenceSite site{
        .Target = drag.Product,
        .ExpectedKind = field.ExpectedKind,
        .Key = scenes.front()->Analysis.Key,
        .Location = {},
        .Policy = field.Defaults,
    };
    // 合成字段已按作者 Schema 校验。换产品时保留字段显式指定的引用策略。
    if (value.contains("load"))
    {
        site.Policy.Load =
            value.at("load") == "Hard" ? asset_tools::ReferenceLoad::kHard : asset_tools::ReferenceLoad::kSoft;
    }
    if (value.contains("scope"))
    {
        site.Policy.Scope = value.at("scope") == "EditorOnly" ? asset_tools::ReferenceScope::kEditorOnly
                                                              : asset_tools::ReferenceScope::kRuntime;
    }
    if (value.contains("location"))
    {
        site.Policy.Location = value.at("location") == "External" ? asset_tools::ReferenceLocation::kExternal
                                                                  : asset_tools::ReferenceLocation::kLocal;
    }
    return domains.Resolve(*scenes.front(), site).has_value();
}
} // namespace

std::optional<AssetDrag> SceneDocumentSession::BeginAssetDrag(std::string_view key)
{
    const auto* workspace = Workspace();
    const auto* project = Assets.Author();
    const auto& disk = Assets.Disk();
    const auto* source = Assets.FindEntry(key);
    if (workspace == nullptr || project == nullptr || !disk.Snapshot || disk.Stale || source == nullptr ||
        !source->Id.IsValid() || source->Status != asset_tools::AssetStatus::kValid)
    {
        return {};
    }
    const auto root = workspace->Documents.find(Root());
    const auto files = disk.Snapshot->FindFile(key);
    const asset_tools::ProductId product{.Asset = source->Id};
    const auto products = disk.Snapshot->FindProduct(product);
    if (root == workspace->Documents.end() || files.size() != 1 ||
        disk.Snapshot->FindSource(product.Asset).size() != 1 || products.size() != 1 ||
        products.front().Source->Analysis.Key != key || products.front().Declaration->Kind != source->Kind)
    {
        return {};
    }
    const auto selection = project->Selection();
    const auto mount =
        std::ranges::find(selection.Mounts, files.front()->MountPrefix, &asset_tools::AssetMount::VirtualPrefix);
    if (mount == selection.Mounts.end())
    {
        return {};
    }
    const auto owners = selection.Domains.Owners;
    const auto owner = std::ranges::find_if(owners, [&](const auto& policy)
                                            { return policy.Enabled && policy.Owner.Id == mount->Owner; });
    const auto& version = root->second.Version;
    if (owner == owners.end() || !version)
    {
        return {};
    }
    return AssetDrag{
        .Product = product,
        .Kind = source->Kind,
        .Domain = owner->Owner.Domain,
        .Epoch = Assets.Epoch(),
        .Key = source->Key,
        .Session = SessionNumber,
        .Revision = workspace->Revision(),
        .Version = *version,
        .Selection = Selection(),
    };
}

Status SceneDocumentSession::DropAsset(const AssetDrag& drag, const scene::FieldKey& key)
{
    const auto reject = [this](Reason reason) -> Status
    { return std::unexpected(EditError{.Reason = reason, .Document = Root(), .Content = {}, .Collision = {}}); };
    auto* workspace = Workspace();
    if (workspace == nullptr || drag.Session != SessionNumber || drag.Revision != workspace->Revision() ||
        drag.Epoch != Assets.Epoch() || drag.Selection != Selection())
    {
        return reject(Reason::kDragExpired);
    }
    const auto current = BeginAssetDrag(drag.Key);
    if (!current || current->Product != drag.Product || current->Kind != drag.Kind || current->Domain != drag.Domain)
    {
        return reject(Reason::kAssetChanged);
    }
    const auto& root = workspace->Documents.at(Root());
    if (!root.Writable || Play()->HasPlay())
    {
        return reject(Reason::kReadOnly);
    }
    if (current->Version != drag.Version || CurrentIdentityConflict() || !VerifyAuthorDocument(Root(), true) ||
        !Assets.Author()->InputsUnchanged())
    {
        return reject(Reason::kVersionChanged);
    }
    const auto& snapshot = *Assets.Disk().Snapshot;
    if (!VerifySource(snapshot, *snapshot.FindFile(drag.Key).front()))
    {
        return reject(Reason::kAssetChanged);
    }
    const auto fields = asset_tools::BuiltinResourceFields();
    const auto field = std::ranges::find_if(fields, [&](const auto& item)
                                            { return item.Component == key.Component && item.Field == key.Field; });
    if (Selection() != key.Object || field == fields.end())
    {
        return reject(Reason::kAssetField);
    }
    if (field->ExpectedKind != drag.Kind)
    {
        return reject(Reason::kAssetKindMismatch);
    }
    // 只替换身份，保留该位置的显式策略，包括投影后不再可见的 scope。
    const auto authored = workspace->ComposeFields(Root());
    const auto resolved = ResolveField(authored.Recipe, Schema, key);
    if (resolved.Value == nullptr)
    {
        return reject(Reason::kAssetField);
    }
    // 合成节点仅记录最终来源。沿作者快照逐层复核，防止索引刷新前中间 Prefab 已被替换。
    auto source = Root();
    for (const auto placement : key.Object.Placements)
    {
        const auto& document = workspace->Documents.at(source).Current;
        if (!document)
        {
            return reject(Reason::kVersionChanged);
        }
        const auto child = std::ranges::find(document->Placements, placement, &scene::DocumentPlacement::Id);
        if (child == document->Placements.end() || !VerifyAuthorDocument(child->Asset, false))
        {
            return reject(Reason::kVersionChanged);
        }
        source = child->Asset;
    }
    if (source != resolved.Source)
    {
        return reject(Reason::kVersionChanged);
    }
    auto value = Json::parse(resolved.Value->Value, nullptr, false);
    if (!value.is_object() || !value.contains("asset") || !value.at("asset").is_string())
    {
        return reject(Reason::kAssetField);
    }
    if (!CanReference(Assets, Root(), drag, *field, value))
    {
        return reject(Reason::kAssetDomain);
    }
    const auto previous = asset_tools::ParseAssetId(value.at("asset").get_ref<const std::string&>());
    if (previous && *previous == drag.Product.Asset && value.value("subId", 0U) == drag.Product.SubId)
    {
        return {};
    }
    value.update(Json{{"asset", asset_tools::FormatAssetId(drag.Product.Asset)}, {"subId", drag.Product.SubId}});
    const SetField edit{
        .Key = key,
        .Value = {.Type = Schema.at(key.Component).at(key.Field).Type, .Data = value.dump()},
    };
    return workspace->Apply({.Document = Root(), .Operations = {{.Document = Root(), .Change = edit}}});
}
} // namespace pg::editor
