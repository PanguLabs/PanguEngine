#include "CatalogSet.h"

#include "Catalog.h"
#include "MemberPath.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::deployment
{
namespace
{
[[nodiscard]] std::unexpected<DeploymentError> Fail(DeploymentErrorCode code, std::string_view field,
                                                    std::string member)
{
    return std::unexpected(DeploymentError{.Code = code, .Field = std::string{field}, .Member = std::move(member)});
}

enum class Domain : std::uint8_t
{
    kInvalid,
    kEngine,
    kEnginePlugin,
    kProject,
    kProjectPlugin,
};

[[nodiscard]] Domain DomainOf(std::string_view owner)
{
    if (owner == "Engine")
    {
        return Domain::kEngine;
    }
    if (owner == "Project")
    {
        return Domain::kProject;
    }
    if (owner.starts_with("EnginePlugin/"))
    {
        return Domain::kEnginePlugin;
    }
    if (owner.starts_with("ProjectPlugin/"))
    {
        return Domain::kProjectPlugin;
    }
    return Domain::kInvalid;
}

[[nodiscard]] std::string_view PluginId(std::string_view owner)
{
    const auto slash = owner.find('/');
    return slash == std::string_view::npos ? std::string_view{} : owner.substr(slash + 1);
}

[[nodiscard]] bool AllowsOriginalOwner(std::string_view from, std::string_view to, const OwnerBinding& binding)
{
    const auto target = DomainOf(to);
    if (target == Domain::kInvalid)
    {
        return false;
    }
    if (from == to)
    {
        return true;
    }
    const bool direct = binding.Dependencies.contains(to);
    switch (DomainOf(from))
    {
    case Domain::kEnginePlugin:
        return target == Domain::kEngine || (target == Domain::kEnginePlugin && direct);
    case Domain::kProject:
        return target != Domain::kProject;
    case Domain::kProjectPlugin:
        return target == Domain::kEngine || (target == Domain::kProject && !binding.Reusable) ||
               ((target == Domain::kEnginePlugin || target == Domain::kProjectPlugin) && direct);
    case Domain::kEngine:
    case Domain::kInvalid:
        return false;
    }
    return false;
}

[[nodiscard]] std::string Site(const CatalogIndex& index, const IndexedProduct& product)
{
    return index.Owners.at(product.CatalogOrdinal) + "/" + product.Product.Member;
}

[[nodiscard]] std::string Site(const CatalogIndex& index, const IndexedProduct& source, const CatalogDependency& edge)
{
    return Site(index, source) + " -> " + edge.Id.Asset + ":" + std::to_string(edge.Id.SubId);
}

[[nodiscard]] Checked<void> CheckDirectDependency(const InstallMap& install, const OwnerBinding& binding,
                                                  std::string_view target, const CatalogDependency& edge,
                                                  const std::string& site)
{
    if (const auto direct = binding.Dependencies.find(target); direct != binding.Dependencies.end())
    {
        const auto owner = install.Owners.find(target);
        if ((direct->second && (owner == install.Owners.end() || !owner->second.Enabled)) ||
            (!direct->second && edge.Load == "Hard" && edge.Location == "Local"))
        {
            return Fail(DeploymentErrorCode::kConflict, "dependencies.direct", site);
        }
    }
    return {};
}

[[nodiscard]] Checked<void> CheckDlcReference(const InstallMap& install, std::string_view source,
                                              const OwnerBinding& binding, const ExternalProduct& target,
                                              const CatalogDependency& edge, const std::string& site)
{
    if (!target.Dlc)
    {
        return {};
    }
    if (DomainOf(source) == Domain::kProject)
    {
        return {};
    }
    if (DomainOf(source) == Domain::kProjectPlugin)
    {
        const auto provider = std::ranges::find_if(binding.Dependencies, [&](const auto& item)
                                                   { return PluginId(item.first) == target.Provider; });
        if (provider != binding.Dependencies.end())
        {
            return CheckDirectDependency(install, binding, provider->first, edge, site);
        }
    }
    return Fail(DeploymentErrorCode::kConflict, "dependencies.delivery", site);
}

[[nodiscard]] Checked<void> CheckEdge(const InstallMap& install, CatalogIndex& index, const IndexedProduct& source,
                                      const CatalogDependency& edge)
{
    const auto& from = index.Owners.at(source.CatalogOrdinal);
    const auto& binding = install.Owners.at(from);
    const auto installed = index.Products.find(edge.Id);
    const bool present = installed != index.Products.end();
    const auto declaration = install.ExternalProducts.find(edge.Id);
    const bool external = edge.Location == "External";
    const auto site = Site(index, source, edge);
    if ((!external && !present) || (external && declaration == install.ExternalProducts.end()))
    {
        return Fail(DeploymentErrorCode::kConflict, external ? "dependencies.provider" : "dependencies.local", site);
    }
    const auto& owner = external ? declaration->second.Owner : index.Owners.at(installed->second.CatalogOrdinal);
    const auto& kind = external ? declaration->second.Kind : installed->second.Product.Kind;
    if (kind != edge.Kind)
    {
        return Fail(DeploymentErrorCode::kConflict, "dependencies.kind", site);
    }
    if (!AllowsOriginalOwner(from, owner, binding))
    {
        return Fail(DeploymentErrorCode::kConflict, "dependencies.owner", site + " (" + owner + ")");
    }
    if (from != owner)
    {
        if (auto allowed = CheckDirectDependency(install, binding, owner, edge, site); !allowed)
        {
            return allowed;
        }
    }
    if (!external)
    {
        return {};
    }
    const auto& target = declaration->second;
    if (target.Provider != edge.Provider || (edge.Load == "Hard" && !target.Required))
    {
        return Fail(DeploymentErrorCode::kConflict, "dependencies.provider", site);
    }
    if (auto allowed = CheckDlcReference(install, from, binding, target, edge, site); !allowed)
    {
        return allowed;
    }
    if (present)
    {
        const auto& actualOwner = index.Owners.at(installed->second.CatalogOrdinal);
        if (actualOwner != target.Owner || install.Owners.at(actualOwner).Provider != target.Provider ||
            installed->second.Product.Kind != target.Kind || target.Dlc)
        {
            return Fail(DeploymentErrorCode::kConflict, "dependencies.provider",
                        site + " (" + Site(index, installed->second) + ")");
        }
    }
    else if (edge.Load == "Hard" && !index.MissingRequiredProvider)
    {
        index.MissingRequiredProvider = DeploymentError{
            .Code = DeploymentErrorCode::kConflict,
            .Field = "dependencies.requiredProvider",
            .Member = site + " (" + target.Owner + ", " + target.Provider + ")",
        };
    }
    return {};
}

[[nodiscard]] Checked<void> CheckReusableClosure(const CatalogIndex& index, const InstallMap& install)
{
    if (std::ranges::none_of(install.Owners, [](const auto& item) { return item.second.Reusable; }))
    {
        return {};
    }
    std::map<const IndexedProduct*, std::vector<const IndexedProduct*>> incoming;
    std::map<const IndexedProduct*, const IndexedProduct*> next;
    std::vector<const IndexedProduct*> pending;
    for (const auto& [id, source] : index.Products)
    {
        if (index.Owners.at(source.CatalogOrdinal) == "Project")
        {
            next.emplace(&source, nullptr);
            pending.push_back(&source);
            continue;
        }
        for (const auto& edge : source.Product.Dependencies)
        {
            if (const auto target = index.Products.find(edge.Id); target != index.Products.end())
            {
                incoming[&target->second].push_back(&source);
            }
            else if (install.ExternalProducts.at(edge.Id).Owner == "Project" && next.emplace(&source, nullptr).second)
            {
                pending.push_back(&source);
            }
        }
    }
    for (std::size_t position = 0; position < pending.size(); ++position)
    {
        const auto* target = pending.at(position);
        const auto& owner = index.Owners.at(target->CatalogOrdinal);
        if (owner != "Project" && install.Owners.at(owner).Reusable)
        {
            std::string chain;
            for (const auto* product = target; product != nullptr; product = next.at(product))
            {
                if (!chain.empty())
                {
                    chain += " -> ";
                }
                chain += Site(index, *product);
                if (next.at(product) == nullptr && index.Owners.at(product->CatalogOrdinal) != "Project")
                {
                    chain += " -> Project (External)";
                }
            }
            return Fail(DeploymentErrorCode::kConflict, "dependencies.reusable", std::move(chain));
        }
        if (const auto sources = incoming.find(target); sources != incoming.end())
        {
            for (const auto* source : sources->second)
            {
                if (next.emplace(source, target).second)
                {
                    pending.push_back(source);
                }
            }
        }
    }
    return {};
}

struct WalkFrame
{
    const IndexedProduct* Product{};
    std::size_t Next{};
};

[[nodiscard]] Checked<void> CheckAcyclic(const CatalogIndex& index, std::string_view field)
{
    std::set<const IndexedProduct*> done;
    std::set<const IndexedProduct*> visiting;
    std::vector<WalkFrame> active;
    for (const auto& [id, root] : index.Products)
    {
        if (done.contains(&root))
        {
            continue;
        }
        visiting.insert(&root);
        active.push_back({.Product = &root});
        while (!active.empty())
        {
            auto& frame = active.back();
            if (frame.Next == frame.Product->Product.Dependencies.size())
            {
                done.insert(frame.Product);
                visiting.erase(frame.Product);
                active.pop_back();
                continue;
            }
            const auto& edge = frame.Product->Product.Dependencies.at(frame.Next++);
            if (edge.Load != "Hard")
            {
                continue;
            }
            const auto product = index.Products.find(edge.Id);
            if (product == index.Products.end() || done.contains(&product->second))
            {
                continue;
            }
            const auto* target = &product->second;
            if (!visiting.insert(target).second)
            {
                std::string chain;
                const auto start = std::ranges::find(active, target, &WalkFrame::Product);
                for (auto step = start; step != active.end(); ++step)
                {
                    chain += Site(index, *step->Product) + " -> ";
                }
                return Fail(DeploymentErrorCode::kConflict, field, chain + Site(index, *target));
            }
            active.push_back({.Product = target});
        }
    }
    return {};
}

[[nodiscard]] Checked<void> AddCatalog(CatalogIndex& index, const Catalog& catalog, const InstallMap& install,
                                       std::set<std::string_view>& owners, std::set<std::string_view>& providers)
{
    const auto binding = install.Owners.find(catalog.Owner);
    if (binding == install.Owners.end() || !binding->second.Enabled || binding->second.Dlc ||
        binding->second.Provider.empty())
    {
        return Fail(DeploymentErrorCode::kConflict, "owner", catalog.Owner);
    }
    const auto plugin = PluginId(catalog.Owner);
    if ((!plugin.empty() && plugin != binding->second.Provider) || !owners.insert(catalog.Owner).second ||
        !providers.insert(binding->second.Provider).second)
    {
        return Fail(DeploymentErrorCode::kConflict, "provider", catalog.Owner + " (" + binding->second.Provider + ")");
    }
    const auto ordinal = index.Owners.size();
    index.Owners.push_back(catalog.Owner);
    for (const auto& product : catalog.Products)
    {
        const auto existing = index.Products.find(product.Id);
        if (existing != index.Products.end())
        {
            return Fail(DeploymentErrorCode::kDuplicate, "products",
                        Site(index, existing->second) + " -> " + catalog.Owner + "/" + product.Member);
        }
        if (const auto declared = install.ExternalProducts.find(product.Id); declared != install.ExternalProducts.end())
        {
            const auto& external = declared->second;
            if (external.Owner != catalog.Owner || external.Provider != binding->second.Provider ||
                external.Kind != product.Kind || external.Dlc)
            {
                return Fail(DeploymentErrorCode::kConflict, "provider",
                            catalog.Owner + "/" + product.Member + " -> " + external.Owner + " (" + external.Provider +
                                ")");
            }
        }
        index.Products.emplace(product.Id, IndexedProduct{.CatalogOrdinal = ordinal, .Product = product});
        if (product.Key)
        {
            const auto key = MemberKey(std::string_view{*product.Key}.substr(1));
            if (!key)
            {
                return std::unexpected(key.error());
            }
            const auto [match, inserted] = index.VirtualKeys.emplace("/" + *key, product.Id);
            if (!inserted)
            {
                return Fail(DeploymentErrorCode::kDuplicate, "key",
                            Site(index, index.Products.at(match->second)) + " -> " + catalog.Owner + "/" +
                                product.Member);
            }
        }
        const auto member = std::ranges::lower_bound(catalog.Members, product.Member, {}, &CatalogMember::Name);
        // 单目录校验已确认每个产品拥有一个成员。
        index.Blocks.emplace(BlockKey{.Owner = product.Id, .Kind = BlockKind::kMain},
                             IndexedBlock{.CatalogOrdinal = ordinal, .Member = *member});
    }
    const auto package = std::ranges::find(catalog.Members, kInputIndexName, &CatalogMember::Name);
    if (package != catalog.Members.end())
    {
        index.Blocks.emplace(BlockKey{.Owner = Package{}, .Kind = BlockKind::kInputIndex},
                             IndexedBlock{.CatalogOrdinal = ordinal, .Member = *package});
    }
    return {};
}
} // namespace

Checked<void> CatalogSetBudget::Include(const Catalog& catalog)
{
    if (catalog.Products.size() > kMaxDeploymentRecords - Products ||
        catalog.Members.size() > kMaxDeploymentRecords - Members)
    {
        return Fail(DeploymentErrorCode::kLimit, "catalogs.records", catalog.Owner);
    }
    auto count = Dependencies;
    for (const auto& product : catalog.Products)
    {
        if (product.Dependencies.size() > kMaxCatalogDependencies - count)
        {
            return Fail(DeploymentErrorCode::kLimit, "dependencies", catalog.Owner + "/" + product.Member);
        }
        count += product.Dependencies.size();
    }
    Products += catalog.Products.size();
    Members += catalog.Members.size();
    Dependencies = count;
    return {};
}

Checked<CatalogIndex> IndexCatalogs(std::span<const Catalog> catalogs, const InstallMap& install)
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, catalogs.size(), "catalogs"); !bounded)
    {
        return std::unexpected(bounded.error());
    }
    CatalogIndex index;
    std::set<std::string_view> owners;
    std::set<std::string_view> providers;
    CatalogSetBudget budget;
    for (const auto& catalog : catalogs)
    {
        if (auto checked = ValidateCatalog(catalog, catalogs.front().Identity); !checked)
        {
            checked.error().Member = catalog.Owner + "/" + checked.error().Member;
            return std::unexpected(checked.error());
        }
        if (auto within = budget.Include(catalog); !within)
        {
            return std::unexpected(std::move(within.error()));
        }
        if (auto added = AddCatalog(index, catalog, install, owners, providers); !added)
        {
            return std::unexpected(added.error());
        }
    }

    const bool mappings = std::ranges::any_of(index.Products, [](const auto& item)
                                              { return item.second.Product.Kind == "InputMapping"; });
    if (index.Blocks.contains({.Owner = Package{}, .Kind = BlockKind::kInputIndex}) != mappings)
    {
        return Fail(DeploymentErrorCode::kConflict, "inputIndex", "Project/" + std::string{kInputIndexName});
    }
    for (const auto& [id, product] : index.Products)
    {
        for (const auto& edge : product.Product.Dependencies)
        {
            if (auto checked = CheckEdge(install, index, product, edge); !checked)
            {
                return std::unexpected(checked.error());
            }
        }
    }
    if (auto reusable = CheckReusableClosure(index, install); !reusable)
    {
        return std::unexpected(reusable.error());
    }
    // v1 中，已安装的 Hard 边同时表示逻辑引用、就绪等待和强持有。
    constexpr std::array<std::string_view, 3> kGraphs{
        "dependencies.hard",
        "dependencies.wait",
        "dependencies.ownership",
    };
    for (const auto field : kGraphs)
    {
        if (auto acyclic = CheckAcyclic(index, field); !acyclic)
        {
            return std::unexpected(acyclic.error());
        }
    }
    return index;
}

Checked<void> CheckStartupProviders(const CatalogIndex& index)
{
    if (index.MissingRequiredProvider)
    {
        return std::unexpected(*index.MissingRequiredProvider);
    }
    return {};
}
} // namespace pg::deployment
