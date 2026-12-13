#include <SceneContent.h>

#include "Content/PrefabComposition.h"
#include "Content/SceneContentIdentity.h"
#include "Content/SceneDocumentCodec.h"
#include "Content/SceneIssueFormat.h"
#include "Content/SceneRecipeCodec.h"

#include <SceneContentTypes.h>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

namespace pg::scene
{
std::optional<AssetId> ParseAssetId(std::string_view text)
{
    AssetId id;
    return detail::ParseSceneId(text, id) ? std::optional{id} : std::nullopt;
}

std::expected<FieldSchema, ContentIssue> DecodeProjectSceneSchema(std::string_view bytes)
{
    return detail::DecodeSceneSchema(bytes);
}

std::expected<SceneDocument, ContentIssue> DecodeDocument(std::string_view bytes)
{
    return detail::DecodeSceneDocument(bytes);
}

std::expected<std::string, ContentIssue> EncodeDocument(const SceneDocument& document)
{
    return detail::EncodeSceneDocument(document);
}

Composition Compose(AssetId root, ContentSource& source, const FieldSchema& schema)
{
    return detail::ComposePrefab(root, source, schema);
}

std::expected<std::string, ContentIssue> EncodeRecipe(const SceneRecipe& recipe)
{
    return detail::EncodeSceneRecipe(recipe);
}

std::expected<SceneRecipe, ContentIssue> DecodeRecipe(std::string_view bytes)
{
    return detail::DecodeSceneRecipe(bytes);
}

std::string FormatContentIssue(const ContentIssue& issue, std::string_view documentPath, std::string_view sourcePath)
{
    return detail::FormatIssue(issue, documentPath, sourcePath);
}
} // namespace pg::scene
