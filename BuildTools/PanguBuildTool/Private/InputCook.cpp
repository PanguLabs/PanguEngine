#include "InputCook.h"
#include "CookFiles.h"
#include "InputIndex.h"
#include "InputRecipe.h"
#include "MappingIdentity.h"
#include "PathEncoding.h"
#include "ProjectManifest.h"

#include "MappingCodec.h"
#include <InputManifest.h>
#include <algorithm>
#include <expected>
#include <filesystem>
#include <ios>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::build
{
std::expected<void, std::string> BuildInputIndex(const std::filesystem::path& project,
                                                 const std::filesystem::path& root, const std::filesystem::path& output)
{
    using namespace input::content;
    const auto manifest = project::ReadInputManifest(project);
    if (!manifest)
    {
        return std::unexpected(manifest.error());
    }
    InputIndex index{.Entries = {}, .InitialMappings = manifest->InitialMappings};
    std::vector<std::filesystem::path> inputs{project};
    for (const auto& mapping : manifest->Mappings)
    {
        const auto member = RecipeMember(mapping.Id);
        inputs.push_back(project.parent_path() / "Assets" / std::u8string(mapping.Path.begin(), mapping.Path.end()));
        const auto& file = inputs.emplace_back(root / member);
        const auto bytes = cook::ReadBoundedFile(file, std::numeric_limits<std::streamsize>::max());
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        const auto wire = std::as_bytes(std::span(*bytes));
        if (const auto recipe = DecodeRecipe(mapping.Id, wire); !recipe)
        {
            return std::unexpected(member + ": " + recipe.error().Reason);
        }
        index.Entries.push_back({.Id = mapping.Id, .Path = member, .Digest = RecipeDigest(wire)});
    }
    std::ranges::sort(index.Entries, {}, &InputIndexEntry::Id);
    return cook::PublishFile(output, EncodeInputIndex(index), inputs);
}

std::expected<void, std::string> CookInput(const InputCookRequest& request)
{
    namespace fs = std::filesystem;
    using plugin::PathToUtf8;
    using namespace input::content;
    std::error_code error;
    const auto manifest = fs::absolute(request.Project, error).lexically_normal();
    if (error)
    {
        return std::unexpected(PathToUtf8(request.Project, true) + ": " + error.message());
    }
    const auto inputs = project::ReadInputManifest(manifest);
    if (!inputs)
    {
        return std::unexpected(inputs.error());
    }
    const auto entry = std::ranges::find(inputs->Mappings, request.Id, &input::MappingAsset::Id);
    if (entry == inputs->Mappings.end())
    {
        return std::unexpected(PathToUtf8(manifest, true) + ": undeclared input mapping " +
                               FormatMappingId(request.Id));
    }
    const auto assets = manifest.parent_path() / "Assets";
    const auto assetPath = [&](const input::MappingAsset& asset)
    { return assets / std::u8string(asset.Path.begin(), asset.Path.end()); };
    const auto source = assetPath(*entry);
    const auto root = fs::canonical(assets, error);
    if (error)
    {
        return std::unexpected(PathToUtf8(assets, true) + ": " + error.message());
    }
    const auto physical = fs::canonical(source, error);
    const auto relative = physical.lexically_relative(root);
    if (error || relative.empty() || relative == "." || *relative.begin() == "..")
    {
        return std::unexpected(PathToUtf8(source, true) + ": could not resolve source inside Assets");
    }
    const auto text = cook::ReadBoundedFile(physical, std::numeric_limits<std::streamsize>::max());
    if (!text)
    {
        return std::unexpected(text.error());
    }
    const auto describe = [&](const MappingError& issue)
    {
        return PathToUtf8(source, true) + " (" + FormatMappingId(issue.Id) + "): " + issue.FieldPath + ": " +
               issue.Reason;
    };
    const auto mapping = DecodeSource(request.Id, *text);
    if (!mapping)
    {
        return std::unexpected(describe(mapping.error()));
    }
    const auto recipe = EncodeRecipe(*mapping);
    if (!recipe)
    {
        return std::unexpected(describe(recipe.error()));
    }
    // char 可只读访问字节对象表示，直接借给文件写入以免复制整份 Recipe。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view bytes(reinterpret_cast<const char*>(recipe->data()), recipe->size());
    std::vector<fs::path> registeredSources;
    registeredSources.reserve(inputs->Mappings.size());
    for (const auto& asset : inputs->Mappings)
    {
        registeredSources.push_back(assetPath(asset));
    }
    return cook::PublishRecipe(
        {
            .Manifest = manifest,
            .Output = request.Output,
            .Depfile = request.Depfile,
            .DependencyTarget = {},
            .PublishedRecipe = {},
            .ManifestDependency = request.RegistrationDependency,
        },
        {source, physical}, bytes, registeredSources);
}
} // namespace pg::build
