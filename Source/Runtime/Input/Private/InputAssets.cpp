#include "Content/InputIndex.h"
#include "Content/InputRecipe.h"
#include "Content/MappingCodec.h"
#include "Content/MappingIdentity.h"
#include "Error.h"
#include "InputManifest.h"
#include "InputMapping.h"
#include "Result.h"
#include <AssetSource.h>
#include <InputAssets.h>
#include <MappingAsset.h>

#include <PortableAssetPath.h>
#include <algorithm>
#include <cstddef>
#include <expected>
#include <format>
#include <map>
#include <set>
#include <span>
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

[[nodiscard]] Result<MappingBundle> DecodeCookedMappings(std::span<const MappingId> selected,
                                                         std::span<const MappingActivation> initial,
                                                         const ReadAsset& read, std::string& diagnostic,
                                                         std::span<const MappingAsset> legacy = {})
{
    if (selected.empty())
    {
        return MappingBundle{};
    }
    auto bytes = Read(read, kIndexPath, diagnostic);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    auto members = ValidateCookedIndex(*bytes, selected, initial, diagnostic);
    if (!members)
    {
        if (!legacy.empty())
        {
            diagnostic += " (project manifest)";
        }
        return std::unexpected(members.error());
    }
    MappingBundle bundle{.Mappings = {}, .InitialMappings = {initial.begin(), initial.end()}};
    bundle.Mappings.reserve(selected.size());
    for (const auto& entry : *members)
    {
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
} // namespace

Result<CookedMappingIndex> ParseCookedIndex(asset::ByteView index, std::string& diagnostic)
{
    diagnostic.clear();
    constexpr std::size_t kMaxIndexBytes = std::size_t{64} * 1024U * 1024U;
    if (index.empty() || index.size() > kMaxIndexBytes)
    {
        return Fail(diagnostic, "Input/index.json: 索引为空或长度超限");
    }
    auto decoded = content::DecodeInputIndex(content::AsChars(index));
    if (!decoded)
    {
        return Fail(diagnostic, std::format("{}: {}. 请重新 Cook", kIndexPath, decoded.error()));
    }
    if (decoded->Entries.empty())
    {
        return Fail(diagnostic, "Input/index.json: 索引没有映射");
    }
    CookedMappingIndex result;
    result.InitialMappings = std::move(decoded->InitialMappings);
    result.Members.reserve(decoded->Entries.size());
    for (auto& entry : decoded->Entries)
    {
        result.Members.push_back({.Id = entry.Id, .Path = std::move(entry.Path), .Digest = entry.Digest});
    }
    return result;
}

Result<std::vector<MappingMember>> SelectCookedMappings(const CookedMappingIndex& index,
                                                        std::span<const MappingId> selected,
                                                        std::span<const MappingActivation> initial,
                                                        std::string& diagnostic)
{
    diagnostic.clear();
    const auto same = [](const MappingActivation& a, const MappingActivation& b)
    { return a.Id == b.Id && a.Priority == b.Priority; };
    if (index.Members.size() != selected.size() || !std::ranges::equal(index.InitialMappings, initial, same))
    {
        return Fail(diagnostic, "Input/index.json: registrations or initial mappings differ from Stage startup");
    }
    std::map<MappingId, const MappingMember*> entries;
    for (const auto& member : index.Members)
    {
        entries.emplace(member.Id, &member);
    }
    std::vector<MappingMember> result;
    result.reserve(selected.size());
    for (const auto id : selected)
    {
        const auto member = entries.extract(id);
        if (id == MappingId{} || member.empty())
        {
            return Fail(diagnostic, "Input/index.json: missing or duplicate ID " + content::FormatMappingId(id));
        }
        result.push_back(*member.mapped());
    }
    return result;
}

Result<std::vector<MappingMember>> ValidateCookedIndex(asset::ByteView index, std::span<const MappingId> selected,
                                                       std::span<const MappingActivation> initial,
                                                       std::string& diagnostic)
{
    if (selected.empty() && initial.empty() && index.empty())
    {
        diagnostic.clear();
        return std::vector<MappingMember>{};
    }
    auto parsed = ParseCookedIndex(index, diagnostic);
    if (!parsed)
    {
        return std::unexpected(parsed.error());
    }
    return SelectCookedMappings(*parsed, selected, initial, diagnostic);
}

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
    std::vector<MappingId> selected;
    selected.reserve(manifest.Mappings.size());
    for (const auto& asset : manifest.Mappings)
    {
        selected.push_back(asset.Id);
    }
    return DecodeCookedMappings(selected, manifest.InitialMappings, read, diagnostic, manifest.Mappings);
}

Result<MappingBundle> LoadCookedMappings(std::span<const MappingId> selected,
                                         std::span<const MappingActivation> initial, const ReadAsset& read,
                                         std::string& diagnostic)
{
    diagnostic.clear();
    std::set<MappingId> available;
    for (const auto id : selected)
    {
        if (id == MappingId{} || !available.insert(id).second)
        {
            return Fail(diagnostic, "Invalid or duplicate input mapping: " + content::FormatMappingId(id));
        }
    }
    for (const auto& activation : initial)
    {
        if (available.erase(activation.Id) == 0)
        {
            return Fail(diagnostic,
                        "Invalid or duplicate initial input mapping: " + content::FormatMappingId(activation.Id));
        }
    }
    return DecodeCookedMappings(selected, initial, read, diagnostic);
}

} // namespace pg::input
