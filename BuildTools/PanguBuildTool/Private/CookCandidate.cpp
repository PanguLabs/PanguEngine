#include "CookCandidate.h"

#include "BuiltinBuilder.h"
#include "BuiltinRecipes.h"
#include "MappingIdentity.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <DerivedDataCache.h>
#include <DerivedDataKey.h>
#include <InputMapping.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#ifdef __APPLE__
#include <cstdio>
#endif
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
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
namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr std::string_view kIndex = "Input/index.json";
constexpr std::string_view kManifestFile = "manifest.json";

[[nodiscard]] std::unexpected<ddc::Error> Fail(const fs::path& path, std::string reason,
                                               ddc::ErrorCode code = ddc::ErrorCode::kInvalid)
{
    return std::unexpected(
        ddc::Error{.Stage = ddc::ErrorStage::kValidate, .Path = path, .Reason = std::move(reason), .Code = code});
}

[[nodiscard]] std::span<const std::byte> AsBytes(std::string_view text) { return std::as_bytes(std::span(text)); }

[[nodiscard]] fs::path Utf8Path(std::string_view path) { return {std::u8string(path.begin(), path.end())}; }

[[nodiscard]] bool ValidMember(std::string_view key)
{
    if (key.empty() || key.contains('\\') || key.contains("//") || key.contains('\0') ||
        !asset::detail::IsValidUtf8(key))
    {
        return false;
    }
    const auto path = Utf8Path(key);
    return !path.has_root_path() && path == path.lexically_normal() && AssetPathUtf8(path) == key &&
           HasPortableAssetPath(path);
}

[[nodiscard]] ddc::Result<fs::path> CreatePrivateDirectory(const fs::path& scratch)
{
    if (scratch.empty())
    {
        return Fail(scratch, "缺少候选暂存根");
    }
    std::error_code error;
    fs::create_directories(scratch, error);
    const auto root = error ? fs::path{} : fs::canonical(scratch, error);
    if (error)
    {
        return Fail(scratch, error.message(), ddc::ErrorCode::kIo);
    }
    static std::atomic<std::uint64_t> next{};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    constexpr int kAttempts = 32;
    for (int attempt = 0; attempt < kAttempts; ++attempt)
    {
        auto path = root / ("candidate-" + std::to_string(stamp) + "-" + std::to_string(next++));
        if (fs::create_directory(path, error))
        {
            return path;
        }
        if (error)
        {
            return Fail(path, error.message(), ddc::ErrorCode::kIo);
        }
    }
    return Fail(root, "无法分配独占候选目录", ddc::ErrorCode::kConflict);
}

[[nodiscard]] ddc::Result<void> VerifyFile(const fs::path& path, std::uint64_t length, const ddc::ContentHash& hash)
{
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || error || fs::file_size(path, error) != length ||
        error || length > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
    {
        return Fail(path, "候选成员类型或长度不一致");
    }
    std::ifstream stream(path, std::ios::binary);
    ddc::Bytes bytes(static_cast<std::size_t>(length));
    // 文件流使用 char 访问字节缓冲。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length)) ||
        stream.peek() != std::char_traits<char>::eof() || ddc::HashBytes(bytes) != hash)
    {
        return Fail(path, "候选成员重读摘要不一致");
    }
    return {};
}

[[nodiscard]] ddc::Result<void> WriteFile(const fs::path& path, std::span<const std::byte> bytes)
{
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (error || fs::canonical(path.parent_path(), error) != path.parent_path() || error ||
        bytes.size() > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
    {
        return Fail(path, "无法创建候选成员目录或成员长度超限", ddc::ErrorCode::kIo);
    }
#ifdef __APPLE__
    // 系统 libc++ 尚未提供 noreplace，使用 C 库的独占创建模式。
    std::unique_ptr<std::FILE, decltype(&std::fclose)> stream(std::fopen(path.c_str(), "wbx"), &std::fclose);
    if (!stream)
    {
        return Fail(path, "候选成员独占创建失败", ddc::ErrorCode::kIo);
    }
    const auto written = std::fwrite(bytes.data(), 1, bytes.size(), stream.get());
    if (std::fclose(stream.release()) != 0 || written != bytes.size())
#else
    // 标准库的 openmode 是位掩码。
    // NOLINTNEXTLINE(bugprone-signed-bitwise)
    std::ofstream stream(path, std::ios::binary | std::ios::noreplace);
    // 文件流使用 char 访问字节缓冲。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    stream.close();
    if (!stream)
#endif
    {
        return Fail(path, "候选成员写入失败", ddc::ErrorCode::kIo);
    }
    return {};
}

[[nodiscard]] Json Digests(std::span<const ddc::InputDigest> inputs)
{
    auto result = Json::object();
    for (const auto& input : inputs)
    {
        result.emplace(input.Name, input.Hash.ToHex());
    }
    return result;
}

[[nodiscard]] Json Describe(const CookOwner& owner, const CandidateMember& member)
{
    auto record = Json::array(
        {std::to_underlying(owner.Domain), owner.Id, member.Path, member.Purpose, member.Length, member.Hash.ToHex()});
    if (member.Id)
    {
        record.push_back(FormatAssetId(member.Id->Asset));
        record.push_back(member.Id->SubId);
    }
    return record;
}

[[nodiscard]] ddc::Result<std::optional<ddc::BuildKey>> ValidateIndex(const CookPlan& plan,
                                                                      std::span<const BoundProduct> products,
                                                                      const std::optional<ddc::Bytes>& index,
                                                                      const std::optional<ddc::BuildKey>& key)
{
    std::vector<BoundProduct> mappings;
    for (const auto& product : products)
    {
        if (product.Kind == AssetKind::kInputMapping)
        {
            mappings.push_back(product);
        }
    }
    if (!index)
    {
        if (!mappings.empty() || !plan.InitialMappings.empty() || key)
        {
            return Fail({}, "候选缺少包级输入索引");
        }
        return std::nullopt;
    }
    std::vector<input::MappingActivation> initial;
    for (const auto& mapping : plan.InitialMappings)
    {
        const auto id = input::content::ParseMappingId(FormatAssetId(mapping.Id.Asset));
        if (!id || mapping.Id.SubId != 0)
        {
            return Fail({}, "候选索引包含无效的激活项");
        }
        initial.push_back({.Id = *id, .Priority = mapping.Priority});
    }
    const auto task = MakeIndexTask(mappings, initial);
    if (!task)
    {
        return Fail({}, task.error().Reason);
    }
    const auto request = DescribeTask(*task);
    if (!request)
    {
        return std::unexpected(request.error());
    }
    if (const auto verified = ValidateRecipe(*task, *index); !verified || (key && *key != request->Key))
    {
        return Fail({}, verified ? "候选索引构建键不一致" : verified.error().Reason);
    }
    return request->Key;
}

[[nodiscard]] ddc::Result<void> WriteVerified(const fs::path& path, std::span<const std::byte> bytes,
                                              const ddc::ContentHash& digest, const CandidateInputs& evidence)
{
    if (auto written = WriteFile(path, bytes); !written)
    {
        return written;
    }
    if (evidence.AfterWrite)
    {
        if (auto injected = evidence.AfterWrite(path); !injected)
        {
            return injected;
        }
    }
    return VerifyFile(path, bytes.size(), digest);
}

[[nodiscard]] ddc::Result<fs::path> SaveManifest(const fs::path& candidate, std::string_view text,
                                                 const ddc::ContentHash& digest, const CandidateInputs& evidence)
{
    const auto manifests = candidate.parent_path() / "InputManifests";
    std::error_code error;
    fs::create_directories(manifests, error);
    if (error || fs::canonical(manifests, error) != manifests || error)
    {
        return Fail(manifests, "无法创建输入清单库", ddc::ErrorCode::kIo);
    }

    const auto destination = manifests / digest.ToHex();
    auto path = destination / kManifestFile;
    if (fs::is_directory(fs::symlink_status(destination, error)) && fs::canonical(destination, error) == destination &&
        !error && VerifyFile(path, text.size(), digest))
    {
        return path;
    }

    const auto staged = candidate / "manifest" / kManifestFile;
    if (auto written = WriteVerified(staged, AsBytes(text), digest, evidence); !written)
    {
        return std::unexpected(std::move(written.error()));
    }

    if (!fs::exists(destination, error) && !error)
    {
        // 首次发布原子移动完整目录。并发写入时继续检查先发布的内容。
        fs::rename(staged.parent_path(), destination, error);
        if (!error)
        {
            return path;
        }
    }
    if (!fs::is_directory(fs::symlink_status(destination, error)) || error ||
        fs::canonical(destination, error) != destination || error)
    {
        return Fail(destination, "无法发布输入清单目录", ddc::ErrorCode::kIo);
    }

    if (!VerifyFile(path, text.size(), digest))
    {
        // 仅替换损坏或缺失的清单文件，保留同摘要目录内的其他条目。
        fs::rename(staged, path, error);
        if (error && !VerifyFile(path, text.size(), digest))
        {
            return Fail(path, error.message(), ddc::ErrorCode::kIo);
        }
    }
    if (auto verified = VerifyFile(path, text.size(), digest); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    fs::remove(staged, error);
    if (!error)
    {
        fs::remove(staged.parent_path(), error);
    }
    if (error)
    {
        return Fail(staged, error.message(), ddc::ErrorCode::kIo);
    }
    return path;
}
} // namespace

struct Candidate::State
{
    explicit State(fs::path directory)
        : Root(std::move(directory))
    {
    }
    ~State()
    {
        std::error_code error;
        if (Owned)
        {
            fs::remove_all(Root, error);
        }
    }
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;

    fs::path Root;
    MemberTable Table;
    std::map<CookOwner, fs::path> Owners;
    fs::path Manifest;
    std::uint64_t ManifestLength{};
    ddc::ContentHash ManifestHash;
    ddc::ContentHash Content;
    bool Owned{true};
};

Candidate::Candidate(std::unique_ptr<State> state)
    : Data(std::move(state))
{
}
Candidate::Candidate(Candidate&&) noexcept = default;
Candidate& Candidate::operator=(Candidate&&) noexcept = default;
Candidate::~Candidate() = default;

const fs::path& Candidate::Directory() const { return Data->Root; }
const Candidate::MemberTable& Candidate::Members() const { return Data->Table; }
const fs::path& Candidate::OwnerDirectory(const CookOwner& owner) const { return Data->Owners.at(owner); }
const fs::path& Candidate::InputManifest() const { return Data->Manifest; }
const ddc::ContentHash& Candidate::ContentHash() const { return Data->Content; }
const ddc::ContentHash& Candidate::InputManifestHash() const { return Data->ManifestHash; }

void Candidate::Release() { Data->Owned = false; }

ddc::Result<void> Candidate::Verify() const
{
    std::error_code error;
    if (fs::canonical(Data->Root, error) != Data->Root || error)
    {
        return Fail(Data->Root, "候选目录身份变化");
    }
    std::map<fs::path, const CandidateMember*> expected;
    std::set<fs::path> directories;
    for (const auto& [owner, members] : Data->Table)
    {
        for (const auto& member : members)
        {
            const auto path = OwnerDirectory(owner) / Utf8Path(member.Path);
            expected.emplace(path, &member);
            for (auto parent = path.parent_path(); parent != Data->Root; parent = parent.parent_path())
            {
                directories.insert(parent);
            }
        }
    }
    for (fs::recursive_directory_iterator iter(Data->Root, error), end; iter != end && !error; iter.increment(error))
    {
        const auto& path = iter->path();
        const auto status = iter->symlink_status(error);
        if (!error && fs::is_directory(status) && directories.erase(path) == 1U && fs::canonical(path, error) == path &&
            !error)
        {
            continue;
        }
        const auto entry = expected.find(path);
        if (error || !fs::is_regular_file(status) || entry == expected.end() || fs::hard_link_count(path, error) != 1 ||
            error)
        {
            return Fail(path, "候选含多余成员、物理别名或越界链接");
        }
        const auto& member = *entry->second;
        if (auto verified = VerifyFile(path, member.Length, member.Hash); !verified)
        {
            return verified;
        }
        expected.erase(entry);
    }
    if (error || !expected.empty() || !directories.empty())
    {
        return Fail(Data->Root, "候选成员不完整");
    }
    if (fs::canonical(Data->Manifest, error) != Data->Manifest || error)
    {
        return Fail(Data->Manifest, "候选输入清单路径身份变化");
    }
    return VerifyFile(Data->Manifest, Data->ManifestLength, Data->ManifestHash);
}

ddc::Result<Candidate> Materialize(const CookPlan& plan, std::span<const BoundProduct> products,
                                   const std::optional<ddc::Bytes>& index, const fs::path& scratch)
{
    return Materialize(plan, products, index, scratch, {});
}

ddc::Result<Candidate> Materialize(const CookPlan& plan, std::span<const BoundProduct> products,
                                   const std::optional<ddc::Bytes>& index, const fs::path& scratch,
                                   const CandidateInputs& evidence)
{
    if (!plan.Snapshot || !plan.Snapshot->ReferencesChecked() || products.size() != plan.Products.size())
    {
        return Fail(scratch, "候选产品集合与 Cook 计划不一致");
    }
    if (std::ranges::any_of(products, [&](const BoundProduct& product) { return product.Snapshot != plan.Snapshot; }))
    {
        return Fail(scratch, "候选产品未绑定到当前 Cook 计划的 Registry 快照");
    }
    std::map<ProductId, const PlannedProduct*> planned;
    for (const auto& product : plan.Products)
    {
        if (product.Source == nullptr || !planned.emplace(product.Id, &product).second)
        {
            return Fail(scratch, "候选计划含重复产品或缺少来源");
        }
    }
    const auto indexKey = ValidateIndex(plan, products, index, evidence.IndexKey);
    if (!indexKey)
    {
        return std::unexpected(indexKey.error());
    }
    auto directory = CreatePrivateDirectory(scratch);
    if (!directory)
    {
        return std::unexpected(std::move(directory.error()));
    }
    Candidate candidate(std::make_unique<Candidate::State>(std::move(*directory)));
    auto& state = *candidate.Data;
    std::map<CookOwner, std::set<std::u32string>> paths;
    auto contents = Json::array();
    auto tasks = Json::array();
    const auto add = [&](const CookOwner& owner, CandidateMember member,
                         std::span<const std::byte> bytes) -> ddc::Result<void>
    {
        if (!ValidMember(member.Path) || !paths[owner].insert(FoldAssetPath(Utf8Path(member.Path))).second ||
            member.Length != bytes.size() || member.Hash != ddc::HashBytes(bytes))
        {
            return Fail({}, "候选成员路径、长度或摘要不一致");
        }
        const auto folder =
            state.Owners.try_emplace(owner, state.Root / ("Owner-" + std::to_string(state.Owners.size()))).first;
        const auto destination = folder->second / Utf8Path(member.Path);
        if (auto written = WriteVerified(destination, bytes, member.Hash, evidence); !written)
        {
            return written;
        }
        contents.push_back(Describe(owner, member));
        state.Table[owner].push_back(std::move(member));
        return {};
    };

    std::vector<const BoundProduct*> ordered;
    ordered.reserve(products.size());
    for (const auto& product : products)
    {
        ordered.push_back(&product);
    }
    std::ranges::sort(ordered, {}, &BoundProduct::Id);
    for (const auto* product : ordered)
    {
        const auto match = planned.find(product->Id);
        if (match == planned.end())
        {
            return Fail({}, "候选包含额外或重复产品");
        }
        const auto& expected = *match->second;
        const auto files = plan.Snapshot->FindFile(expected.Source->Analysis.Key);
        if (files.size() != 1U || product->Kind != expected.Kind || product->Owner != expected.Owner ||
            product->Purpose != "main" || product->References != expected.References ||
            product->Member != BuildProductMember(expected.Kind, expected.Id, *files.front()))
        {
            return Fail({}, "候选产品归属、路径或引用与计划不一致");
        }
        const CandidateMember member{
            .Id = product->Id,
            .Path = product->Member,
            .Purpose = product->Purpose,
            .Length = product->Length,
            .Hash = product->Hash,
        };
        if (auto added = add(expected.Owner, member, product->Bytes); !added)
        {
            return std::unexpected(std::move(added.error()));
        }
        tasks.push_back(Json::array(
            {Describe(expected.Owner, member), product->BuildKey.ToHex(), Digests(product->OriginalInputs)}));
        planned.erase(match);
    }

    std::set<std::array<std::uint64_t, 3>> rawFiles;
    for (const auto& file : plan.RawMembers)
    {
        const auto owner = plan.RawOwners.find(file.Key);
        if (owner == plan.RawOwners.end() || !file.PhysicalIdentity || !rawFiles.insert(*file.PhysicalIdentity).second)
        {
            return Fail({}, "原样成员归属不明或物理重复");
        }
        auto bytes = ReadAssetInput(file);
        if (!bytes)
        {
            return Fail({}, bytes.error().Reason);
        }
        const auto span = AsBytes(*bytes);
        const CandidateMember member{
            .Path = AssetPathUtf8(file.OriginalPath),
            .Purpose = "raw",
            .Length = span.size(),
            .Hash = ddc::HashBytes(span),
        };
        if (auto added = add(owner->second, member, span); !added)
        {
            return std::unexpected(std::move(added.error()));
        }
        tasks.push_back(Json::array({Describe(owner->second, member), file.Key, member.Hash.ToHex()}));
    }
    if (*indexKey && index)
    {
        if (!plan.ProjectOwner)
        {
            return Fail({}, "候选输入索引缺少项目归属");
        }
        const auto& owner = *plan.ProjectOwner;
        const CandidateMember member{
            .Path = std::string(kIndex),
            .Purpose = "input-index",
            .Length = index->size(),
            .Hash = ddc::HashBytes(*index),
        };
        if (auto added = add(owner, member, *index); !added)
        {
            return std::unexpected(std::move(added.error()));
        }
        tasks.push_back(Json::array({Describe(owner, member), (*indexKey)->ToHex()}));
    }
    auto extras = Digests(evidence.Additional);
    if (extras.size() != evidence.Additional.size() ||
        std::ranges::any_of(evidence.Additional,
                            [](const ddc::InputDigest& entry) { return !ValidMember(entry.Name); }))
    {
        return Fail({}, "额外输入清单包含无效或重复的逻辑名");
    }
    state.Content = ddc::HashBytes(AsBytes(contents.dump()));
    const auto text =
        Json{
            {"version", 1},
            {"content", state.Content.ToHex()},
            {"tasks", std::move(tasks)},
            {"additional", std::move(extras)},
        }
            .dump();
    state.ManifestHash = ddc::HashBytes(AsBytes(text));
    state.ManifestLength = text.size();
    auto manifest = SaveManifest(state.Root, text, state.ManifestHash, evidence);
    if (!manifest)
    {
        return std::unexpected(std::move(manifest.error()));
    }
    state.Manifest = std::move(*manifest);
    if (auto verified = candidate.Verify(); !verified)
    {
        return std::unexpected(std::move(verified.error()));
    }
    return candidate;
}

ddc::Result<void> VerifyBuildInputs(const BuildTask& task)
{
    for (const auto& input : task.Inputs)
    {
        const auto actual = ReadAssetInput(input.File, input.Bytes.size());
        if (!actual || !std::ranges::equal(AsBytes(*actual), input.Bytes))
        {
            return Fail(input.File.OriginalPath, actual ? "已读缓冲与磁盘快照不一致" : actual.error().Reason);
        }
    }
    return {};
}
} // namespace pg::build
