#include "PlaySnapshot.h"
#include "EditorAssetAccess.h"
#include "MappingIdentity.h"
#include "PreviewWorker.h"
#include <AssetAnalysisTypes.h>
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetIdentity.h>
#include <AssetIdentityTypes.h>
#include <AssetLoadHandle.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <AuthorScene.h>
#include <EditorAssetIndex.h>
#include <InputAssets.h>
#include <InputMapping.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <SceneWorkspace.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::editor
{
asset::ProductId RuntimeProduct(asset_tools::ProductId id) noexcept
{
    asset::ProductId result;
    result.SubId = id.SubId;
    for (std::size_t i = 0; i < 8; ++i)
    {
        result.Asset.Bytes.at(i) = static_cast<std::byte>(id.Asset.High >> ((7 - i) * 8));
        result.Asset.Bytes.at(i + 8) = static_cast<std::byte>(id.Asset.Low >> ((7 - i) * 8));
    }
    return result;
}

namespace
{
using asset_tools::ProductId;
using asset_tools::RegistrySnapshot;

[[nodiscard]] auto Invalid() { return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidSource)); }

[[nodiscard]] pg::Status ReadMappings(const asset_tools::AuthorProject& project, const RegistrySnapshot& snapshot,
                                      PlaySnapshot& result, std::string& diagnostic)
{
    const auto initial = project.Scan().Analysis.InitialMappings;
    result.Manifest.InitialMappings.assign(initial.begin(), initial.end());
    std::map<std::string, const asset_tools::FileRecord*, std::less<>> files;
    for (const auto* source :
         snapshot.FindSources({.Kind = AssetKind::kInputMapping, .Name = {}, .Status = {}, .Tag = {}}))
    {
        const auto& analysis = source->Analysis;
        const auto found = snapshot.FindFile(analysis.Key);
        const auto id = input::content::ParseMappingId(asset_tools::FormatAssetId(analysis.Id));
        if (!id || source->Status != asset_tools::AssetStatus::kValid || found.size() != 1 || !analysis.Mapping ||
            analysis.Mapping->Id != *id)
        {
            diagnostic = analysis.Key + " invalid input source";
            if (!analysis.Issues.empty())
            {
                const auto& issue = analysis.Issues.front();
                diagnostic += " " + issue.Location + " " + issue.Reason;
            }
            return Invalid();
        }
        const auto activation = std::ranges::find(initial, *id, &input::MappingActivation::Id);
        if ((activation != initial.end()) != analysis.InitialMappingPriority.has_value() ||
            (activation != initial.end() && analysis.InitialMappingPriority != activation->Priority))
        {
            return Invalid();
        }
        const auto path = analysis.Key.substr(1);
        files.emplace(path, found.front());
        result.Manifest.Mappings.push_back({.Id = *id, .Path = path});
    }
    const auto read = [&](std::string_view path) -> pg::Result<std::vector<std::byte>>
    {
        const auto file = files.find(path);
        if (file == files.end())
        {
            return Invalid();
        }
        const auto bytes = asset_tools::ReadAssetInput(*file->second, scene::kMaxSceneSourceBytes);
        if (!bytes)
        {
            return Invalid();
        }
        const auto view = std::as_bytes(std::span{*bytes});
        return std::vector<std::byte>(view.begin(), view.end());
    };
    auto bundle = input::LoadSources(result.Manifest, read, diagnostic);
    if (!bundle)
    {
        return std::unexpected(bundle.error());
    }
    result.Input = std::move(*bundle);
    return {};
}

// 将回执中的任务键绑定到同一版本的源和有效设置，避免无关文件变化阻塞当前闭包。
[[nodiscard]] bool SameInputs(const RegistrySnapshot& snapshot, const RegistrySnapshot& published, ProductId id)
{
    const auto products = snapshot.FindProduct(id);
    const auto previous = published.FindProduct(id);
    if (products.size() != 1 || previous.size() != 1 ||
        products.front().Source->Status != asset_tools::AssetStatus::kValid ||
        previous.front().Source->Status != asset_tools::AssetStatus::kValid ||
        *products.front().Declaration != *previous.front().Declaration ||
        snapshot.AnalysisTarget() != published.AnalysisTarget())
    {
        return false;
    }
    const auto& current = products.front().Source->Analysis;
    const auto& before = previous.front().Source->Analysis;
    const auto sameFile = [&](const asset_tools::FileRecord& a, const asset_tools::FileRecord& b)
    {
        return a.Key == b.Key && a.Root == b.Root && a.Length == b.Length && a.Digest == b.Digest &&
               a.PairedKey == b.PairedKey;
    };
    const auto files = snapshot.FindFile(current.Key);
    const auto oldFiles = published.FindFile(before.Key);
    const auto& size = current.EffectiveSettings.MaxSize;
    const auto& oldSize = before.EffectiveSettings.MaxSize;
    return files.size() == 1 && oldFiles.size() == 1 && sameFile(*files.front(), *oldFiles.front()) &&
           current.Importer == before.Importer && current.Version == before.Version &&
           size.has_value() == oldSize.has_value() && (!size || size->Value == oldSize->Value) &&
           std::ranges::equal(current.AuxiliaryInputs, before.AuxiliaryInputs, sameFile,
                              &asset_tools::AuxiliaryInput::File, &asset_tools::AuxiliaryInput::File) &&
           std::ranges::equal(snapshot.AuthorizedCookReferences(id), published.AuthorizedCookReferences(id));
}
[[nodiscard]] std::string_view KindName(AssetKind kind)
{
    switch (kind)
    {
    case AssetKind::kMesh:
        return "Mesh";
    case AssetKind::kMaterial:
        return "Material";
    case AssetKind::kTexture:
        return "Texture";
    default:
        return {};
    }
}

[[nodiscard]] bool CheckDependencies(std::vector<ProductEdge> pending, const EditorAssetAccess& assets,
                                     const RegistrySnapshot& snapshot,
                                     const asset_tools::AuthorRenderDefaults& defaults, PlayPolicy policy,
                                     PlaySnapshot& result, std::string& diagnostic)
{
    const auto stats = assets.Inspect();
    result.Domain = stats.Domain;
    while (!pending.empty())
    {
        auto [id, kind, soft, external] = std::move(pending.back());
        pending.pop_back();
        const auto& published = assets.Published();
        const auto proof = published.Products.find(id);
        const auto fail = [&](std::string_view cause)
        {
            const auto sources = snapshot.FindSource(id.Asset);
            const auto key = sources.size() == 1 ? sources.front()->Analysis.Key : asset_tools::FormatAssetId(id.Asset);
            diagnostic = std::format("{} {}:{} {}. Check assets and retry Play.", kind, key, id.SubId, cause);
            return false;
        };
        if (external || stats.Domain == 0 || stats.Domain != published.Domain || !published.Snapshot ||
            proof == published.Products.end() || proof->second.InputHash.empty() || proof->second.ContentHash.empty() ||
            !SameInputs(snapshot, *published.Snapshot, id))
        {
            return fail("has no matching build");
        }
        const auto runtime = RuntimeProduct(id);
        const auto state = assets.Check(id, proof->second.InputHash);
        const auto references = snapshot.AuthorizedCookReferences(id);
        if (!state.Accepted || state.Kind != kind || kind.empty() || state.Batch.empty() ||
            state.InputHash != proof->second.InputHash || state.ContentHash != proof->second.ContentHash ||
            KindName(snapshot.FindProduct(id).front().Declaration->Kind) != kind ||
            !snapshot.MatchesCookReferences(id, references) || state.Dependencies.size() != references.size())
        {
            return fail("does not match the accepted version");
        }
        const auto failure = std::ranges::find(stats.Failures, runtime, &asset::LoadReport::Id);
        if (failure != stats.Failures.end())
        {
            const auto color = defaults.Roles.find("baseColor");
            if (defaults.OptionalTextures != published.Defaults.OptionalTextures ||
                defaults.Roles != published.Defaults.Roles || policy != PlayPolicy::kAllowFallback || !soft ||
                kind != "Texture" || !defaults.OptionalTextures.contains(id) || color == defaults.Roles.end() ||
                color->second == id || failure->Stage != asset::LoadStage::kRead ||
                failure->Failure != asset::MakeAssetError(asset::AssetError::kReadFailed))
            {
                return fail("failed to load");
            }
            if (!std::ranges::contains(result.Missing, id))
            {
                result.Missing.push_back(id);
            }
            pending.push_back({.Id = color->second, .Kind = "Texture"});
            continue;
        }
        if (result.Dependencies.contains(id))
        {
            continue;
        }
        const auto holder =
            std::ranges::find_if(stats.Holders, [&](const auto& item) { return !item.Retired && item.Id == runtime; });
        PlayDependency entry{.Source = state};
        if (holder != stats.Holders.end())
        {
            if (holder->State == asset::ResidencyState::kFailed)
            {
                return fail("failed to load");
            }
            entry.Generation = holder->Generation;
            entry.Revision = holder->Revision;
        }
        result.Dependencies.emplace(id, std::move(entry));
        for (const auto& reference : references)
        {
            const auto& edge = reference.Edge;
            const auto* child = std::get_if<ProductId>(&edge.To);
            const auto childKind = KindName(reference.Kind);
            const bool optional = edge.Policy.Load == asset_tools::ReferenceLoad::kSoft;
            if (child == nullptr || edge.Resolution != asset_tools::GraphResolution::kMounted ||
                !std::ranges::contains(state.Dependencies,
                                       ProductEdge{.Id = *child, .Kind = std::string(childKind), .Soft = optional}))
            {
                return fail("has an unresolved dependency");
            }

            pending.push_back({.Id = *child, .Kind = std::string(childKind), .Soft = optional});
        }
    }
    return true;
}
} // namespace

pg::Result<PlaySnapshot> PreparePlay(SceneWorkspace& workspace, scene::AssetId root, const EditorAssetIndex& index,
                                     const EditorAssetAccess& assets, PlayPolicy policy)
{
    std::string message;
    return PreparePlay(workspace, root, index, assets, policy, message);
}

pg::Result<PlaySnapshot> PreparePlay(SceneWorkspace& workspace, scene::AssetId root, const EditorAssetIndex& index,
                                     const EditorAssetAccess& assets, PlayPolicy policy, std::string& diagnostic)
{
    diagnostic.clear();
    const auto* project = index.Author();
    if (project == nullptr || index.Disk().Stale || !project->InputsUnchanged())
    {
        diagnostic = "Project inputs changed. Refresh assets before Play.";
        return Invalid();
    }
    PlaySnapshot result;
    result.Policy = policy;
    result.Project = project->ProjectId();
    result.Root = root;
    result.Revision = workspace.Revision();
    // Play 不能等待下一轮目录通知。保留工作区的内存文档，独立重建当下的源身份和输入映射。
    EditorAssetIndex current;
    if (!current.RefreshAuthor(*project) || !current.Disk().GlobalIssues.empty())
    {
        diagnostic = "Could not verify project asset identities.";
        return Invalid();
    }
    auto composed = ComposeAuthorScene(workspace, root, current);
    if (!composed.Issues.empty() || composed.Recipe.Instances.empty())
    {
        diagnostic = "Resolve scene and prefab errors before Play.";
        return Invalid();
    }
    result.Recipe = std::move(composed.Recipe);
    const auto& snapshot = *current.Disk().Snapshot;
    if (const auto mappings = ReadMappings(*project, snapshot, result, diagnostic); !mappings)
    {
        return std::unexpected(mappings.error());
    }

    auto& roots = result.Roots;
    for (const auto& instance : result.Recipe.Instances)
    {
        for (const auto& node : instance.Nodes)
        {
            for (const auto& component : node.Components)
            {
                for (const auto& field : component.Fields)
                {
                    const auto* key = std::get_if<scene::ResourceKey>(&field.Data);
                    if (key == nullptr)
                    {
                        continue;
                    }
                    if (!key->Product || key->Product->Location != scene::ResourceLocation::kLocal ||
                        assets.Published().Project != project->ProjectId())
                    {
                        diagnostic = "Unverified project or resource reference. Check the preview package.";
                        return Invalid();
                    }
                    roots.push_back({.Id = AuthorProduct(*key->Product), .Kind = key->Product->Kind});
                }
            }
        }
    }
    if (!CheckDependencies(roots, assets, snapshot, project->RenderDefaults(), policy, result, diagnostic))
    {
        return Invalid();
    }
    if (workspace.Revision() != result.Revision || !VerifyPreviewInputs(current))
    {
        diagnostic = "Inputs changed while preparing Play. Retry.";
        return Invalid();
    }
    return result;
}

pg::Status ConfirmPlayFallbacks(const SceneWorkspace& workspace, scene::AssetId root, const EditorAssetIndex& index,
                                const EditorAssetAccess& assets, const PlaySnapshot& started,
                                std::span<const asset::ProductId> replaced, std::string& diagnostic)
{
    const auto* project = index.Author();
    if (started.Policy != PlayPolicy::kAllowFallback || replaced.empty() || workspace.Revision() != started.Revision ||
        project == nullptr || index.Disk().Stale || root != started.Root || project->ProjectId() != started.Project ||
        !project->InputsUnchanged() || assets.Published().Project != started.Project)
    {
        diagnostic = "Play cannot use substitutions for this request.";
        return Invalid();
    }
    // 首次绑定可能跨帧。只有实际发生替代才重查作者策略、当前输入和接纳闭包，不改动已创建的模拟。
    EditorAssetIndex current;
    PlaySnapshot checked;
    if (!current.RefreshAuthor(*project) || !current.Disk().GlobalIssues.empty())
    {
        diagnostic = "Could not refresh Play dependencies.";
        return Invalid();
    }
    if (!CheckDependencies(started.Roots, assets, *current.Disk().Snapshot, project->RenderDefaults(), started.Policy,
                           checked, diagnostic))
    {
        return Invalid();
    }
    const auto verified = [&](const asset::ProductId& id)
    {
        const bool original = std::ranges::contains(started.Missing, id, RuntimeProduct) ||
                              std::ranges::any_of(started.Dependencies,
                                                  [&](const auto& entry) { return RuntimeProduct(entry.first) == id; });
        return original && std::ranges::contains(checked.Missing, id, RuntimeProduct);
    };
    if (checked.Domain != started.Domain || !std::ranges::all_of(replaced, verified) || !VerifyPreviewInputs(current))
    {
        diagnostic = "Could not verify the active texture substitutions. Retry Play.";
        return Invalid();
    }
    return {};
}
} // namespace pg::editor
