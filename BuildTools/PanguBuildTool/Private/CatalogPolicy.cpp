#include "CatalogPolicy.h"

#include "BuiltinBuilder.h"
#include "BuiltinCook.h"
#include "CookCandidate.h"

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetFileSystem.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <DerivedDataKey.h>
#include <InputIndex.h>
#include <InputMapping.h>
#include <InputRecipe.h>
#include <MappingIdentity.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using namespace deployment;
namespace fs = std::filesystem;

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string_view location, std::string reason, fs::path path = {})
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = std::move(path),
        .Key = std::string{location},
        .Reason = std::move(reason),
    });
}

[[nodiscard]] std::string OwnerName(const AssetOwner& owner)
{
    switch (owner.Domain)
    {
    case AssetDomain::kEngine:
        return "Engine";
    case AssetDomain::kProject:
        return "Project";
    case AssetDomain::kEnginePlugin:
        return "EnginePlugin/" + std::string{owner.Id};
    case AssetDomain::kProjectPlugin:
        return "ProjectPlugin/" + std::string{owner.Id};
    }
    return {};
}

[[nodiscard]] std::string OwnerName(const CookOwner& owner)
{
    return OwnerName(AssetOwner{.Domain = owner.Domain, .Id = owner.Id});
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

using MountTable = std::map<std::string_view, const AssetMount*>;
using DeclarationTable = std::map<ProductKey, const ExternalProductDeclaration*>;

[[nodiscard]] ddc::Result<void> CheckBaseMount(const FileRecord& file, const CookOwner& owner, const MountTable& mounts,
                                               const InstallMap& install)
{
    const auto mount = mounts.find(file.MountPrefix);
    const auto binding = install.Owners.find(OwnerName(owner));
    if (mount == mounts.end() || mount->second->Owner != owner.Id || binding == install.Owners.end() ||
        binding->second.Provider != owner.Id || !binding->second.Enabled || binding->second.Dlc)
    {
        return Fail(file.Key, "产品来源缺少已启用的基础包 Owner");
    }
    const auto& delivery = mount->second->Delivery;
    if (delivery && (delivery->Dlc || (!delivery->ProviderPluginId.empty() && delivery->ProviderPluginId != owner.Id)))
    {
        return Fail(file.Key, "基础包不能接管其他交付单元提供的成员");
    }
    return {};
}

[[nodiscard]] ddc::Result<void> AddPlannedExternal(InstallMap& install, const AssetDomainInputs& domains,
                                                   const DeclarationTable& declarations,
                                                   const RegistrySnapshot& snapshot, const MountTable& mounts,
                                                   const PlannedReference& ref)
{
    const auto& edge = ref.Edge;
    if (edge.Policy.Scope != ReferenceScope::kRuntime || edge.Policy.Location != ReferenceLocation::kExternal)
    {
        return {};
    }
    const auto* target = std::get_if<ProductId>(&edge.To);
    if (target == nullptr || !ref.Provider)
    {
        return Fail(edge.Location.Key, "已规划的外部引用缺少产品或 Provider");
    }
    const auto& provider = *ref.Provider;
    const auto key = KeyOf(*target);
    const bool required = std::ranges::contains(domains.RequiredExternal, provider.Id);
    ExternalProduct product{
        .Owner = OwnerName(provider.Owner),
        .Provider = provider.Id,
        .Kind = std::string{KindName(ref.Kind)},
        .Required = required,
    };
    if (product.Kind.empty() || provider.Id.empty() || (edge.Policy.Load == ReferenceLoad::kHard && !required))
    {
        return Fail(edge.Location.Key, "外部产品 Kind 或必需 Provider 前提与本轮策略不一致");
    }
    if (!provider.DeclarationKey.empty())
    {
        const auto found = declarations.find(key);
        if (found == declarations.end())
        {
            return Fail(provider.DeclarationKey, "外部产品声明未获本轮信任");
        }
        const auto& declared = *found->second;
        product.Dlc = declared.Dlc;
        if (declared.Owner != AssetOwner{.Domain = provider.Owner.Domain, .Id = provider.Owner.Id} ||
            declared.DeclarationKey != provider.DeclarationKey || declared.Digest != provider.Digest ||
            install.ExternalProducts.at(key) != product)
        {
            return Fail(provider.DeclarationKey, "外部产品声明与本轮已授权的引用不一致");
        }
        return {};
    }
    const auto binding = install.Owners.find(product.Owner);
    const auto targets = snapshot.FindProduct(*target);
    if (edge.Resolution != GraphResolution::kMounted || binding == install.Owners.end() || !binding->second.Enabled ||
        binding->second.Provider != provider.Owner.Id || targets.size() != 1U ||
        targets.front().Declaration->Kind != ref.Kind)
    {
        return Fail(edge.Location.Key, "已挂载外部产品缺少与计划一致的 Owner 或 Kind");
    }
    const auto files = snapshot.FindFile(targets.front().Source->Analysis.Key);
    const auto mount = files.size() == 1U ? mounts.find(files.front()->MountPrefix) : mounts.end();
    if (mount == mounts.end() || mount->second->Owner != provider.Owner.Id)
    {
        return Fail(edge.Location.Key, "已挂载外部产品缺少与计划一致的挂载");
    }
    const auto& delivery = mount->second->Delivery;
    const auto& mountedProvider =
        delivery && !delivery->ProviderPluginId.empty() ? delivery->ProviderPluginId : binding->second.Provider;
    if (product.Provider != mountedProvider)
    {
        return Fail(edge.Location.Key, "已挂载外部产品的交付 Provider 与计划不一致");
    }
    product.Dlc = delivery ? delivery->Dlc : binding->second.Dlc;
    const auto [existing, added] = install.ExternalProducts.emplace(key, product);
    if (!added && existing->second != product)
    {
        return Fail(edge.Location.Key, "已挂载外部产品与可信声明冲突");
    }
    return {};
}

[[nodiscard]] ddc::Result<std::string> ReadInputMember(const Candidate& candidate, const CookOwner& owner,
                                                       const CatalogMember& member)
{
    const auto& directory = candidate.OwnerDirectory(owner);
    const fs::path relative{std::u8string{member.Name.begin(), member.Name.end()}};
    if (directory.empty() || member.Size == 0 || member.Size > kMaxDeploymentBytes)
    {
        return Fail(member.Name, "输入成员缺少候选归属或长度无效", directory / relative);
    }
    const auto root = asset_tools::detail::OpenRoot(directory);
    if (!root)
    {
        return Fail(member.Name, root.error().message(), directory);
    }
    auto entry = asset_tools::detail::ResolveEntry(*root, *root, directory, relative, member.Name, member.Name, true);
    if (!entry)
    {
        return Fail(member.Name, entry.error().Reason, directory / relative);
    }
    if (entry->Kind != asset_tools::detail::EntryKind::kFile || entry->Relative != relative)
    {
        return Fail(member.Name, "输入成员必须是规范路径下的普通文件", directory / relative);
    }
    std::string bytes(static_cast<std::size_t>(member.Size), '\0');
    auto remaining = std::span{bytes};
    while (!remaining.empty())
    {
        const auto count = entry->File.Read(remaining);
        if (!count || *count == 0)
        {
            return Fail(member.Name, "输入成员重读时长度不足", directory / relative);
        }
        remaining = remaining.subspan(*count);
    }
    std::array<char, 1> extra{};
    const auto end = entry->File.Read(extra);
    if (!end || *end != 0 || ddc::HashBytes(std::as_bytes(std::span{bytes})).ToHex() != member.Sha256)
    {
        return Fail(member.Name, "输入成员重读时长度或摘要不一致", directory / relative);
    }
    return bytes;
}

using MappingTable = std::map<ProductKey, const BoundProduct*>;

[[nodiscard]] bool Matches(const CatalogIndex& index, const IndexedBlock& block, const CookOwner& owner,
                           std::string_view name, std::uint64_t length, const ddc::ContentHash& hash)
{
    return block.CatalogOrdinal < index.Owners.size() && index.Owners.at(block.CatalogOrdinal) == OwnerName(owner) &&
           block.Member.Name == name && block.Member.Size == length && block.Member.Sha256 == hash.ToHex();
}

[[nodiscard]] ddc::Result<void> CheckMapping(const StageView& view, const CatalogIndex& index,
                                             const BoundProduct& expected, const input::content::InputIndexEntry& entry,
                                             const ProductKey& key)
{
    const auto indexed = index.Products.find(key);
    const auto block = index.Blocks.find({.Owner = key, .Kind = BlockKind::kMain});
    if (indexed == index.Products.end() || indexed->second.Product.Kind != "InputMapping" ||
        indexed->second.Product.Member != entry.Path || block == index.Blocks.end() ||
        indexed->second.CatalogOrdinal != block->second.CatalogOrdinal ||
        entry.Path != input::content::RecipeMember(entry.Id) ||
        !Matches(index, block->second, expected.Owner, expected.Member, expected.Length, expected.Hash))
    {
        return Fail(entry.Path, "输入映射的 ID、Kind、成员路径或目录归属不一致");
    }
    const auto bytes = ReadInputMember(view.Candidate, expected.Owner, block->second.Member);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    const auto encoded = std::as_bytes(std::span{*bytes});
    if (input::content::RecipeDigest(encoded) != entry.Digest || !input::content::DecodeRecipe(entry.Id, encoded))
    {
        return Fail(entry.Path, "输入 Recipe 的索引摘要或解码 ID 不一致");
    }
    return {};
}

[[nodiscard]] ddc::Result<input::content::InputIndex> ReadStartupIndex(const StageView& view, const CatalogIndex& index,
                                                                       const IndexedBlock& package)
{
    if (!view.Plan.ProjectOwner)
    {
        return Fail(kInputIndexName, "候选输入索引缺少 Project Owner");
    }
    const auto& owner = *view.Plan.ProjectOwner;
    const auto members = view.Candidate.Members().find(owner);
    if (members == view.Candidate.Members().end())
    {
        return Fail(kInputIndexName, "候选输入索引缺少 Project 根");
    }
    const auto expected = std::ranges::find(members->second, kInputIndexName, &CandidateMember::Path);
    if (expected == members->second.end() || expected->Id || expected->Purpose != "input-index" ||
        !Matches(index, package, owner, kInputIndexName, expected->Length, expected->Hash))
    {
        return Fail(kInputIndexName, "包级输入索引的归属或成员摘要不一致");
    }
    const auto bytes = ReadInputMember(view.Candidate, owner, package.Member);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    auto decoded = input::content::DecodeInputIndex(*bytes);
    if (!decoded)
    {
        return Fail(kInputIndexName, std::move(decoded.error()));
    }
    return *std::move(decoded);
}
} // namespace

ddc::Result<InstallMap> BuildInstallMap(const StageView& view, const AssetDomainInputs& domains)
{
    InstallMap install;
    for (const auto& policy : domains.Owners)
    {
        OwnerBinding binding{
            .Provider = std::string{policy.Owner.Id},
            .Enabled = policy.Enabled,
            .Reusable = policy.Reusable,
            .Dlc = policy.Dlc,
        };
        for (const auto& dependency : policy.Dependencies)
        {
            if (!binding.Dependencies
                     .emplace(OwnerName(dependency.Target),
                              dependency.Requirement == AssetDependencyRequirement::kRequired)
                     .second)
            {
                return Fail(policy.DeclarationKey, "重复或有歧义的直接 Owner 依赖");
            }
        }
        const auto name = OwnerName(policy.Owner);
        if (name.empty() || binding.Provider.empty() || !install.Owners.emplace(name, std::move(binding)).second)
        {
            return Fail(policy.DeclarationKey, "基础包 Owner 绑定无效或重复");
        }
    }

    MountTable mounts;
    for (const auto& mount : view.Mounts)
    {
        if (!mounts.emplace(mount.VirtualPrefix, &mount).second)
        {
            return Fail(mount.VirtualPrefix, "本轮挂载根具有重复的虚拟前缀");
        }
    }
    for (const auto& file : view.Plan.RawMembers)
    {
        const auto owner = view.Plan.RawOwners.find(file.Key);
        if (owner == view.Plan.RawOwners.end())
        {
            return Fail(file.Key, "原样成员缺少 Owner");
        }
        if (auto checked = CheckBaseMount(file, owner->second, mounts, install); !checked)
        {
            return std::unexpected(checked.error());
        }
    }

    DeclarationTable declarations;
    for (const auto& external : domains.TrustedExternalProducts)
    {
        const auto scope = std::to_underlying(external.Scope);
        const auto kind = KindName(external.Kind);
        if ((scope & std::to_underlying(AssetScope::kRuntime)) == 0 || kind.empty())
        {
            continue;
        }
        const auto key = KeyOf(external.Id);
        if (external.Owner.Id.empty() || external.ProviderPluginId.empty() || external.DeclarationKey.empty() ||
            !declarations.emplace(key, &external).second)
        {
            return Fail(external.DeclarationKey, "运行时外部产品声明无效或重复");
        }
        install.ExternalProducts.emplace(
            key, ExternalProduct{
                     .Owner = OwnerName(external.Owner),
                     .Provider = std::string{external.ProviderPluginId},
                     .Kind = std::string{kind},
                     .Required = std::ranges::contains(domains.RequiredExternal, external.ProviderPluginId),
                     .Dlc = external.Dlc,
                 });
    }
    for (const auto& product : view.Plan.Products)
    {
        const auto files = view.Plan.Snapshot->FindFile(product.Source->Analysis.Key);
        if (files.size() != 1U)
        {
            return Fail(product.Source->Analysis.Key, "已规划产品缺少唯一的来源文件");
        }
        if (auto checked = CheckBaseMount(*files.front(), product.Owner, mounts, install); !checked)
        {
            return std::unexpected(checked.error());
        }
        for (const auto& ref : product.References)
        {
            if (auto added = AddPlannedExternal(install, domains, declarations, *view.Plan.Snapshot, mounts, ref);
                !added)
            {
                return std::unexpected(added.error());
            }
        }
    }
    return install;
}

ddc::Result<StartupInputs> CheckStageInputs(const StageView& view, const CatalogIndex& index)
{
    if (auto providers = CheckStartupProviders(index); !providers)
    {
        return Fail(providers.error().Field, providers.error().Member);
    }
    MappingTable selected;
    for (const auto& product : view.Products)
    {
        if (product.Kind == AssetKind::kInputMapping && !selected.emplace(KeyOf(product.Id), &product).second)
        {
            return Fail(product.Member, "本轮映射身份重复");
        }
    }
    const auto package = index.Blocks.find({.Owner = Package{}, .Kind = BlockKind::kInputIndex});
    const auto count = std::ranges::count_if(index.Products, [](const auto& item)
                                             { return item.second.Product.Kind == "InputMapping"; });
    if (!std::cmp_equal(count, selected.size()))
    {
        return Fail(kInputIndexName, "目录映射集合与本轮选中集合不同");
    }
    if (selected.empty())
    {
        if (package != index.Blocks.end() || !view.Plan.InitialMappings.empty())
        {
            return Fail(kInputIndexName, "空映射集合不允许输入索引或初始映射");
        }
        return StartupInputs{};
    }
    if (package == index.Blocks.end())
    {
        return Fail(kInputIndexName, "映射集合缺少 Project 输入索引");
    }
    auto decoded = ReadStartupIndex(view, index, package->second);
    if (!decoded)
    {
        return std::unexpected(decoded.error());
    }
    if (decoded->Entries.size() != selected.size() ||
        !std::ranges::equal(decoded->InitialMappings, view.Plan.InitialMappings,
                            [](const input::MappingActivation& actual, const PlannedInitialMapping& expected)
                            {
                                return KeyOf(expected.Id) ==
                                           ProductKey{.Asset = input::content::FormatMappingId(actual.Id)} &&
                                       actual.Priority == expected.Priority;
                            }))
    {
        return Fail(kInputIndexName, "输入索引的映射集合或初始激活顺序与本轮计划不一致");
    }

    StartupInputs startup{.InitialMappings = std::move(decoded->InitialMappings)};
    startup.Mappings.reserve(decoded->Entries.size());
    for (const auto& entry : decoded->Entries)
    {
        const ProductKey key{.Asset = input::content::FormatMappingId(entry.Id)};
        const auto product = selected.find(key);
        if (product == selected.end())
        {
            return Fail(entry.Path, "输入索引存在未选中的映射");
        }
        if (auto checked = CheckMapping(view, index, *product->second, entry, key); !checked)
        {
            return std::unexpected(checked.error());
        }
        startup.Mappings.push_back(entry.Id);
    }
    return startup;
}
} // namespace pg::build
