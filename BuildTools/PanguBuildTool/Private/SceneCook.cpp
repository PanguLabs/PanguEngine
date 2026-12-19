#include "SceneCook.h"
#include "CookFiles.h"

#include "PathEncoding.h"
#include "PrefabComposition.h"
#include "ProjectManifest.h"
#include "SceneDocumentCodec.h"
#include "SceneIssueFormat.h"
#include "SceneRecipeCodec.h"

#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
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
using plugin::PathToUtf8;
using namespace pg::scene;

[[nodiscard]] std::unexpected<std::string> Failure(const fs::path& path, std::string_view reason)
{
    return std::unexpected(PathToUtf8(path, true) + ": " + std::string(reason));
}

class SceneFiles final : public ContentSource
{
public:
    SceneFiles(fs::path root, const std::vector<project::SceneAssetEntry>& entries)
        : Root(std::move(root))
    {
        for (const auto& entry : entries)
        {
            Entries.emplace(entry.Id, &entry);
        }
    }

    [[nodiscard]] fs::path Path(std::string_view key) const { return Root / std::u8string(key.begin(), key.end()); }

    [[nodiscard]] std::string_view Key(AssetId id) const
    {
        const auto found = Entries.find(id);
        return found == Entries.end() ? std::string_view{} : std::string_view{found->second->Key};
    }

    std::expected<SceneDocument, ContentIssue> Read(AssetId id) override
    {
        ContentIssue issue{};
        issue.SourceAsset = id;
        const auto found = Entries.find(id);
        if (found == Entries.end())
        {
            issue.Reason = ContentIssueReason::kMissingAsset;
            return std::unexpected(std::move(issue));
        }
        const auto& entry = *found->second;
        auto bytes = ReadInput(Path(entry.Key));
        if (!bytes)
        {
            issue.Reason = ContentIssueReason::kMissingAsset;
            issue.Path = std::move(bytes).error();
            return std::unexpected(std::move(issue));
        }
        auto document = scene::detail::DecodeSceneDocument(*bytes);
        if (document && document->Kind != entry.Kind)
        {
            issue.Reason = ContentIssueReason::kInvalidKind;
            issue.Document = id;
            issue.Path = "/kind";
            return std::unexpected(std::move(issue));
        }
        return document;
    }

    [[nodiscard]] std::expected<std::string, std::string> ReadInput(const fs::path& path)
    {
        std::error_code error;
        const auto contentRoot = fs::canonical(Root, error);
        if (error)
        {
            return Failure(Root, "could not resolve Assets");
        }
        const auto physical = fs::canonical(path, error);
        const auto relative = physical.lexically_relative(contentRoot);
        if (error || relative.empty() || relative == "." || *relative.begin() == "..")
        {
            return Failure(path, "could not resolve input inside Assets");
        }
        auto bytes = cook::ReadBoundedFile(physical, kMaxSceneSourceBytes);
        if (bytes)
        {
            // 保留逻辑路径，并记录链接实际读取的目标。
            Dependencies.insert(path);
            Dependencies.insert(physical);
        }
        return bytes;
    }

    [[nodiscard]] const std::set<fs::path>& Inputs() const noexcept { return Dependencies; }

private:
    fs::path Root;
    std::map<AssetId, const project::SceneAssetEntry*> Entries;
    std::set<fs::path> Dependencies;
};

[[nodiscard]] std::string DescribeIssue(const ContentIssue& issue, const SceneFiles& files)
{
    return scene::detail::FormatIssue(issue, files.Key(issue.Document), files.Key(issue.SourceAsset));
}

[[nodiscard]] std::expected<FieldSchema, std::string> ReadSchema(SceneFiles& files,
                                                                 const std::optional<std::string>& key)
{
    if (!key)
    {
        return BuiltinSceneSchema();
    }
    const auto path = files.Path(*key);
    const auto bytes = files.ReadInput(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    auto schema = scene::detail::DecodeSceneSchema(*bytes);
    if (!schema)
    {
        return Failure(path, DescribeIssue(schema.error(), files));
    }
    return std::move(*schema);
}

} // namespace

std::expected<void, std::string> CookScene(const SceneCookRequest& request)
{
    const auto manifest = project::ReadSceneAssetManifest(request.Project);
    if (!manifest)
    {
        return std::unexpected(manifest.error());
    }
    const auto main = std::ranges::find(manifest->Assets, request.Scene, &project::SceneAssetEntry::Key);
    if (main == manifest->Assets.end() || main->Kind != DocumentKind::kScene)
    {
        return Failure(manifest->Path, "scene must be declared in assets.scenes: " + request.Scene);
    }
    SceneFiles files(manifest->Path.parent_path() / "Assets", manifest->Assets);
    const auto schema = ReadSchema(files, manifest->Schema);
    if (!schema)
    {
        return std::unexpected(schema.error());
    }
    const auto composed = scene::detail::ComposePrefab(main->Id, files, *schema);
    if (!composed.Issues.empty())
    {
        std::string diagnostics;
        for (const auto& issue : composed.Issues)
        {
            if (!diagnostics.empty())
            {
                diagnostics += '\n';
            }
            diagnostics += DescribeIssue(issue, files);
        }
        return std::unexpected(std::move(diagnostics));
    }
    const auto encoded = scene::detail::EncodeSceneRecipe(composed.Recipe);
    if (!encoded)
    {
        return Failure(files.Path(main->Key), DescribeIssue(encoded.error(), files));
    }
    return cook::PublishRecipe(
        {
            .Manifest = manifest->Path,
            .Output = request.Output,
            .Depfile = request.Depfile,
            .DependencyTarget = request.DependencyTarget,
            .PublishedRecipe = request.PublishedRecipe,
        },
        files.Inputs(), *encoded);
}

bool HasValidSceneRecipe(const fs::path& candidate)
{
    const auto bytes = cook::ReadBoundedFile(candidate, kMaxSceneRecipeBytes);
    return bytes && scene::detail::DecodeSceneRecipe(*bytes).has_value();
}
} // namespace pg::build
