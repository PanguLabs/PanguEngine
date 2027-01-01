#include "AuthorReferences.h"
#include "EditorAssetIndex.h"
#include "SceneWorkspace.h"
#include <AssetAnalysisJson.h>
#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <AuthorSceneAnalysis.h>
#include <Error.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <SceneContentTypes.h>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::editor
{
namespace
{
using namespace asset_tools;
constexpr auto kIncomplete = std::unexpected(Error{ErrorDomainId::Constant<0x70672e6173696478ULL>(), 2});

[[nodiscard]] pg::Status AddImageUses(std::vector<AuthorUse>& uses, const RegistrySnapshot& disk,
                                      const FileRecord& target)
{
    for (const auto& file : disk.ObservedFiles())
    {
        if (file.Role != FileRole::kExternalSource || !file.Key.ends_with(".gltf"))
        {
            continue;
        }
        const auto bytes = ReadAssetInput(file, scene::kMaxSceneSourceBytes);
        if (!bytes)
        {
            return kIncomplete;
        }
        const auto images = pg::editor::detail::GltfImageInputs(file, *bytes);
        if (!images)
        {
            return kIncomplete;
        }
        for (const auto& input : *images)
        {
            if (input.File.Key == target.Key || input.File.Key == target.PairedKey ||
                input.File.PhysicalIdentity == target.PhysicalIdentity)
            {
                uses.push_back(
                    {.Key = file.Key, .Location = input.Location, .Reason = AuthorUseReason::kAuxiliaryInput});
            }
        }
    }
    return {};
}

void AddReference(std::vector<AuthorUse>& uses, const ReferenceSite& site, bool memory)
{
    auto reason = AuthorUseReason::kReference;
    if (site.ExpectedKind == AssetKind::kImportPreset)
    {
        reason = AuthorUseReason::kImportPreset;
    }
    else if (site.TargetKind == ReferenceTargetKind::kSource)
    {
        reason = AuthorUseReason::kPlacement;
    }
    uses.push_back(
        {.Key = site.Key, .Location = site.Location, .Field = site.Field, .Memory = memory, .Reason = reason});
}

[[nodiscard]] pg::Status AddPolicy(std::vector<AuthorUse>& uses, const AuthorProject& project,
                                   const RegistrySnapshot& disk, const SourceAnalysis& source, const FileRecord& file)
{
    const auto add = [&](std::string location, AuthorUseReason reason)
    { uses.push_back({.Key = "/AssetStage.json", .Location = std::move(location), .Reason = reason}); };
    for (const auto& edge : disk.Referencers(ProductId{.Asset = source.Id}, GraphRelation::kReference))
    {
        if (edge.Kind == GraphEdgeKind::kInitialMapping)
        {
            add(edge.Location.Pointer.substr(std::string_view("/input").size()), AuthorUseReason::kInitialMapping);
        }
    }
    const auto selection = project.Selection();
    for (const auto [i, root] : std::views::enumerate(selection.Roots))
    {
        if (root.Asset == source.Id)
        {
            add("/cook/roots/" + std::to_string(i), AuthorUseReason::kCookRule);
        }
    }
    for (auto& location : project.DefaultLocations(source.Id))
    {
        add(std::move(location), AuthorUseReason::kDefaultResource);
    }
    const auto rules = MatchingCookRules(selection, file, source);
    if (!rules)
    {
        return kIncomplete;
    }
    for (const auto& location : *rules)
    {
        add(location, AuthorUseReason::kCookRule);
    }
    return {};
}
} // namespace

pg::Result<std::vector<asset_tools::AuxiliaryInput>> detail::GltfImageInputs(const asset_tools::FileRecord& file,
                                                                             std::string_view bytes)
{
    namespace analysis = asset_tools::detail;
    asset_tools::SourceAnalysis report{};
    const auto root = analysis::ReadAnalysisJson(report, file.Key, bytes);
    if (!root || !root->is_object())
    {
        return kIncomplete;
    }
    std::set<const analysis::Json*> known;
    const auto& buffers = analysis::Member(*root, "buffers");
    if (buffers.is_array())
    {
        for (const auto& buffer : buffers)
        {
            known.insert(&buffer);
        }
    }
    std::vector<asset_tools::AuxiliaryInput> inputs;
    if (root->contains("images"))
    {
        const auto& images = root->at("images");
        if (!images.is_array())
        {
            return kIncomplete;
        }
        for (std::size_t index = 0; index < images.size(); ++index)
        {
            const auto& image = images.at(index);
            known.insert(&image);
            if (!image.contains("uri") && analysis::UnsignedInteger(analysis::Member(image, "bufferView")))
            {
                continue;
            }
            const auto* uri = analysis::Member(image, "uri").get_ptr<const std::string*>();
            if (uri == nullptr)
            {
                return kIncomplete;
            }
            if (uri->starts_with("data:"))
            {
                continue;
            }
            const auto decoded = asset::DecodeGltfExternalUri(*uri);
            if (!decoded || decoded->empty() || !asset::detail::IsValidUtf8(*decoded) ||
                decoded->find_first_of(":;#?\r\n") != std::string::npos)
            {
                return kIncomplete;
            }
            const std::filesystem::path relative(std::u8string(decoded->begin(), decoded->end()));
            if (relative.has_root_path())
            {
                return kIncomplete;
            }
            auto dependency = ReadAssetInput(file, file.OriginalPath.parent_path() / relative);
            if (!dependency)
            {
                return kIncomplete;
            }
            inputs.push_back({.File = std::move(*dependency), .Location = "/images/" + std::to_string(index) + "/uri"});
        }
    }

    // 扩展中的外部 URI 未必与图像共用解析语义，不能据此断言反查完整。
    std::vector<const analysis::Json*> pending{&*root};
    while (!pending.empty())
    {
        const auto* node = pending.back();
        pending.pop_back();
        if (node->contains("uri") && !known.contains(node))
        {
            const auto* uri = node->at("uri").get_ptr<const std::string*>();
            if (uri == nullptr || !uri->starts_with("data:"))
            {
                return kIncomplete;
            }
        }
        for (const auto& child : *node)
        {
            if (child.is_structured())
            {
                pending.push_back(&child);
            }
        }
    }
    return inputs;
}

pg::Result<std::vector<AuthorUse>> FindAuthorUses(const EditorAssetIndex& index, const SceneWorkspace& workspace,
                                                  scene::AssetId id)
{
    const auto* project = index.Author();
    const auto& refresh = index.Disk();
    if (project == nullptr || !refresh.CanCheckDeletion() || !refresh.Snapshot->ReferencesChecked() ||
        project->RequiresExternalValidation() || !id.IsValid() ||
        (workspace.AuthorProjectId.IsValid() && project->ProjectId() != workspace.AuthorProjectId))
    {
        return kIncomplete;
    }
    const auto& disk = *refresh.Snapshot;
    const auto matches = disk.FindSource(id);
    if (matches.size() != 1)
    {
        return kIncomplete;
    }
    const auto& source = matches.front()->Analysis;
    const auto files = disk.FindFile(source.Key);
    if (files.size() != 1)
    {
        return kIncomplete;
    }
    std::vector<AuthorUse> uses;
    for (const auto& ref : disk.FindSourceReferencers(id))
    {
        AddReference(uses, *ref.Site, false);
    }
    for (const auto& product : source.Products)
    {
        for (const auto& ref : disk.FindProductReferencers(product.Id))
        {
            AddReference(uses, *ref.Site, false);
        }
    }
    for (const auto& input : disk.FindFileUsers(source.Key))
    {
        uses.push_back({
            .Key = input.Source->Analysis.Key,
            .Location = input.Input->Location,
            .Reason = AuthorUseReason::kAuxiliaryInput,
        });
    }
    if (!AddPolicy(uses, *project, disk, source, *files.front()) || !AddImageUses(uses, disk, *files.front()))
    {
        return kIncomplete;
    }

    // 保留原始引用位置，包括被覆盖的 Prefab 字段。不能用合成后生效的边替代。
    for (const auto& [asset, entry] : workspace.Documents)
    {
        if (!entry.Current)
        {
            continue;
        }
        const auto owners = disk.FindSource(asset);
        if (owners.size() != 1)
        {
            return kIncomplete;
        }
        const auto& key = owners.front()->Analysis.Key;
        const auto origins = disk.FindFile(key);
        if (origins.size() != 1 || origins.front()->Root / origins.front()->OriginalPath != entry.Path ||
            !entry.Version || entry.Version->File != origins.front()->PhysicalIdentity ||
            entry.Version->Digest != origins.front()->Digest)
        {
            return kIncomplete;
        }
        const auto analysis = AnalyzeAuthorScene(*entry.Current, key, project->Scan().Analysis);
        if (!analysis)
        {
            return kIncomplete;
        }
        for (const auto& ref : analysis->References)
        {
            if (ref.Target.Asset == id)
            {
                AddReference(uses, ref, true);
            }
        }
    }
    return uses;
}
} // namespace pg::editor
