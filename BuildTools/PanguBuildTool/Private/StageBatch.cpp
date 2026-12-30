#include "StageBatch.h"
#include "NativeFramework.h"

#include "BuiltinBuilder.h"
#include "BuiltinCook.h"
#include "CatalogPolicy.h"
#include "CatalogWriter.h"
#include "DeploymentManifest.h"
#include "ForgeCook.h"
#include "PathEncoding.h"
#include "StageDirectory.h"

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetCookSession.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <Deployment/MemberPath.h>
#include <DerivedDataKey.h>
#include <InputIndex.h>
#include <InputMapping.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using namespace deployment;
namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr std::string_view kBatchDirectory = "Batches";
constexpr std::string_view kPayload = "Payload";
constexpr std::string_view kTemporaryManifest = "deployment.json.tmp";
constexpr std::string_view kRawDirectory = "Assets";

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string_view field, std::string reason, fs::path path = {},
                                               ddc::ErrorCode code = ddc::ErrorCode::kInvalid)
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = std::move(path),
        .Key = std::string{field},
        .Reason = std::move(reason),
        .Code = code,
    });
}

[[nodiscard]] std::unexpected<ddc::Error> Fail(const DeploymentError& issue)
{
    return Fail(issue.Field, "部署来源、字段或摘要无效：" + issue.Member);
}

[[nodiscard]] fs::path Utf8Path(std::string_view text) { return fs::path{std::u8string{text.begin(), text.end()}}; }

[[nodiscard]] std::string PathName(const fs::path& path) { return plugin::PathToUtf8(path, true); }

[[nodiscard]] std::string BatchesPath(std::string_view batch)
{
    return std::string{kBatchDirectory} + "/" + std::string{batch};
}

[[nodiscard]] std::string RawRoot(std::string_view compiled)
{
    return PathName(Utf8Path(compiled).parent_path() / kRawDirectory);
}

[[nodiscard]] std::string CatalogMemberPath(const CatalogBinding& binding, std::string_view member)
{
    const auto split = std::string_view{binding.Path}.rfind('/');
    return binding.Path.substr(0, split == std::string_view::npos ? 0 : split + 1) + std::string{member};
}

[[nodiscard]] bool MatchesContent(std::span<const std::byte> bytes, std::uint64_t size, std::string_view hash)
{
    return bytes.size() == size && ddc::HashBytes(bytes).ToHex() == hash;
}

[[nodiscard]] ddc::Result<Bytes> ReadVerified(const Source& source, std::string_view path, std::uint64_t size,
                                              std::string_view hash)
{
    auto bytes = source.Read(path, size);
    if (!bytes)
    {
        return Fail(bytes.error());
    }
    if (!MatchesContent(*bytes, size, hash))
    {
        return Fail(path, "成员重读长度或摘要不一致", {}, ddc::ErrorCode::kCorrupt);
    }
    return std::move(*bytes);
}

[[nodiscard]] bool ReservedSupportPath(std::string_view key)
{
    const auto root = key.substr(0, key.find('/'));
    constexpr std::array<std::string_view, 9> kReserved{
        "assets",      "compiledassets", "versions",         "current.json",   "deployment.json",
        "inputs.json", "batches",        ".pangu-cook.lock", ".pangu-support",
    };
    if (std::ranges::contains(kReserved, root) || root.starts_with(".pangu-current-"))
    {
        return true;
    }
    return std::ranges::any_of(
        key | std::views::split('/'), [](const auto& component)
        { return std::string_view{component.begin(), component.end()}.starts_with(kDesktopSupportTemporaryPrefix); });
}

[[nodiscard]] ddc::Result<void> CheckIndexEntry(const DeploymentView& view)
{
    const auto& startup = view.Entry.Startup;
    const BlockKey indexKey{.Owner = Package{}, .Kind = BlockKind::kInputIndex};
    const auto mappingCount = std::ranges::count_if(view.Index.Products, [](const auto& product)
                                                    { return product.second.Product.Kind == "InputMapping"; });
    if (!std::cmp_equal(mappingCount, startup.Mappings.size()) ||
        startup.Mappings.empty() == view.Index.Blocks.contains(indexKey))
    {
        return Fail(kInputIndexName, "运行时入口映射与实际目录不一致");
    }
    if (startup.Mappings.empty())
    {
        return {};
    }
    auto bytes = ReadBlock(view, indexKey);
    if (!bytes)
    {
        return Fail(bytes.error());
    }
    // 解码器接收索引的 UTF-8 字节。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const auto text = std::string_view{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    const auto index = input::content::DecodeInputIndex(text);
    const auto activatesSame = [](const input::MappingActivation& left, const input::MappingActivation& right)
    { return left.Id == right.Id && left.Priority == right.Priority; };
    if (!index || !std::ranges::equal(startup.InitialMappings, index->InitialMappings, activatesSame) ||
        !std::ranges::equal(startup.Mappings, index->Entries, {}, std::identity{},
                            &input::content::InputIndexEntry::Id))
    {
        return Fail(kInputIndexName, "运行时入口与已暂存输入索引不一致");
    }
    return {};
}

[[nodiscard]] ddc::Result<DeploymentView> VerifyPayload(const StageDirectory& payload,
                                                        const DeploymentManifest& manifest)
{
    std::vector<std::string_view> names;
    names.reserve(manifest.Members.size());
    for (const auto& member : manifest.Members)
    {
        names.push_back(member.Path);
    }
    if (auto valid = payload.MatchFiles(names); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    const auto& source = payload.Reader();
    std::map<std::string_view, const DeploymentMember*> compiledMembers;
    const auto prefix = manifest.Entry.Root + "/";
    const auto rawPrefix = RawRoot(manifest.Entry.Root) + "/";
    std::size_t entryCount{};
    for (const auto& member : manifest.Members)
    {
        const auto bytes = ReadVerified(source, member.Path, member.Length, member.Sha256);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        if (member.Category == MemberCategory::kEntry)
        {
            if (member.Path != kEntryName || manifest.Layout != Layout::kBundle)
            {
                return Fail(member.Path, "不允许该布局纳入入口文件");
            }
            const auto encoded = EncodeEntry(manifest.Entry);
            if (!encoded || *encoded != *bytes)
            {
                return Fail(member.Path, "运行时入口的实际字节与工具描述不一致");
            }
            ++entryCount;
        }
        else if (member.Category == MemberCategory::kRaw)
        {
            const auto owner = manifest.Entry.Install.Owners.find(member.Owner);
            if (!member.Path.starts_with(rawPrefix) || owner == manifest.Entry.Install.Owners.end() ||
                !owner->second.Enabled || owner->second.Dlc)
            {
                return Fail(member.Path, "原件目标或安装归属无效");
            }
        }
        else if (IsSupportCategory(member.Category))
        {
            const auto key = MemberKey(member.Path);
            if (!key || ReservedSupportPath(*key))
            {
                return Fail(member.Path, "支持文件侵占部署器专用路径");
            }
        }
        else if (!member.Path.starts_with(prefix) ||
                 !compiledMembers.emplace(std::string_view{member.Path}.substr(prefix.size()), &member).second)
        {
            return Fail(member.Path, "目录成员不在固定编译根内，或路径重复");
        }
    }
    if (entryCount != (manifest.Layout == Layout::kBundle ? 1U : 0U))
    {
        return Fail(kEntryName, "运行时入口数量与布局不一致");
    }
    auto root = Source{source}.Bind(manifest.Entry.Root);
    if (!root)
    {
        return Fail(root.error());
    }
    const auto consume = [&](std::string_view path, std::string_view owner, MemberCategory category, std::uint64_t size,
                             std::string_view hash)
    {
        const auto found = compiledMembers.find(path);
        if (found == compiledMembers.end() || found->second->Owner != owner || found->second->Category != category ||
            found->second->Length != size || found->second->Sha256 != hash)
        {
            return false;
        }
        compiledMembers.erase(found);
        return true;
    };
    CatalogSetBudget budget;
    std::vector<Catalog> catalogs;
    for (const auto& binding : manifest.Entry.Catalogs)
    {
        if (!consume(binding.Path, binding.Owner, MemberCategory::kCatalog, binding.Size, binding.Sha256))
        {
            return Fail(binding.Path, "实际目录缺少与绑定一致的物理成员");
        }
        const auto bytes = ReadVerified(*root, binding.Path, binding.Size, binding.Sha256);
        if (!bytes)
        {
            return std::unexpected(bytes.error());
        }
        auto catalog = DecodeCatalog(*bytes, manifest.Identity);
        if (!catalog)
        {
            return Fail(catalog.error());
        }
        if (catalog->Owner != binding.Owner)
        {
            return Fail(binding.Path, "实际目录的 Owner 与绑定不一致");
        }
        if (auto within = budget.Include(*catalog); !within)
        {
            return Fail(within.error());
        }
        for (const auto& member : catalog->Members)
        {
            const auto category =
                member.Name == kInputIndexName ? MemberCategory::kInputIndex : MemberCategory::kProduct;
            if (!consume(CatalogMemberPath(binding, member.Name), binding.Owner, category, member.Size, member.Sha256))
            {
                return Fail(member.Name, "目录成员未匹配物理清单");
            }
        }
        catalogs.push_back(std::move(*catalog));
    }
    if (!compiledMembers.empty())
    {
        return Fail(compiledMembers.begin()->first, "编译成员缺少目录归属");
    }
    auto index = IndexCatalogs(catalogs, manifest.Entry.Install);
    if (!index)
    {
        return Fail(index.error());
    }
    if (auto providers = CheckStartupProviders(*index); !providers)
    {
        return Fail(providers.error());
    }
    if (manifest.Entry.Startup.RenderDefaults)
    {
        if (auto valid = CheckRenderDefaults(*manifest.Entry.Startup.RenderDefaults, *index); !valid)
        {
            return Fail(valid.error());
        }
    }
    DeploymentView view{.Source = std::move(*root), .Entry = manifest.Entry, .Index = std::move(*index)};
    if (auto startup = CheckIndexEntry(view); !startup)
    {
        return std::unexpected(std::move(startup.error()));
    }
    return view;
}

struct SupportSource
{
    fs::path Path;
    PhysicalFileIdentity Identity;
    std::optional<Source> Framework;
    std::string Member;
};

struct PayloadInputs
{
    std::map<std::string, Bytes, std::less<>> Generated;
    std::map<std::string, fs::path, std::less<>> Copies;
    std::map<std::string, SupportSource, std::less<>> Support;
    std::map<std::string, StageDirectory, std::less<>> FrameworkRoots;
};

[[nodiscard]] DeploymentMember GeneratedMember(std::string path, std::string source, std::string owner,
                                               MemberCategory category, std::span<const std::byte> bytes)
{
    return {
        .Source = std::move(source),
        .Owner = std::move(owner),
        .Category = category,
        .Path = std::move(path),
        .Length = bytes.size(),
        .Sha256 = ddc::HashBytes(bytes).ToHex(),
    };
}

[[nodiscard]] ddc::Result<void> AddCatalogs(const StageRequest& request, const StageView& view,
                                            DeploymentManifest& manifest, PayloadInputs& inputs)
{
    auto catalogs = MakeCatalogs(view, request.Identity, request.ExportedTags);
    if (!catalogs)
    {
        return std::unexpected(std::move(catalogs.error()));
    }
    if (request.Cook.Scan.Analysis.Domains == nullptr)
    {
        return Fail("install", "Stage 缺少本轮安装域策略");
    }
    auto install = BuildInstallMap(view, *request.Cook.Scan.Analysis.Domains);
    if (!install)
    {
        return std::unexpected(std::move(install.error()));
    }
    const auto index = IndexCatalogs(*catalogs, *install);
    if (!index)
    {
        return Fail(index.error());
    }
    auto startup = CheckStageInputs(view, *index);
    if (!startup)
    {
        return std::unexpected(std::move(startup.error()));
    }
    if (request.RenderDefaults)
    {
        if (auto valid = CheckRenderDefaults(*request.RenderDefaults, *index); !valid)
        {
            return Fail(valid.error());
        }
    }
    manifest.Entry.Install = std::move(*install);
    manifest.Entry.Startup = {
        .Window = request.Window,
        .Mappings = std::move(startup->Mappings),
        .InitialMappings = std::move(startup->InitialMappings),
        .RenderDefaults = request.RenderDefaults,
    };
    for (const auto& catalog : *catalogs)
    {
        auto bytes = EncodeCatalog(catalog);
        if (!bytes)
        {
            return std::unexpected(std::move(bytes.error()));
        }
        const auto path = CatalogPath(manifest.Entry.Catalogs.size(), catalogs->size());
        auto member =
            GeneratedMember(manifest.Entry.Root + "/" + path, path, catalog.Owner, MemberCategory::kCatalog, *bytes);
        const auto& provider = manifest.Entry.Install.Owners.at(catalog.Owner).Provider;
        manifest.CatalogHashes.emplace(catalog.Owner, member.Sha256);
        manifest.Entry.Catalogs.push_back({
            .Owner = catalog.Owner,
            .Provider = provider,
            .Path = path,
            .Size = member.Length,
            .Sha256 = member.Sha256,
        });
        inputs.Generated.emplace(member.Path, std::move(*bytes));
        manifest.Members.push_back(std::move(member));
    }
    manifest.CatalogSetHash = CatalogSetHash(manifest.Entry.Catalogs);
    if (request.Layout == Layout::kDesktop)
    {
        // 发布器在部署锁内分配实际入口修订号。
        manifest.Entry.Revision = 1;
        manifest.Entry.InputManifestHash = manifest.InputManifestHash;
    }
    auto encoded = EncodeEntry(manifest.Entry);
    if (!encoded)
    {
        return Fail(encoded.error());
    }
    if (request.Layout == Layout::kBundle)
    {
        auto member = GeneratedMember(std::string{kEntryName}, std::string{kEntryName}, "Project",
                                      MemberCategory::kEntry, *encoded);
        inputs.Generated.emplace(member.Path, std::move(*encoded));
        manifest.Members.push_back(std::move(member));
    }
    return {};
}

[[nodiscard]] ddc::Result<void> AddCandidateCopies(const StageView& view, DeploymentManifest& manifest,
                                                   PayloadInputs& inputs)
{
    std::map<ProductId, std::string_view> origins;
    std::map<std::pair<CookOwner, std::string>, std::string_view> rawOrigins;
    for (const auto& product : view.Plan.Products)
    {
        origins.emplace(product.Id, product.Source->Analysis.Key);
    }
    for (const auto& raw : view.Plan.RawMembers)
    {
        const auto& owner = view.Plan.RawOwners.at(raw.Key);
        if (!rawOrigins.emplace(std::pair{owner, AssetPathUtf8(raw.OriginalPath)}, raw.Key).second)
        {
            return Fail(raw.Key, "候选原件目标重复");
        }
    }
    for (const auto& [owner, members] : view.Candidate.Members())
    {
        const auto binding = std::ranges::find(manifest.Entry.Catalogs, owner.Id, &CatalogBinding::Provider);
        if (binding == manifest.Entry.Catalogs.end())
        {
            return Fail(owner.Id, "候选 Owner 缺少目录绑定");
        }
        for (const auto& candidate : members)
        {
            DeploymentMember member{
                .Owner = binding->Owner,
                .Length = candidate.Length,
                .Sha256 = candidate.Hash.ToHex(),
            };
            if (candidate.Purpose == "raw")
            {
                const auto origin = rawOrigins.find({owner, candidate.Path});
                if (origin == rawOrigins.end() || candidate.Id)
                {
                    return Fail(candidate.Path, "候选含未准入的原件");
                }
                member.Source = origin->second;
                member.Category = MemberCategory::kRaw;
                member.Path = RawRoot(manifest.Entry.Root) + "/" + candidate.Path;
                rawOrigins.erase(origin);
            }
            else
            {
                member.Source = candidate.Id ? std::string{origins.at(*candidate.Id)} : candidate.Path;
                member.Category = candidate.Id ? MemberCategory::kProduct : MemberCategory::kInputIndex;
                member.Path = manifest.Entry.Root + "/" + CatalogMemberPath(*binding, candidate.Path);
            }
            inputs.Copies.emplace(member.Path, view.Candidate.OwnerDirectory(owner) / Utf8Path(candidate.Path));
            manifest.Members.push_back(std::move(member));
        }
    }
    return rawOrigins.empty() ? ddc::Result<void>{} : Fail(rawOrigins.begin()->second, "候选缺少已准入原件");
}

[[nodiscard]] std::set<PhysicalFileIdentity> ProtectedSources(const StageView& view, const StageRequest& request)
{
    std::set<PhysicalFileIdentity> identities;
    const auto remember = [&](const FileRecord& file)
    {
        if (file.PhysicalIdentity)
        {
            identities.insert(*file.PhysicalIdentity);
        }
    };
    std::ranges::for_each(view.PolicyInputs, remember);
    std::ranges::for_each(view.Plan.Snapshot->ObservedFiles(), remember);
    for (const auto& raw : view.RawCandidates)
    {
        remember(raw.File);
    }
    for (const auto* source : view.Plan.Snapshot->FindSources())
    {
        for (const auto& input : source->Analysis.AuxiliaryInputs)
        {
            remember(input.File);
        }
    }
    for (const auto& product : view.Plan.Products)
    {
        std::ranges::for_each(product.Inputs, remember);
    }
    if (const auto* schema = request.Cook.Scan.Analysis.SceneSchemaInput)
    {
        remember(*schema);
    }
    return identities;
}

[[nodiscard]] ddc::Result<IdentifiedFile> ReadSupportSource(const fs::path& path, std::uint64_t limit)
{
    const auto directory = StageDirectory::Open(path.parent_path());
    if (!directory)
    {
        return std::unexpected(directory.error());
    }
    auto file = directory->Reader().ReadIdentifiedFile(PathName(path.filename()), limit);
    if (!file)
    {
        return Fail(file.error());
    }
    return std::move(*file);
}

[[nodiscard]] ddc::Result<IdentifiedFile> ReadSupportSource(const SupportSource& source, std::uint64_t limit)
{
    if (!source.Framework)
    {
        return ReadSupportSource(source.Path, limit);
    }
    auto file = source.Framework->ReadIdentifiedFile(source.Member, limit);
    if (!file)
    {
        return Fail(file.error());
    }
    return std::move(*file);
}

struct FrameworkInputs
{
    std::vector<NativeFrameworkLayout> Layouts;
    std::vector<SupportFile> Files;
    std::map<std::string, StageDirectory, std::less<>> Roots;
};

[[nodiscard]] ddc::Result<FrameworkInputs> CollectFrameworks(const StageRequest& request)
{
    FrameworkInputs inputs;
    for (const auto& source : request.NativeFrameworks)
    {
        const auto root = StageDirectory::Open(source.Source);
        if (!root)
        {
            return std::unexpected(root.error());
        }
        auto framework = ScanNativeFramework(*root, source.Path);
        if (!framework)
        {
            return std::unexpected(std::move(framework.error()));
        }
        if (!inputs.Roots.emplace(source.Path, *root).second)
        {
            return Fail(source.Path, "原生 Framework 目标名称重复");
        }
        for (const auto& file : framework->Files)
        {
            inputs.Files.push_back({
                .Source = root->Path() / Utf8Path(file),
                .Owner = "Project",
                .Category = MemberCategory::kSupportLibrary,
                .Path = source.Path + "/" + file,
                .Native = true,
            });
        }
        inputs.Layouts.push_back(std::move(framework->Layout));
    }
    std::ranges::sort(inputs.Layouts, {}, &NativeFrameworkLayout::Path);
    std::ranges::sort(inputs.Files, {}, &SupportFile::Path);
    return inputs;
}

[[nodiscard]] ddc::Result<void> AddSupportFiles(const StageView& view, const StageRequest& request,
                                                DeploymentManifest& manifest, PayloadInputs& inputs)
{
    if (request.SupportFiles.empty() && request.NativeFrameworks.empty())
    {
        return {};
    }
    auto frameworks = CollectFrameworks(request);
    if (!frameworks)
    {
        return std::unexpected(std::move(frameworks.error()));
    }
    manifest.NativeFrameworks = std::move(frameworks->Layouts);
    inputs.FrameworkRoots = std::move(frameworks->Roots);
    const auto protectedSources = ProtectedSources(view, request);
    const std::array groups{
        std::span<const SupportFile>{request.SupportFiles},
        std::span<const SupportFile>{frameworks->Files},
    };
    for (const auto& support : groups | std::views::join)
    {
        const auto key = MemberKey(support.Path);
        if (!key || ReservedSupportPath(*key) || !IsSupportCategory(support.Category) || support.Owner.empty())
        {
            return Fail(support.Path, "支持文件缺少 Owner、角色或合法的独立目标名", support.Source);
        }
        std::error_code error;
        const auto sourcePath = fs::absolute(support.Source, error).lexically_normal();
        if (error || !sourcePath.has_filename())
        {
            return Fail(support.Path, "支持文件来源无效", support.Source);
        }
        auto bound = SupportSource{.Path = sourcePath};
        if (const auto* framework = FindNativeFramework(manifest.NativeFrameworks, support.Path))
        {
            bound.Framework = inputs.FrameworkRoots.at(framework->Path).Reader();
            bound.Member = FrameworkMember(support.Path, framework->Path);
        }
        const auto file = ReadSupportSource(bound, request.Cook.Cache.MaxResultBytes);
        if (!file)
        {
            return std::unexpected(file.error());
        }
        if (protectedSources.contains(file->Identity))
        {
            return Fail(support.Path, "支持文件来源是本轮 Cook 策略或受管输入", sourcePath);
        }
        auto member =
            GeneratedMember(support.Path, PathName(sourcePath), support.Owner, support.Category, file->Content);
        member.Native = support.Native;
        bound.Identity = file->Identity;
        inputs.Support.emplace(member.Path, std::move(bound));
        manifest.Members.push_back(std::move(member));
    }
    return {};
}

[[nodiscard]] ddc::Result<Bytes> ReadCopy(const SupportSource& source, const DeploymentMember& member)
{
    auto file = ReadSupportSource(source, member.Length);
    if (!file)
    {
        return std::unexpected(file.error());
    }
    if (file->Identity != source.Identity || file->Content.size() != member.Length ||
        ddc::HashBytes(file->Content).ToHex() != member.Sha256)
    {
        return Fail(member.Path, "支持文件物理身份、长度或摘要已改变", source.Path);
    }
    return std::move(file->Content);
}

[[nodiscard]] ddc::Result<void> WritePayload(const StageDirectory& work, const StageDirectory& payload,
                                             const DeploymentManifest& manifest, const PayloadInputs& inputs)
{
    for (const auto& member : manifest.Members)
    {
        if (const auto generated = inputs.Generated.find(member.Path); generated != inputs.Generated.end())
        {
            if (auto result = payload.Write(member.Path, generated->second); !result)
            {
                return result;
            }
        }
        else
        {
            const auto bytes =
                IsSupportCategory(member.Category)
                    ? ReadCopy(inputs.Support.at(member.Path), member)
                    : ReadVerified(work.Reader(),
                                   PathName(inputs.Copies.at(member.Path).lexically_relative(work.Path())),
                                   member.Length, member.Sha256);
            if (!bytes)
            {
                return std::unexpected(bytes.error());
            }
            if (auto result = payload.Write(member.Path, *bytes, member.Category == MemberCategory::kBinary); !result)
            {
                return result;
            }
        }
    }
    return {};
}

[[nodiscard]] ddc::Result<Bytes> ReadInputEvidence(const Source& work, const fs::path& root, const StageView& view)
{
    const auto hash = view.Candidate.InputManifestHash().ToHex();
    const auto& path = view.Candidate.InputManifest();
    const auto name = PathName(path.lexically_relative(root));
    if (name != "InputManifests/" + hash + "/manifest.json")
    {
        return Fail("inputs", "本轮 Cook 输入证据不属于暂存根", path);
    }
    auto bytes = work.Read(name, kMaxDeploymentBytes);
    if (!bytes || ddc::HashBytes(*bytes).ToHex() != hash)
    {
        return Fail(name, "本轮 Cook 输入证据无法重读或摘要不一致", path);
    }
    // 候选证据的 UTF-8 字节已按 Cook 交接摘要核对。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    const auto evidence = Json::parse(text, nullptr, false);
    if (!evidence.is_object() || !evidence.contains("tasks") || !evidence.at("tasks").is_array() ||
        !CheckDeploymentBound(DeploymentBound::kRecords, evidence.at("tasks").size(), "tasks"))
    {
        return Fail(name, "本轮 Cook 输入证据的产品列表无效");
    }
    std::map<ProductKey, const BoundProduct*> products;
    for (const auto& product : view.Products)
    {
        products.emplace(ProductKey{.Asset = FormatAssetId(product.Id.Asset), .SubId = product.Id.SubId}, &product);
    }
    for (const auto& task : evidence.at("tasks"))
    {
        if (!task.is_array() || task.empty() || !task.front().is_array())
        {
            return Fail(name, "本轮 Cook 输入证据缺少任务描述");
        }
        const auto& member = task.front();
        if (member.size() == 6)
        {
            // 包级索引与原件没有 ProductId，各自在物理清单复核。
            continue;
        }
        if (member.size() != 8 || task.size() != 3 || !member.at(6).is_string() || !member.at(7).is_number_unsigned() ||
            member.at(7).get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max())
        {
            return Fail(name, "本轮 Cook 输入证据缺少产品身份");
        }
        const auto found =
            products.find({.Asset = member.at(6).get<std::string>(), .SubId = member.at(7).get<std::uint32_t>()});
        if (found == products.end())
        {
            return Fail(name, "本轮 Cook 输入证据包含额外或重复产品");
        }
        const auto& product = *found->second;
        const auto expected = Json::array({
            std::to_underlying(product.Owner.Domain),
            product.Owner.Id,
            product.Member,
            product.Purpose,
            product.Length,
            product.Hash.ToHex(),
            found->first.Asset,
            found->first.SubId,
        });
        auto original = Json::object();
        for (const auto& input : product.OriginalInputs)
        {
            original.emplace(input.Name, input.Hash.ToHex());
        }
        if (member != expected || task.at(1) != product.BuildKey.ToHex() || task.at(2) != original)
        {
            return Fail(product.Member, "本轮 Cook 输入证据的键、来源或产品字节不一致");
        }
        products.erase(found);
    }
    if (!products.empty())
    {
        return Fail(name, "本轮 Cook 输入证据缺少产品");
    }
    return std::move(*bytes);
}

[[nodiscard]] ddc::Result<void> Revalidate(const StageView& view, const StageRequest& request,
                                           const DeploymentManifest& manifest, const PayloadInputs& inputs,
                                           const std::function<ddc::Result<void>()>& beforeFrameworkReopen = {})
{
    if (auto current = view.Session.Revalidate(view.Plan, view.PolicyInputs); !current)
    {
        return Fail(current.error().Location, current.error().Reason);
    }
    if (!inputs.Support.empty())
    {
        // 普通原件即使未获准入，其物理身份也不能在支持文件复制期间改变。
        for (const auto& raw : view.RawCandidates)
        {
            if (auto verified = VerifyAssetInput(raw.File); !verified)
            {
                return Fail(raw.File.Key, verified.error().Reason);
            }
        }
    }
    if (std::ranges::any_of(view.Products, [](const BoundProduct& product)
                            { return product.Kind == AssetKind::kMesh || product.Kind == AssetKind::kTexture; }))
    {
        const auto& expected = request.Cook.Forge;
        const auto forge = LoadForgeTools(expected.AssetTool, expected.Converter, expected.Patch);
        if (!forge || forge->Fingerprint != expected.Fingerprint)
        {
            return Fail("tools", "Stage 期间 Forge 工具原件发生变化");
        }
    }
    for (const auto& member : manifest.Members)
    {
        if (IsSupportCategory(member.Category))
        {
            const auto source = inputs.Support.find(member.Path);
            if (source == inputs.Support.end())
            {
                return Fail(member.Path, "支持成员不属于本轮请求");
            }
            if (const auto verified = ReadCopy(source->second, member); !verified)
            {
                return std::unexpected(verified.error());
            }
        }
    }
    if (!request.NativeFrameworks.empty())
    {
        if (beforeFrameworkReopen)
        {
            if (auto ready = beforeFrameworkReopen(); !ready)
            {
                return ready;
            }
        }
        const auto current = CollectFrameworks(request);
        if (!current)
        {
            return std::unexpected(current.error());
        }
        auto members =
            manifest.Members |
            std::views::filter([&](const DeploymentMember& member)
                               { return FindNativeFramework(manifest.NativeFrameworks, member.Path) != nullptr; });
        if (current->Layouts != manifest.NativeFrameworks ||
            !std::ranges::equal(current->Files, members, {}, &SupportFile::Path, &DeploymentMember::Path))
        {
            return Fail("nativeFrameworks", "原生 Framework 在批次构建期间发生变化");
        }
        // 文件字节和重开的目录清单必须属于同一个物理 Framework 根。
        for (const auto& [name, reopened] : current->Roots)
        {
            const auto bound = inputs.FrameworkRoots.find(name);
            if (bound == inputs.FrameworkRoots.end())
            {
                return Fail(name, "原生 Framework 根不属于已读取的支持文件", reopened.Path());
            }
            const auto prior = bound->second.Identity();
            const auto physical = reopened.Identity();
            if (!prior || !physical || *prior != *physical)
            {
                return Fail(name, "原生 Framework 源目录的物理身份已改变", reopened.Path());
            }
        }
    }
    return {};
}
} // namespace

ddc::Result<StageReceipt> PrepareBatch(const StageView& view, const StageRequest& request)
{
    if (!IsReleaseSegment(request.Batch) || request.WorkRoot.empty() || !view.Plan.Snapshot ||
        view.Plan.Snapshot->AnalysisTarget() != request.Cook.Settings.Target || request.Strategy != view.Plan.Mode)
    {
        return Fail("request", "Stage 身份、批次、工作根或 Cook 策略无效");
    }
    std::error_code error;
    const auto root = fs::weakly_canonical(request.WorkRoot, error);
    if (error || root != view.Candidate.Directory().parent_path())
    {
        return Fail("root", "Stage 工作根必须与本轮 Cook 暂存根一致", request.WorkRoot);
    }
    if (auto verified = view.Candidate.Verify(); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    const auto source = StageDirectory::Open(root);
    if (!source)
    {
        return std::unexpected(source.error());
    }
    const auto evidence = ReadInputEvidence(source->Reader(), root, view);
    if (!evidence)
    {
        return std::unexpected(evidence.error());
    }
    const auto batchPath = root / Utf8Path(BatchesPath(request.Batch));
    DeploymentManifest manifest{
        .Identity = request.Identity,
        .Batch = request.Batch,
        .PayloadRoot = batchPath / kPayload,
        .Layout = request.Layout,
        .Strategy = request.Strategy,
        .Entry = {.Identity = request.Identity, .Root = StageCompiledRoot(request.Layout, request.Batch)},
        .InputManifestHash = ddc::HashBytes(*evidence).ToHex(),
        .InputManifestLength = evidence->size(),
        .RawDecisions = view.Plan.RawDecisions,
    };
    PayloadInputs inputs;
    if (auto result = AddCatalogs(request, view, manifest, inputs); !result)
    {
        return std::unexpected(std::move(result.error()));
    }
    if (auto result = AddCandidateCopies(view, manifest, inputs); !result)
    {
        return std::unexpected(std::move(result.error()));
    }
    if (auto result = AddSupportFiles(view, request, manifest, inputs); !result)
    {
        return std::unexpected(std::move(result.error()));
    }
    std::ranges::sort(manifest.Members, {}, &DeploymentMember::Path);
    const auto encoded = EncodeDeploymentManifest(manifest);
    if (!encoded)
    {
        return std::unexpected(encoded.error());
    }

    const auto batch = source->Bind(BatchesPath(request.Batch), StageDirectoryMode::kCreateExclusive);
    if (!batch)
    {
        return std::unexpected(batch.error());
    }
    const auto payload = batch->Bind(kPayload, StageDirectoryMode::kCreateExclusive);
    if (!payload)
    {
        return std::unexpected(payload.error());
    }
    if (auto written = WritePayload(*source, *payload, manifest, inputs); !written)
    {
        return std::unexpected(std::move(written.error()));
    }
    if (auto checked = VerifyPayload(*payload, manifest); !checked)
    {
        return std::unexpected(std::move(checked.error()));
    }
    if (auto written = batch->Write(kBatchEvidenceName, *evidence); !written)
    {
        return std::unexpected(std::move(written.error()));
    }
    if (auto checked =
            ReadVerified(batch->Reader(), kBatchEvidenceName, manifest.InputManifestLength, manifest.InputManifestHash);
        !checked)
    {
        return std::unexpected(std::move(checked.error()));
    }
    if (auto verified = Revalidate(view, request, manifest, inputs); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    if (auto written = batch->Write(kTemporaryManifest, *encoded); !written)
    {
        return std::unexpected(std::move(written.error()));
    }
    const auto hash = ddc::HashBytes(*encoded);
    if (auto checked = ReadVerified(batch->Reader(), kTemporaryManifest, encoded->size(), hash.ToHex()); !checked)
    {
        return std::unexpected(std::move(checked.error()));
    }
    auto committed = batch->Rename(kTemporaryManifest, kDeploymentManifestName);
    if (!committed)
    {
        return std::unexpected(std::move(committed.error()));
    }
    if (!committed->Durable)
    {
        return Fail(kDeploymentManifestName, "批次描述已切换但持久化待核对", batchPath);
    }
    return StageReceipt{
        .Identity = request.Identity,
        .Batch = request.Batch,
        .ManifestPath = batchPath / kDeploymentManifestName,
        .ManifestHash = hash,
    };
}

ddc::Result<PreparedBatch> OpenBatch(const StageReceipt& receipt, const deployment::Identity& identity,
                                     std::string_view expectedBatch)
{
    if (!IsReleaseSegment(expectedBatch) || receipt.Batch != expectedBatch || receipt.Identity != identity)
    {
        return Fail("receipt", "本轮回执的身份或批次不匹配");
    }
    const auto& path = receipt.ManifestPath;
    const auto batchPath = path.parent_path();
    if (!path.is_absolute() || path.lexically_normal() != path || path.filename() != kDeploymentManifestName ||
        batchPath.filename() != expectedBatch || batchPath.parent_path().filename() != kBatchDirectory)
    {
        return Fail("receipt.path", "回执描述路径不在本轮专属批次内", path);
    }
    const auto work = StageDirectory::Open(batchPath.parent_path().parent_path());
    if (!work)
    {
        return std::unexpected(work.error());
    }
    const auto batch = work->Bind(BatchesPath(expectedBatch));
    if (!batch)
    {
        return std::unexpected(batch.error());
    }
    const auto encoded = batch->Reader().Read(kDeploymentManifestName, kMaxDeploymentBytes);
    if (!encoded || ddc::HashBytes(*encoded) != receipt.ManifestHash)
    {
        return Fail("receipt.sha256", "回执描述缺失或摘要不一致", path);
    }
    auto manifest = DecodeDeploymentManifest(*encoded, identity);
    if (!manifest)
    {
        return std::unexpected(std::move(manifest.error()));
    }
    if (manifest->Batch != expectedBatch || manifest->PayloadRoot != batchPath / kPayload)
    {
        return Fail("payload", "描述没有绑定本轮专属载荷根", manifest->PayloadRoot);
    }
    if (auto evidence = ReadVerified(batch->Reader(), kBatchEvidenceName, manifest->InputManifestLength,
                                     manifest->InputManifestHash);
        !evidence)
    {
        return std::unexpected(std::move(evidence.error()));
    }
    auto payload = batch->Bind(kPayload);
    if (!payload)
    {
        return std::unexpected(payload.error());
    }
    auto view = VerifyPayload(*payload, *manifest);
    if (!view)
    {
        return std::unexpected(std::move(view.error()));
    }
    auto entry = manifest->Entry;
    return PreparedBatch{
        .Manifest = std::move(*manifest),
        .ManifestHash = receipt.ManifestHash,
        .Entry = std::move(entry),
        .PayloadRoot = batchPath / kPayload,
        .Payload = payload->Reader(),
        .Evidence = batch->Reader(),
        .Deployment = std::move(*view),
    };
}

ddc::Result<void> VerifyPreparedBatch(const PreparedBatch& batch)
{
    const auto payload = StageDirectory::FromSource(batch.PayloadRoot, batch.Payload);
    if (!payload)
    {
        return std::unexpected(payload.error());
    }
    const auto entry = EncodeEntry(batch.Entry);
    const auto expected = EncodeEntry(batch.Manifest.Entry);
    if (!entry || !expected || *entry != *expected)
    {
        return Fail(kEntryName, "运行时入口不属于已打开的批次");
    }
    const auto manifest = EncodeDeploymentManifest(batch.Manifest);
    const auto disk = batch.Evidence.Read(kDeploymentManifestName, kMaxDeploymentBytes);
    if (!manifest || !disk || ddc::HashBytes(*disk) != batch.ManifestHash || *disk != *manifest)
    {
        return Fail(kDeploymentManifestName, "已打开批次的描述字节发生变化", batch.PayloadRoot);
    }
    if (const auto evidence = ReadVerified(batch.Evidence, kBatchEvidenceName, batch.Manifest.InputManifestLength,
                                           batch.Manifest.InputManifestHash);
        !evidence)
    {
        return std::unexpected(evidence.error());
    }
    if (auto verified = VerifyPayload(*payload, batch.Manifest); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    return {};
}

ddc::Result<void> RevalidateStageInputs(const StageView& view, const PreparedBatch& batch, const StageRequest* request,
                                        const std::function<ddc::Result<void>()>& beforeFrameworkReopen)
{
    if (auto verified = view.Candidate.Verify(); !verified)
    {
        return verified;
    }
    if (batch.Manifest.InputManifestHash != view.Candidate.InputManifestHash().ToHex())
    {
        return Fail(kBatchEvidenceName, "批次证据不属于本轮 Cook");
    }
    if (request == nullptr)
    {
        if (auto current = view.Session.Revalidate(view.Plan, view.PolicyInputs); !current)
        {
            return Fail(current.error().Location, current.error().Reason);
        }
        return {};
    }
    auto manifest = DeploymentManifest{};
    auto inputs = PayloadInputs{};
    if (auto support = AddSupportFiles(view, *request, manifest, inputs); !support)
    {
        return support;
    }
    const auto expectedSupports = std::ranges::count_if(batch.Manifest.Members, [](const DeploymentMember& member)
                                                        { return IsSupportCategory(member.Category); });
    if (!std::cmp_equal(expectedSupports, inputs.Support.size()))
    {
        return Fail("supportFiles", "支持文件的成员集合已改变");
    }
    return Revalidate(view, *request, batch.Manifest, inputs, beforeFrameworkReopen);
}

ddc::Result<Bytes> ReadStageMember(const Source& source, const DeploymentMember& member)
{
    return ReadVerified(source, member.Path, member.Length, member.Sha256);
}

ddc::Result<PhysicalFileStamp> VerifyStageMember(const Source& source, const DeploymentMember& member,
                                                 std::string_view relativePath)
{
    const auto file = source.ReadStampedFile(relativePath, member.Length);
    if (!file)
    {
        return Fail(file.error());
    }
    if (!MatchesContent(file->Content, member.Length, member.Sha256))
    {
        return Fail(member.Path, "成员重读长度或摘要不一致", {}, ddc::ErrorCode::kCorrupt);
    }
    return file->Stamp;
}
} // namespace pg::build
