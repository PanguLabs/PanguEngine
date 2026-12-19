#include "Content/InputIndex.h"
#include "Content/InputRecipe.h"
#include "Content/MappingCodec.h"
#include "Content/MappingIdentity.h"
#include "Error.h"
#include "InputManifest.h"
#include "InputMapping.h"
#include "Result.h"
#include <InputAssets.h>

#include <PortableAssetPath.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::input
{
namespace
{
constexpr Error kAssetError{ErrorDomainId::Constant<0x70672e696e707574ULL>(), 2};
constexpr std::string_view kIndexPath = "Input/index.json";

std::unexpected<Error> Fail(std::string& diagnostic, std::string message)
{
    diagnostic = std::move(message);
    return std::unexpected(kAssetError);
}

Status ValidateManifest(const InputManifest& manifest, std::string& diagnostic)
{
    std::set<MappingId> ids;
    std::set<std::string> paths;
    for (const auto& asset : manifest.Mappings)
    {
        const auto path = asset::NormalizeAssetPath(asset.Path, ".input.json");
        if (!path || path->generic_u8string() != std::u8string(asset.Path.begin(), asset.Path.end()))
        {
            return Fail(diagnostic, "Invalid relative input source path: " + asset.Path);
        }
        if (asset.Id == MappingId{} || !ids.insert(asset.Id).second ||
            !paths.insert(asset::detail::FoldName(asset.Path)).second)
        {
            return Fail(diagnostic, "Invalid or duplicate input mapping registration: " + asset.Path);
        }
    }
    for (const auto& initial : manifest.InitialMappings)
    {
        if (ids.erase(initial.Id) == 0)
        {
            return Fail(diagnostic,
                        "Invalid or duplicate initial input mapping: " + content::FormatMappingId(initial.Id));
        }
    }
    return {};
}

Result<std::vector<std::byte>> Read(const ReadAsset& read, std::string_view path, std::string& diagnostic)
{
    if (!read)
    {
        return Fail(diagnostic, std::format("{}: missing asset reader", path));
    }
    auto bytes = read(path);
    if (!bytes)
    {
        diagnostic = std::format("{}: asset read failed (domain {}, code {})", path, bytes.error().Domain().Value(),
                                 bytes.error().Code());
    }
    return bytes;
}

std::unexpected<Error> DecodeFailure(std::string& diagnostic, std::string_view path, const content::MappingError& issue)
{
    return Fail(diagnostic, std::format("{} ({}), {}: {}", path, content::FormatMappingId(issue.Id), issue.FieldPath,
                                        issue.Reason));
}
} // namespace

Result<MappingBundle> LoadSources(const InputManifest& manifest, const ReadAsset& read, std::string& diagnostic)
{
    diagnostic.clear();
    if (auto valid = ValidateManifest(manifest, diagnostic); !valid)
    {
        return std::unexpected(valid.error());
    }
    MappingBundle bundle{.Mappings = {}, .InitialMappings = manifest.InitialMappings};
    for (const auto& asset : manifest.Mappings)
    {
        auto bytes = Read(read, asset.Path, diagnostic);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        auto mapping = content::DecodeSource(asset.Id, content::AsChars(*bytes));
        if (!mapping)
        {
            return DecodeFailure(diagnostic, asset.Path, mapping.error());
        }
        bundle.Mappings.push_back(std::move(*mapping));
    }
    return bundle;
}

Result<MappingBundle> LoadRecipes(const InputManifest& manifest, const ReadAsset& read, std::string& diagnostic)
{
    diagnostic.clear();
    if (auto valid = ValidateManifest(manifest, diagnostic); !valid)
    {
        return std::unexpected(valid.error());
    }
    if (manifest.Mappings.empty())
    {
        return MappingBundle{};
    }
    auto bytes = Read(read, kIndexPath, diagnostic);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    auto index = content::DecodeInputIndex(content::AsChars(*bytes));
    if (!index)
    {
        return Fail(diagnostic, std::format("{}: {}. 请重新 Cook", kIndexPath, index.error()));
    }
    const auto same = [](const MappingActivation& a, const MappingActivation& b)
    { return a.Id == b.Id && a.Priority == b.Priority; };
    if (index->Entries.size() != manifest.Mappings.size() ||
        !std::ranges::equal(index->InitialMappings, manifest.InitialMappings, same))
    {
        return Fail(diagnostic, "Input/index.json: registrations or initial mappings differ from project manifest");
    }
    std::map<MappingId, const content::InputIndexEntry*> members;
    for (const auto& entry : index->Entries)
    {
        members.emplace(entry.Id, &entry);
    }
    for (const auto& asset : manifest.Mappings)
    {
        if (!members.contains(asset.Id))
        {
            return Fail(diagnostic, "Input/index.json: missing ID for " + asset.Path);
        }
    }
    MappingBundle bundle{.Mappings = {}, .InitialMappings = manifest.InitialMappings};
    for (const auto& asset : manifest.Mappings)
    {
        const auto& entry = *members.at(asset.Id);
        auto member = Read(read, entry.Path, diagnostic);
        if (!member)
        {
            return std::unexpected(member.error());
        }
        if (content::RecipeDigest(*member) != entry.Digest)
        {
            return Fail(diagnostic, entry.Path + ": recipe digest mismatch");
        }
        auto mapping = content::DecodeRecipe(entry.Id, *member);
        if (!mapping)
        {
            return DecodeFailure(diagnostic, entry.Path, mapping.error());
        }
        bundle.Mappings.push_back(std::move(*mapping));
    }
    return bundle;
}
} // namespace pg::input
