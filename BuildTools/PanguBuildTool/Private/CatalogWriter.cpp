#include "CatalogWriter.h"

#include "BuiltinBuilder.h"
#include "BuiltinCook.h"
#include "CookCandidate.h"

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <Deployment/Catalog.h>
#include <Deployment/MemberPath.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <expected>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using namespace deployment;
using Json = nlohmann::ordered_json;

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string_view member, std::string_view reason)
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Key = std::string{member},
        .Reason = std::string{reason},
    });
}

[[nodiscard]] std::unexpected<ddc::Error> Fail(const DeploymentError& error)
{
    return Fail(error.Member, "目录字段无效或超限：" + error.Field);
}

[[nodiscard]] std::string OwnerName(const CookOwner& owner)
{
    switch (owner.Domain)
    {
    case AssetDomain::kEngine:
        return "Engine";
    case AssetDomain::kProject:
        return "Project";
    case AssetDomain::kEnginePlugin:
        return "EnginePlugin/" + owner.Id;
    case AssetDomain::kProjectPlugin:
        return "ProjectPlugin/" + owner.Id;
    }
    return {};
}

[[nodiscard]] std::string_view KindName(AssetKind kind)
{
    switch (kind)
    {
    case AssetKind::kScene:
        return "Scene";
    case AssetKind::kInputMapping:
        return "InputMapping";
    case AssetKind::kMaterial:
        return "Material";
    case AssetKind::kMesh:
        return "Mesh";
    case AssetKind::kTexture:
        return "Texture";
    case AssetKind::kUnknown:
    case AssetKind::kPrefab:
    case AssetKind::kImportPreset:
        return {};
    }
    return {};
}

[[nodiscard]] ProductKey KeyOf(ProductId id) { return {.Asset = FormatAssetId(id.Asset), .SubId = id.SubId}; }

[[nodiscard]] ddc::Result<CatalogDependency> MakeDependency(const PlannedReference& reference)
{
    const auto* target = std::get_if<ProductId>(&reference.Edge.To);
    if (target == nullptr || reference.Edge.Policy.Scope != ReferenceScope::kRuntime)
    {
        return Fail(reference.Edge.Location.Key, "目录依赖必须指向 Runtime 产品");
    }
    const auto& policy = reference.Edge.Policy;
    CatalogDependency dependency{
        .Id = KeyOf(*target),
        .Kind = std::string{KindName(reference.Kind)},
        .Load = policy.Load == ReferenceLoad::kHard ? "Hard" : "Soft",
        .Location = policy.Location == ReferenceLocation::kLocal ? "Local" : "External",
        .Scope = "Runtime",
    };
    if (reference.Provider)
    {
        dependency.Provider = reference.Provider->Id;
    }
    return dependency;
}

[[nodiscard]] ddc::Result<CatalogProduct> MakeProduct(const PlannedProduct& planned, const BoundProduct& product,
                                                      const std::set<std::string_view>& exportedTags)
{
    const auto& source = planned.Source->Analysis;
    CatalogProduct result{
        .Id = KeyOf(product.Id),
        .Kind = std::string{KindName(product.Kind)},
        .Encoding = product.Format,
        .EncodingVersion = product.Version,
        .Member = product.Member,
    };
    if (product.Id.SubId == 0)
    {
        result.Key = source.Key;
    }
    const auto limit = CheckDeploymentBound(DeploymentBound::kRecords, product.References.size(), "dependencies");
    if (!limit)
    {
        return Fail(limit.error());
    }
    std::vector<const PlannedReference*> references;
    references.reserve(product.References.size());
    for (const auto& reference : product.References)
    {
        references.push_back(&reference);
    }
    std::ranges::stable_sort(references, {},
                             [](const auto* reference) -> const GraphLocation& { return reference->Edge.Location; });
    for (const auto* reference : references)
    {
        auto dependency = MakeDependency(*reference);
        if (!dependency)
        {
            return std::unexpected(dependency.error());
        }
        result.Dependencies.push_back(std::move(*dependency));
    }
    for (const auto& tag : source.Tags)
    {
        if (exportedTags.contains(tag))
        {
            result.Tags.push_back(tag);
        }
    }
    std::ranges::sort(result.Tags);
    const auto duplicates = std::ranges::unique(result.Tags);
    result.Tags.erase(duplicates.begin(), duplicates.end());
    return result;
}

struct ProductInputs
{
    const PlannedProduct* Planned{};
    const BoundProduct* Bound{};
};

[[nodiscard]] ddc::Result<std::map<ProductId, ProductInputs>> IndexProducts(const StageView& view)
{
    if (!view.Plan.Snapshot || view.Products.size() != view.Plan.Products.size())
    {
        return Fail({}, "目录产品集合与 Cook 计划不一致");
    }
    std::map<ProductId, ProductInputs> result;
    for (const auto& planned : view.Plan.Products)
    {
        if (planned.Source == nullptr || !result.emplace(planned.Id, ProductInputs{.Planned = &planned}).second)
        {
            return Fail({}, "Cook 计划有重复产品或缺少来源");
        }
    }
    for (const auto& bound : view.Products)
    {
        const auto found = result.find(bound.Id);
        if (found == result.end() || found->second.Bound != nullptr || bound.Snapshot != view.Plan.Snapshot)
        {
            return Fail(bound.Member, "目录产品重复或来自其他 Cook 计划");
        }
        const auto& planned = *found->second.Planned;
        if (bound.Kind != planned.Kind || bound.Owner != planned.Owner || bound.References != planned.References ||
            bound.Purpose != "main")
        {
            return Fail(bound.Member, "目录产品归属、种类或生效依赖与 Cook 计划不一致");
        }
        found->second.Bound = &bound;
    }
    return result;
}

[[nodiscard]] ddc::Result<Catalog> MakeOwnerCatalog(const StageView& view, const Identity& identity,
                                                    const CookOwner& owner, std::span<const CandidateMember> members,
                                                    const std::set<std::string_view>& tags,
                                                    std::map<ProductId, ProductInputs>& products)
{
    std::vector<std::string_view> names;
    for (const auto& member : members)
    {
        names.push_back(member.Path);
    }
    if (const auto paths = ValidateMemberPaths(names); !paths)
    {
        return Fail(paths.error());
    }
    Catalog catalog{.Identity = identity, .Owner = OwnerName(owner)};
    for (const auto& member : members)
    {
        if (member.Purpose == "raw" && !member.Id && member.Path != kInputIndexName)
        {
            continue;
        }
        if (member.Id)
        {
            const auto match = products.find(*member.Id);
            if (match == products.end())
            {
                return Fail(member.Path, "候选成员缺少与其匹配的目录产品");
            }
            const auto& [planned, bound] = match->second;
            if (member.Purpose != bound->Purpose || member.Path != bound->Member || member.Length != bound->Length ||
                member.Hash != bound->Hash || owner != bound->Owner)
            {
                return Fail(member.Path, "候选成员与已绑定产品不一致");
            }
            auto product = MakeProduct(*planned, *bound, tags);
            if (!product)
            {
                return std::unexpected(product.error());
            }
            catalog.Products.push_back(std::move(*product));
            products.erase(match);
        }
        else if (member.Purpose != "input-index" || member.Path != kInputIndexName || view.Plan.ProjectOwner != owner)
        {
            return Fail(member.Path, "未知或错域的包级成员");
        }
        catalog.Members.push_back({.Name = member.Path, .Size = member.Length, .Sha256 = member.Hash.ToHex()});
    }

    std::ranges::sort(catalog.Products, {}, &CatalogProduct::Id);
    std::ranges::sort(catalog.Members, {}, &CatalogMember::Name);
    if (auto valid = ValidateCatalog(catalog, identity); !valid)
    {
        return Fail(valid.error());
    }
    return catalog;
}

class CatalogJson
{
public:
    [[nodiscard]] bool Add(std::string_view text)
    {
        if (!CheckDeploymentBound(DeploymentBound::kBytes, Data.size() + text.size(), "catalog"))
        {
            return false;
        }
        Data.append(text);
        return true;
    }

    [[nodiscard]] bool OpenObject(const Json& prefix)
    {
        auto text = prefix.dump();
        text.pop_back();
        return Add(text);
    }

    template <std::ranges::input_range Rows, class Write>
    [[nodiscard]] bool WriteArray(std::string_view field, const Rows& rows, const Write& write)
    {
        if (!Add(",\"") || !Add(field) || !Add("\":["))
        {
            return false;
        }
        bool first = true;
        for (const auto& row : rows)
        {
            if ((!first && !Add(",")) || !write(row))
            {
                return false;
            }
            first = false;
        }
        return Add("]");
    }

    [[nodiscard]] bool WriteDependency(const CatalogDependency& dependency)
    {
        Json row{
            {"asset", dependency.Id.Asset}, {"subId", dependency.Id.SubId},    {"kind", dependency.Kind},
            {"load", dependency.Load},      {"location", dependency.Location}, {"scope", dependency.Scope},
        };
        if (dependency.Provider)
        {
            row.emplace("provider", *dependency.Provider);
        }
        return Add(row.dump());
    }

    [[nodiscard]] bool WriteProduct(const CatalogProduct& product)
    {
        Json row{
            {"asset", product.Id.Asset},
            {"subId", product.Id.SubId},
            {"kind", product.Kind},
            {"encoding", product.Encoding},
            {"encodingVersion", product.EncodingVersion},
            {"member", product.Member},
        };
        if (product.Key)
        {
            row.emplace("key", *product.Key);
        }
        return OpenObject(row) &&
               WriteArray("dependencies", product.Dependencies,
                          [&](const auto& dependency) { return WriteDependency(dependency); }) &&
               (product.Tags.empty() ||
                WriteArray("tags", product.Tags, [&](const auto& tag) { return Add(Json(tag).dump()); })) &&
               Add("}");
    }

    [[nodiscard]] bool WriteMember(const CatalogMember& member)
    {
        const Json row{
            {"name", member.Name},
            {"size", member.Size},
            {"sha256", member.Sha256},
            {"storage", member.Storage},
        };
        return Add(row.dump());
    }

    [[nodiscard]] ddc::Bytes Bytes() const
    {
        const auto bytes = std::as_bytes(std::span{Data});
        return {bytes.begin(), bytes.end()};
    }

private:
    std::string Data;
};
} // namespace

ddc::Result<std::vector<Catalog>> MakeCatalogs(const StageView& view, const Identity& identity,
                                               std::span<const std::string> exportedTags)
{
    auto products = IndexProducts(view);
    if (!products)
    {
        return std::unexpected(products.error());
    }
    const std::set<std::string_view> tags(exportedTags.begin(), exportedTags.end());
    std::set<std::string> owners;
    std::vector<Catalog> catalogs;
    for (const auto& [owner, members] : view.Candidate.Members())
    {
        auto catalog = MakeOwnerCatalog(view, identity, owner, members, tags, *products);
        if (!catalog)
        {
            return std::unexpected(catalog.error());
        }
        if (!owners.insert(catalog->Owner).second)
        {
            return Fail(catalog->Owner, "目录 Owner 重复");
        }
        catalogs.push_back(std::move(*catalog));
    }
    if (!products->empty())
    {
        return Fail({}, "候选缺少已绑定产品的目录成员");
    }
    if (!owners.contains("Project"))
    {
        const CookOwner project = view.Plan.ProjectOwner.value_or(CookOwner{.Domain = AssetDomain::kProject});
        auto catalog = MakeOwnerCatalog(view, identity, project, {}, tags, *products);
        if (!catalog)
        {
            return std::unexpected(catalog.error());
        }
        catalogs.push_back(std::move(*catalog));
    }
    std::ranges::sort(catalogs, {}, &Catalog::Owner);
    return catalogs;
}

ddc::Result<ddc::Bytes> EncodeCatalog(const Catalog& catalog)
{
    if (auto valid = ValidateCatalog(catalog, catalog.Identity); !valid)
    {
        return Fail(valid.error());
    }
    const Json root{
        {"version", kCatalogVersion},
        {"projectId", catalog.Identity.ProjectId},
        {"owner", catalog.Owner},
        {"target", catalog.Identity.Target},
    };
    CatalogJson writer;
    if (!writer.OpenObject(root) ||
        !writer.WriteArray("products", catalog.Products,
                           [&](const auto& product) { return writer.WriteProduct(product); }) ||
        !writer.WriteArray("members", catalog.Members,
                           [&](const auto& member) { return writer.WriteMember(member); }) ||
        !writer.Add("}"))
    {
        return Fail(kCatalogName, "目录超过字节上限");
    }
    return writer.Bytes();
}
} // namespace pg::build
