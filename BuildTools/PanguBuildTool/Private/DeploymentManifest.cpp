#include "DeploymentManifest.h"
#include "NativeFramework.h"
#include "NativeFrameworkJson.h"

#include "PathEncoding.h"

#include <AssetCookPlan.h>
#include <Deployment/Catalog.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <Deployment/MemberPath.h>
#include <DerivedDataKey.h>
#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
using namespace deployment;
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr unsigned kManifestVersion = 1;
constexpr std::array<std::string_view, 12> kCategories{
    "product", "input-index",     "catalog", "raw",        "entry",          "binary",
    "module",  "support-library", "shader",  "gpu-config", "path-statement", "config",
};

[[nodiscard]] std::unexpected<ddc::Error> Bad(std::string_view field, std::string reason = "部署描述字段无效")
{
    return std::unexpected(
        ddc::Error{.Stage = ddc::ErrorStage::kValidate, .Key = std::string{field}, .Reason = std::move(reason)});
}

[[nodiscard]] std::string_view TextBytes(std::span<const std::byte> bytes)
{
    // JSON 使用 UTF-8 字节。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[nodiscard]] fs::path Utf8Path(std::string_view value) { return fs::path{std::u8string{value.begin(), value.end()}}; }

[[nodiscard]] bool ValidText(std::string_view text)
{
    return CheckDeploymentBound(DeploymentBound::kStringBytes, text.size(), "text") && !text.contains('\0') &&
           asset::detail::IsValidUtf8(text);
}

[[nodiscard]] bool Digest(std::string_view text)
{
    return text.size() == ddc::ContentHash{}.Bytes.size() * 2 &&
           std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] std::string_view CategoryName(MemberCategory category)
{
    const auto ordinal = std::to_underlying(category);
    return ordinal < kCategories.size() ? kCategories.at(ordinal) : std::string_view{};
}

[[nodiscard]] std::string_view StrategyName(asset_tools::CookMode strategy)
{
    switch (strategy)
    {
    case asset_tools::CookMode::kDevelopment:
        return "development";
    case asset_tools::CookMode::kShipping:
        return "shipping";
    case asset_tools::CookMode::kProjectCI:
        return "project-ci";
    }
    return {};
}

[[nodiscard]] std::string_view LayoutName(Layout layout)
{
    switch (layout)
    {
    case Layout::kDesktop:
        return "desktop";
    case Layout::kBundle:
        return "bundle";
    }
    return {};
}

[[nodiscard]] bool Shape(const Json& node, std::initializer_list<std::pair<std::string_view, Json::value_t>> fields,
                         std::size_t optional = 0)
{
    return node.is_object() && node.size() == fields.size() + optional &&
           std::ranges::all_of(fields,
                               [&](const auto& field)
                               {
                                   const auto item = node.find(field.first);
                                   return item != node.end() && item->type() == field.second;
                               });
}

[[nodiscard]] const std::string& String(const Json& node, std::string_view field)
{
    return node.at(field).get_ref<const std::string&>();
}

class ManifestScan final : public nlohmann::json_sax<Json>
{
public:
    bool null() override { return false; }
    bool boolean(bool /*value*/) override { return Value(); }
    bool number_integer(number_integer_t /*value*/) override { return Value(); }
    bool number_unsigned(number_unsigned_t /*value*/) override { return Value(); }
    bool number_float(number_float_t /*value*/, const string_t& /*token*/) override { return false; }
    bool binary(binary_t& /*value*/) override { return false; }
    bool string(string_t& text) override { return ValidText(text) && Value(); }
    bool start_object(std::size_t /*elements*/) override { return Push(true); }
    bool end_object() override { return Pop(); }
    bool start_array(std::size_t /*elements*/) override { return Push(false); }
    bool end_array() override { return Pop(); }
    bool key(string_t& text) override { return ValidText(text) && Count(); }
    bool parse_error(std::size_t /*position*/, const std::string& /*token*/, const Json::exception& /*error*/) override
    {
        return false;
    }

private:
    struct Frame
    {
        bool Object{};
        std::size_t Count{};
    };

    [[nodiscard]] bool Count()
    {
        return CheckDeploymentBound(DeploymentBound::kRecords, ++Frames.back().Count, "records").has_value();
    }

    [[nodiscard]] bool Value() { return Frames.empty() || Frames.back().Object || Count(); }

    [[nodiscard]] bool Push(bool object)
    {
        if (!Value() || !CheckDeploymentBound(DeploymentBound::kDepth, Frames.size() + 1, "depth"))
        {
            return false;
        }
        Frames.push_back({.Object = object});
        return true;
    }

    bool Pop()
    {
        Frames.pop_back();
        return true;
    }

    std::vector<Frame> Frames;
};

[[nodiscard]] ddc::Result<Json> ReadJson(std::span<const std::byte> bytes)
{
    if (bytes.empty() || !CheckDeploymentBound(DeploymentBound::kBytes, bytes.size(), kDeploymentManifestName))
    {
        return Bad(kDeploymentManifestName, "部署描述为空或超过字节上限");
    }
    const auto text = TextBytes(bytes);
    if (text.contains('\0') || text.starts_with("\xef\xbb\xbf"))
    {
        return Bad(kDeploymentManifestName);
    }
    ManifestScan scan;
    if (!Json::sax_parse(text, &scan))
    {
        return Bad(kDeploymentManifestName);
    }
    auto node = Json::parse(text, nullptr, false);
    // 只接受生产器写出的确定性字节，避免重复字段被 JSON 库合并。
    if (node.is_discarded() || node.dump() != text)
    {
        return Bad(kDeploymentManifestName);
    }
    return node;
}

[[nodiscard]] Json BindingValue(const CatalogBinding& binding)
{
    return Json::array({binding.Owner, binding.Provider, binding.Version, binding.Path, binding.Size, binding.Sha256});
}

[[nodiscard]] ddc::Result<void> CheckManifest(const DeploymentManifest& manifest)
{
    const auto path = plugin::PathToUtf8(manifest.PayloadRoot, true);
    if (!ValidText(path) || !manifest.PayloadRoot.is_absolute() ||
        manifest.PayloadRoot != manifest.PayloadRoot.lexically_normal() ||
        manifest.PayloadRoot.filename() != "Payload" ||
        manifest.PayloadRoot.parent_path().filename() != manifest.Batch ||
        manifest.PayloadRoot.parent_path().parent_path().filename() != "Batches" || !IsReleaseSegment(manifest.Batch) ||
        LayoutName(manifest.Layout).empty() || StrategyName(manifest.Strategy).empty() ||
        manifest.Entry.Identity != manifest.Identity ||
        manifest.Entry.Root != StageCompiledRoot(manifest.Layout, manifest.Batch) ||
        (manifest.Layout == Layout::kDesktop && manifest.Entry.InputManifestHash != manifest.InputManifestHash) ||
        !Digest(manifest.InputManifestHash) || manifest.InputManifestLength == 0 ||
        manifest.InputManifestLength > kMaxDeploymentBytes)
    {
        return Bad("payload");
    }
    if (auto checked = CheckDeploymentMembers(manifest.Members); !checked)
    {
        return checked;
    }
    if (!manifest.NativeFrameworks.empty())
    {
        if (manifest.Layout != Layout::kDesktop)
        {
            return Bad("nativeFrameworks", "原生 Framework 仅用于桌面部署");
        }
        if (auto checked = CheckNativeFrameworks(manifest.NativeFrameworks, manifest.Members); !checked)
        {
            return checked;
        }
    }
    if (manifest.Entry.Catalogs.empty() || manifest.CatalogHashes.size() != manifest.Entry.Catalogs.size() ||
        manifest.CatalogSetHash != CatalogSetHash(manifest.Entry.Catalogs))
    {
        return Bad("catalogSetHash");
    }
    for (const auto& binding : manifest.Entry.Catalogs)
    {
        const auto hash = manifest.CatalogHashes.find(binding.Owner);
        if (hash == manifest.CatalogHashes.end() || hash->second != binding.Sha256)
        {
            return Bad("catalogHashes");
        }
    }
    if (!CheckDeploymentBound(DeploymentBound::kRecords, manifest.RawDecisions.size(), "raw"))
    {
        return Bad("raw");
    }
    std::set<std::string_view> rawMembers;
    for (const auto& member : manifest.Members)
    {
        if (member.Category == MemberCategory::kRaw && !rawMembers.insert(member.Source).second)
        {
            return Bad(member.Path, "部署描述重复登记原件");
        }
    }
    for (const auto& [source, raw] : manifest.RawDecisions)
    {
        if (!source.starts_with('/') || !MemberKey(std::string_view{source}.substr(1)) ||
            !ValidText(raw.RuleLocation) || !ValidText(raw.Exclusion) || !ValidText(raw.RelatedLocation))
        {
            return Bad("raw");
        }
        if (!raw.Exclusion.empty())
        {
            if (rawMembers.contains(source))
            {
                return Bad(source, "已排除的原件仍在物理清单内");
            }
            continue;
        }
        if ((manifest.Strategy == asset_tools::CookMode::kShipping && raw.RuleLocation.empty()) ||
            rawMembers.erase(source) != 1)
        {
            return Bad(source, "原件准入与物理清单不一致");
        }
    }
    return rawMembers.empty() ? ddc::Result<void>{} : Bad("raw", "物理清单含未准入的原件");
}

[[nodiscard]] ddc::Result<DeploymentMember> ReadMember(const Json& value)
{
    using Type = Json::value_t;
    if (!Shape(value, {
                          {"source", Type::string},
                          {"owner", Type::string},
                          {"category", Type::string},
                          {"path", Type::string},
                          {"size", Type::number_unsigned},
                          {"sha256", Type::string},
                          {"native", Type::boolean},
                      }))
    {
        return Bad("members");
    }
    const auto category = std::ranges::find(kCategories, String(value, "category"));
    if (category == kCategories.end())
    {
        return Bad("members.category");
    }
    return DeploymentMember{
        .Source = String(value, "source"),
        .Owner = String(value, "owner"),
        .Category = static_cast<MemberCategory>(category - kCategories.begin()),
        .Path = String(value, "path"),
        .Length = value.at("size").get<std::uint64_t>(),
        .Sha256 = String(value, "sha256"),
        .Native = value.at("native").get<bool>(),
    };
}

[[nodiscard]] bool ConflictingPath(std::string_view left, std::string_view leftKey, std::string_view right,
                                   std::string_view rightKey)
{
    while (!leftKey.empty() && !rightKey.empty())
    {
        const auto leftSlash = leftKey.find('/');
        const auto rightSlash = rightKey.find('/');
        if (leftKey.substr(0, leftSlash) != rightKey.substr(0, rightSlash))
        {
            return false;
        }
        const auto leftOriginal = left.find('/');
        const auto rightOriginal = right.find('/');
        if (leftSlash == std::string_view::npos || rightSlash == std::string_view::npos ||
            left.substr(0, leftOriginal) != right.substr(0, rightOriginal))
        {
            return true;
        }
        left.remove_prefix(leftOriginal + 1);
        right.remove_prefix(rightOriginal + 1);
        leftKey.remove_prefix(leftSlash + 1);
        rightKey.remove_prefix(rightSlash + 1);
    }
    return false;
}

[[nodiscard]] std::unexpected<ddc::Error> MemberPathError(std::span<const DeploymentMember> members,
                                                          const DeploymentError& error)
{
    if (error.Code == DeploymentErrorCode::kConflict)
    {
        const auto location = std::ranges::find(members, error.Member, &DeploymentMember::Path);
        const auto key = MemberKey(error.Member);
        if (location != members.end() && key)
        {
            for (const auto& other : members)
            {
                const auto otherKey = MemberKey(other.Path);
                if (&other != &*location && otherKey && ConflictingPath(other.Path, *otherKey, location->Path, *key))
                {
                    return Bad(error.Member, "物理成员目标冲突：" + other.Path + " (" + other.Source + ") 与 " +
                                                 location->Path + " (" + location->Source + ")");
                }
            }
        }
    }
    return Bad(error.Member, "物理成员的目标路径不规范或冲突");
}
} // namespace

std::string StageCompiledRoot(deployment::Layout layout, std::string_view batch)
{
    return layout == Layout::kDesktop ? "Versions/" + std::string{batch} + "/" + std::string{kBundleRoot}
                                      : std::string{kBundleRoot};
}

bool IsSupportCategory(MemberCategory category)
{
    return category >= MemberCategory::kBinary && !CategoryName(category).empty();
}

std::string CatalogSetHash(std::span<const deployment::CatalogBinding> catalogs)
{
    if (catalogs.size() == 1)
    {
        return catalogs.front().Sha256;
    }
    auto serialized = Json::array();
    for (const auto& catalog : catalogs)
    {
        serialized.push_back(BindingValue(catalog));
    }
    const auto text = serialized.dump();
    return ddc::HashBytes(std::as_bytes(std::span{text})).ToHex();
}

ddc::Result<void> CheckDeploymentMembers(std::span<const DeploymentMember> members)
{
    if (!CheckDeploymentBound(DeploymentBound::kRecords, members.size(), "members"))
    {
        return Bad("members", "物理成员数量超过上限");
    }
    std::vector<std::string_view> paths;
    paths.reserve(members.size());
    for (const auto& member : members)
    {
        if (member.Source.empty() || !ValidText(member.Source) || member.Owner.empty() || !ValidText(member.Owner) ||
            CategoryName(member.Category).empty() || !Digest(member.Sha256) ||
            (member.Native && !IsSupportCategory(member.Category)))
        {
            return Bad(member.Path);
        }
        paths.push_back(member.Path);
    }
    if (const auto checked = ValidateMemberPaths(paths); !checked)
    {
        return MemberPathError(members, checked.error());
    }
    if (!std::ranges::is_sorted(members, {}, &DeploymentMember::Path))
    {
        return Bad("members", "物理成员必须按原始目标路径排序");
    }
    return {};
}

ddc::Result<deployment::Bytes> EncodeDeploymentManifest(const DeploymentManifest& manifest)
{
    auto entry = EncodeEntry(manifest.Entry);
    if (!entry || !DecodeEntry(*entry, manifest.Identity, manifest.Layout))
    {
        return Bad("entry");
    }
    if (auto valid = CheckManifest(manifest); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    auto members = Json::array();
    auto raw = Json::object();
    auto remaining = kMaxDeploymentBytes;
    const auto include = [&](const Json& value)
    {
        const auto size = value.dump().size();
        if (size >= remaining)
        {
            return false;
        }
        remaining -= size + 1;
        return true;
    };
    for (const auto& member : manifest.Members)
    {
        Json value{
            {"source", member.Source}, {"owner", member.Owner}, {"category", CategoryName(member.Category)},
            {"path", member.Path},     {"size", member.Length}, {"sha256", member.Sha256},
            {"native", member.Native},
        };
        if (!include(value))
        {
            return Bad("members", "部署描述超过字节上限");
        }
        members.push_back(std::move(value));
    }
    for (const auto& [source, decision] : manifest.RawDecisions)
    {
        const auto value = Json::array({decision.RuleLocation, decision.Exclusion, decision.RelatedLocation});
        if (!include(source) || !include(value))
        {
            return Bad("raw", "部署描述超过字节上限");
        }
        raw.emplace(source, value);
    }
    auto document = Json{
        {"version", kManifestVersion},
        {"projectId", manifest.Identity.ProjectId},
        {"target", manifest.Identity.Target},
        {"batch", manifest.Batch},
        {"payload", plugin::PathToUtf8(manifest.PayloadRoot, true)},
        {"layout", LayoutName(manifest.Layout)},
        {"strategy", StrategyName(manifest.Strategy)},
        {"entry", Json::parse(TextBytes(*entry), nullptr, false)},
        {"catalogHashes", manifest.CatalogHashes},
        {"catalogSetHash", manifest.CatalogSetHash},
        {"inputManifestHash", manifest.InputManifestHash},
        {"inputManifestLength", manifest.InputManifestLength},
        {"members", std::move(members)},
        {"raw", std::move(raw)},
    };
    if (!manifest.NativeFrameworks.empty())
    {
        auto frameworks = NativeFrameworkDocument(manifest.NativeFrameworks);
        if (!include(frameworks))
        {
            return Bad("nativeFrameworks", "部署描述超过字节上限");
        }
        document.emplace("nativeFrameworks", std::move(frameworks));
    }
    const auto text = document.dump();
    if (!CheckDeploymentBound(DeploymentBound::kBytes, text.size(), kDeploymentManifestName))
    {
        return Bad(kDeploymentManifestName, "部署描述超过字节上限");
    }
    const auto bytes = std::as_bytes(std::span{text});
    return deployment::Bytes{bytes.begin(), bytes.end()};
}

ddc::Result<DeploymentManifest> DecodeDeploymentManifest(std::span<const std::byte> bytes,
                                                         const deployment::Identity& identity)
{
    using Type = Json::value_t;
    const auto root = ReadJson(bytes);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    const auto native = root->find("nativeFrameworks");
    if (!Shape(*root,
               {
                   {"version", Type::number_unsigned},
                   {"projectId", Type::string},
                   {"target", Type::string},
                   {"batch", Type::string},
                   {"payload", Type::string},
                   {"layout", Type::string},
                   {"strategy", Type::string},
                   {"entry", Type::object},
                   {"catalogHashes", Type::object},
                   {"catalogSetHash", Type::string},
                   {"inputManifestHash", Type::string},
                   {"inputManifestLength", Type::number_unsigned},
                   {"members", Type::array},
                   {"raw", Type::object},
               },
               native == root->end() ? 0U : 1U) ||
        root->at("version") != kManifestVersion || String(*root, "projectId") != identity.ProjectId ||
        String(*root, "target") != identity.Target)
    {
        return Bad(kDeploymentManifestName);
    }
    const auto& layoutName = String(*root, "layout");
    const auto& strategyName = String(*root, "strategy");
    constexpr std::array kLayouts{Layout::kDesktop, Layout::kBundle};
    constexpr std::array kStrategies{
        asset_tools::CookMode::kDevelopment,
        asset_tools::CookMode::kShipping,
        asset_tools::CookMode::kProjectCI,
    };
    const auto layout = std::ranges::find(kLayouts, layoutName, LayoutName);
    const auto strategy = std::ranges::find(kStrategies, strategyName, StrategyName);
    if (layout == kLayouts.end() || strategy == kStrategies.end())
    {
        return Bad("layout/strategy");
    }
    const auto entryText = root->at("entry").dump();
    auto entry = DecodeEntry(std::as_bytes(std::span{entryText}), identity, *layout);
    if (!entry)
    {
        return Bad(entry.error().Field, "部署描述的运行时入口无效");
    }
    DeploymentManifest manifest{
        .Identity = identity,
        .Batch = String(*root, "batch"),
        .PayloadRoot = Utf8Path(String(*root, "payload")),
        .Layout = *layout,
        .Strategy = *strategy,
        .Entry = std::move(*entry),
        .CatalogSetHash = String(*root, "catalogSetHash"),
        .InputManifestHash = String(*root, "inputManifestHash"),
        .InputManifestLength = root->at("inputManifestLength").get<std::uint64_t>(),
    };
    for (const auto& [owner, sha256] : root->at("catalogHashes").items())
    {
        if (!sha256.is_string())
        {
            return Bad("catalogHashes");
        }
        manifest.CatalogHashes.emplace(owner, sha256.get_ref<const std::string&>());
    }
    for (const auto& row : root->at("members"))
    {
        auto member = ReadMember(row);
        if (!member)
        {
            return std::unexpected(std::move(member.error()));
        }
        manifest.Members.push_back(std::move(*member));
    }
    if (native != root->end())
    {
        auto frameworks = ReadNativeFrameworkDocument(*native);
        if (!frameworks || frameworks->empty())
        {
            return frameworks ? Bad("nativeFrameworks", "省略空的原生 Framework 清单")
                              : std::unexpected(std::move(frameworks.error()));
        }
        manifest.NativeFrameworks = std::move(*frameworks);
    }
    for (const auto& [source, value] : root->at("raw").items())
    {
        if (!value.is_array() || value.size() != 3 || !std::ranges::all_of(value, &Json::is_string))
        {
            return Bad("raw");
        }
        auto match = value.begin();
        const auto rule = match++->get<std::string>();
        const auto exclusion = match++->get<std::string>();
        manifest.RawDecisions.emplace(source, asset_tools::RawCookDecision{
                                                  .RuleLocation = rule,
                                                  .Exclusion = exclusion,
                                                  .RelatedLocation = match->get<std::string>(),
                                              });
    }
    if (auto valid = CheckManifest(manifest); !valid)
    {
        return std::unexpected(std::move(valid.error()));
    }
    return manifest;
}
} // namespace pg::build
