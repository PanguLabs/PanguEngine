#include "Entry.h"
#include "Catalog.h"
#include "CatalogSet.h"
#include "FileSource.h"

#include <ContentSha256.h>
#include <InputMapping.h>
#include <MappingIdentity.h>
#include <PortableAssetPath.h>
#include <WindowTypes.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace pg::deployment
{
namespace
{
using Json = nlohmann::json;
using Code = DeploymentErrorCode;

[[nodiscard]] std::unexpected<DeploymentError> Fail(Code code, std::string_view field, std::string_view member = {})
{
    return std::unexpected(DeploymentError{.Code = code, .Field = std::string{field}, .Member = std::string{member}});
}

// 首次遍历拒绝重复字段并限制容器深度、条目数及字符串长度。
class EntrySax final : public nlohmann::json_sax<Json>
{
public:
    bool null() override { return Reject(Code::kField); }
    bool boolean(bool /*value*/) override { return Count(); }
    bool number_integer(number_integer_t /*value*/) override { return Count(); }
    bool number_unsigned(number_unsigned_t /*value*/) override { return Count(); }
    bool number_float(number_float_t /*value*/, const string_t& /*token*/) override { return Reject(Code::kField); }
    bool binary(binary_t& /*value*/) override { return Reject(Code::kField); }
    bool string(string_t& value) override
    {
        return Bound(DeploymentBound::kStringBytes, value.size(), "entry.string") && Count();
    }
    bool start_object(std::size_t /*elements*/) override { return Push(true); }
    bool end_object() override { return Pop(); }
    bool start_array(std::size_t /*elements*/) override { return Push(false); }
    bool end_array() override { return Pop(); }
    bool key(string_t& name) override
    {
        auto& keys = Frames.back().Keys;
        return Bound(DeploymentBound::kStringBytes, name.size(), "entry.key") &&
               Bound(DeploymentBound::kRecords, keys.size() + 1, "entry.keys") &&
               (keys.insert(name).second || Reject(Code::kDuplicate, name));
    }
    bool parse_error(std::size_t /*position*/, const std::string& /*token*/, const Json::exception& /*error*/) override
    {
        return Reject(Code::kSyntax);
    }

    [[nodiscard]] const DeploymentError& Error() const { return Failure; }

private:
    struct Frame
    {
        bool Object{};
        std::size_t Count{};
        std::set<std::string, std::less<>> Keys;
    };

    [[nodiscard]] bool Reject(Code code, std::string_view field = "entry")
    {
        Failure = Fail(code, field).error();
        return false;
    }
    [[nodiscard]] bool Bound(DeploymentBound bound, std::size_t size, std::string_view field)
    {
        if (auto checked = CheckDeploymentBound(bound, size, field); !checked)
        {
            Failure = std::move(checked.error());
            return false;
        }
        return true;
    }
    [[nodiscard]] bool Count()
    {
        return Frames.empty() || Frames.back().Object ||
               Bound(DeploymentBound::kRecords, ++Frames.back().Count, "entry.records");
    }
    [[nodiscard]] bool Push(bool object)
    {
        if (!Count() || !Bound(DeploymentBound::kDepth, Frames.size() + 1, "entry.depth"))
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
    DeploymentError Failure;
};

[[nodiscard]] bool TextValid(std::string_view text)
{
    return text.size() <= kMaxDeploymentStringBytes && asset::detail::IsValidUtf8(text) &&
           std::ranges::none_of(text, [](unsigned char value) { return value < ' '; });
}

[[nodiscard]] bool Token(std::string_view text) { return !text.empty() && TextValid(text); }

[[nodiscard]] bool LowerHex(std::string_view text, std::size_t length)
{
    return text.size() == length &&
           std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] bool Digest(std::string_view text) { return LowerHex(text, 64); }

[[nodiscard]] bool Id(std::string_view text)
{
    return LowerHex(text, 32) && std::ranges::any_of(text, [](char c) { return c != '0'; });
}

[[nodiscard]] std::string DigestOf(std::span<const std::byte> bytes)
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    const auto hash = asset::ContentSha256(bytes);
    std::string result;
    result.reserve(hash.size() * 2);
    for (const auto byte : hash)
    {
        const auto value = std::to_integer<unsigned>(byte);
        result += kDigits.at(value / 16U);
        result += kDigits.at(value % 16U);
    }
    return result;
}

[[nodiscard]] Checked<void> ValidateLayout(const Entry& entry, Layout layout)
{
    if (layout == Layout::kBundle)
    {
        if (entry.Root != kBundleRoot)
        {
            return Fail(Code::kPath, "root", entry.Root);
        }
        return !entry.Revision && !entry.InputManifestHash ? Checked<void>{} : Fail(Code::kField, "revision");
    }
    constexpr std::string_view kPrefix = "Versions/";
    constexpr std::string_view kSuffix = "/CompiledAssets";
    if (!entry.Root.starts_with(kPrefix) || !entry.Root.ends_with(kSuffix) ||
        entry.Root.size() <= kPrefix.size() + kSuffix.size() ||
        !IsReleaseSegment(
            std::string_view{entry.Root}.substr(kPrefix.size(), entry.Root.size() - kPrefix.size() - kSuffix.size())))
    {
        return Fail(Code::kPath, "root", entry.Root);
    }
    if (!entry.Revision || *entry.Revision == 0)
    {
        return Fail(Code::kField, "revision");
    }
    return entry.InputManifestHash && Digest(*entry.InputManifestHash) ? Checked<void>{}
                                                                       : Fail(Code::kField, "inputManifestHash");
}

[[nodiscard]] Checked<void> ValidateInstall(const InstallMap& install)
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, install.Owners.size(), "install.owners");
        !bounded)
    {
        return bounded;
    }
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, install.ExternalProducts.size(),
                                            "install.externalProducts");
        !bounded)
    {
        return bounded;
    }
    for (const auto& [owner, binding] : install.Owners)
    {
        if (!Token(owner) || !Token(binding.Provider))
        {
            return Fail(Code::kField, "install.owners", owner);
        }
        if (auto bounded =
                CheckDeploymentBound(DeploymentBound::kRecords, binding.Dependencies.size(), "install.dependencies");
            !bounded)
        {
            return bounded;
        }
        for (const auto& [dependency, required] : binding.Dependencies)
        {
            if (!Token(dependency))
            {
                return Fail(Code::kField, "install.dependencies", owner);
            }
        }
    }
    for (const auto& [key, product] : install.ExternalProducts)
    {
        if (!Id(key.Asset) || !Token(product.Owner) || !Token(product.Provider) || !Token(product.Kind))
        {
            return Fail(Code::kField, "install.externalProducts", key.Asset);
        }
    }
    return {};
}

constexpr std::string_view kRenderField = "startup.renderDefaults";

} // namespace

Checked<void> ValidateRenderDefaults(const RenderDefaults& defaults)
{
    if (defaults.Roles.empty() || (!defaults.OptionalTextures.empty() && !defaults.Roles.contains("baseColor")))
    {
        return Fail(Code::kField, kRenderField);
    }
    std::set<ProductKey> seen;
    for (const auto& [name, key] : defaults.Roles)
    {
        const auto role = std::ranges::find(kRenderRoles, name, &RenderRole::Name);
        const auto engine = std::ranges::find(kRenderRoles, key.Asset, &RenderRole::EngineAsset);
        if (role == kRenderRoles.end() || !Id(key.Asset) ||
            (engine != kRenderRoles.end() && (role != engine || key.SubId != 0)))
        {
            return Fail(Code::kField, kRenderField, name);
        }
        if (!seen.insert(key).second || defaults.OptionalTextures.contains(key))
        {
            return Fail(Code::kDuplicate, kRenderField, key.Asset);
        }
    }
    for (const auto& key : defaults.OptionalTextures)
    {
        // 未交付的内置主产品仍有确定的 Kind，不能只依赖包中存在的记录或边。
        const auto engine = std::ranges::find(kRenderRoles, key.Asset, &RenderRole::EngineAsset);
        if (!Id(key.Asset) || (key.SubId == 0 && engine != kRenderRoles.end() && engine->Kind != "Texture"))
        {
            return Fail(Code::kField, kRenderField, key.Asset);
        }
    }
    return CheckDeploymentBound(DeploymentBound::kRecords, defaults.OptionalTextures.size(), kRenderField);
}

namespace
{
[[nodiscard]] Checked<void> ValidateStartup(const Startup& startup)
{
    if (startup.RenderDefaults)
    {
        if (auto valid = ValidateRenderDefaults(*startup.RenderDefaults); !valid)
        {
            return valid;
        }
    }
    const auto& settings = startup.Window;
    if (!TextValid(settings.Title) || settings.Content.Width == 0 || settings.Content.Height == 0 ||
        !std::in_range<std::int32_t>(settings.Content.Width) || !std::in_range<std::int32_t>(settings.Content.Height) ||
        (settings.Display != window::Mode::kWindowed && settings.Display != window::Mode::kBorderless))
    {
        return Fail(Code::kField, "startup.window");
    }
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, startup.Mappings.size(), "startup.mappings");
        !bounded)
    {
        return bounded;
    }
    if (auto bounded =
            CheckDeploymentBound(DeploymentBound::kRecords, startup.InitialMappings.size(), "startup.initialMappings");
        !bounded)
    {
        return bounded;
    }
    std::set<input::MappingId> selected;
    for (const auto& mapping : startup.Mappings)
    {
        if (mapping == input::MappingId{} || !selected.insert(mapping).second)
        {
            return Fail(Code::kField, "startup.mappings", input::content::FormatMappingId(mapping));
        }
    }
    for (const auto& activation : startup.InitialMappings)
    {
        if (selected.erase(activation.Id) != 1)
        {
            return Fail(Code::kField, "startup.initialMappings", input::content::FormatMappingId(activation.Id));
        }
    }
    return {};
}

[[nodiscard]] Checked<void> ValidateBindings(const Entry& entry)
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, entry.Catalogs.size(), "catalogs"); !bounded)
    {
        return bounded;
    }
    const CatalogBinding* previous{};
    std::set<std::string_view> providers;
    for (std::size_t ordinal = 0; ordinal < entry.Catalogs.size(); ++ordinal)
    {
        const auto& binding = entry.Catalogs.at(ordinal);
        if (binding.Version != kCatalogVersion)
        {
            return Fail(Code::kVersion, "catalogs.version", binding.Path);
        }
        if (binding.Path != CatalogPath(ordinal, entry.Catalogs.size()))
        {
            return Fail(Code::kPath, "catalogs.path", binding.Path);
        }
        if (binding.Size == 0 || binding.Size > kMaxDeploymentBytes)
        {
            return Fail(Code::kLimit, "catalogs.size", binding.Path);
        }
        if (!Digest(binding.Sha256))
        {
            return Fail(Code::kField, "catalogs.sha256", binding.Path);
        }
        const auto owner = entry.Install.Owners.find(binding.Owner);
        const auto slash = binding.Owner.find('/');
        if (owner == entry.Install.Owners.end() || !owner->second.Enabled || owner->second.Dlc ||
            owner->second.Provider != binding.Provider || !providers.insert(binding.Provider).second ||
            (slash != std::string::npos && binding.Owner.substr(slash + 1) != binding.Provider))
        {
            return Fail(Code::kConflict, "catalogs.provider", binding.Owner);
        }
        if (previous != nullptr && (previous->Owner == binding.Owner || std::tie(previous->Owner, previous->Provider) >=
                                                                            std::tie(binding.Owner, binding.Provider)))
        {
            return Fail(Code::kConflict, "catalogs.order", binding.Owner);
        }
        // 用空目录复用目录身份规则，先于读取该绑定的原始字节。
        const Catalog header{.Identity = entry.Identity, .Owner = binding.Owner};
        if (auto valid = ValidateCatalog(header, entry.Identity); !valid)
        {
            return valid;
        }
        previous = &binding;
    }
    return {};
}

[[nodiscard]] Checked<void> ValidateEntry(const Entry& entry, const Identity& expected, Layout layout)
{
    const Catalog header{.Identity = entry.Identity, .Owner = "Project"};
    if (auto valid = ValidateCatalog(header, expected); !valid)
    {
        return valid;
    }
    if (auto valid = ValidateLayout(entry, layout); !valid)
    {
        return valid;
    }
    if (auto valid = ValidateInstall(entry.Install); !valid)
    {
        return valid;
    }
    if (auto valid = ValidateStartup(entry.Startup); !valid)
    {
        return valid;
    }
    if (entry.Startup.RenderDefaults)
    {
        for (const auto& key : entry.Startup.RenderDefaults->OptionalTextures)
        {
            const auto product = entry.Install.ExternalProducts.find(key);
            if (product != entry.Install.ExternalProducts.end() && product->second.Kind != "Texture")
            {
                return Fail(Code::kConflict, kRenderField, key.Asset);
            }
        }
    }
    return ValidateBindings(entry);
}

using Predicate = bool (*)(const Json&);
using Field = std::pair<std::string_view, Predicate>;

[[nodiscard]] bool String(const Json& value) { return value.is_string(); }
[[nodiscard]] bool Boolean(const Json& value) { return value.is_boolean(); }
[[nodiscard]] bool Array(const Json& value) { return value.is_array(); }
[[nodiscard]] bool Object(const Json& value) { return value.is_object(); }
[[nodiscard]] bool Uint64(const Json& value) { return value.is_number_unsigned(); }
[[nodiscard]] bool Uint32(const Json& value)
{
    return Uint64(value) && std::in_range<std::uint32_t>(value.get<std::uint64_t>());
}

[[nodiscard]] bool Int32(const Json& value)
{
    return value.is_number_unsigned()
               ? std::in_range<std::int32_t>(value.get<std::uint64_t>())
               : value.is_number_integer() && std::in_range<std::int32_t>(value.get<std::int64_t>());
}

[[nodiscard]] Checked<void> Fields(const Json& value, std::string_view field, std::initializer_list<Field> expected)
{
    if (!value.is_object() || value.size() != expected.size())
    {
        return Fail(Code::kField, field);
    }
    for (const auto& [name, matches] : expected)
    {
        const auto element = value.find(name);
        if (element == value.end() || !matches(*element))
        {
            return Fail(Code::kField, field, name);
        }
    }
    return {};
}

[[nodiscard]] const std::string& Text(const Json& row, const char* field)
{
    return row.at(field).get_ref<const std::string&>();
}

[[nodiscard]] Checked<Startup> ReadStartup(const Json& row)
{
    if (auto valid =
            row.contains("renderDefaults")
                ? Fields(
                      row, "startup",
                      {{"window", Object}, {"mappings", Array}, {"initialMappings", Array}, {"renderDefaults", Object}})
                : Fields(row, "startup", {{"window", Object}, {"mappings", Array}, {"initialMappings", Array}});
        !valid)
    {
        return std::unexpected(valid.error());
    }
    const auto& settings = row.at("window");
    if (auto valid = Fields(
            settings, "startup.window",
            {{"title", String}, {"width", Uint32}, {"height", Uint32}, {"mode", String}, {"resizable", Boolean}});
        !valid)
    {
        return std::unexpected(valid.error());
    }
    const auto& mode = Text(settings, "mode");
    if (mode != "Windowed" && mode != "Borderless")
    {
        return Fail(Code::kField, "startup.window.mode");
    }
    Startup startup{
        .Window =
            {
                .Title = Text(settings, "title"),
                .Content =
                    {
                        .Width = settings.at("width").get<std::uint32_t>(),
                        .Height = settings.at("height").get<std::uint32_t>(),
                    },
                .Display = mode == "Windowed" ? window::Mode::kWindowed : window::Mode::kBorderless,
                .Resizable = settings.at("resizable").get<bool>(),
            },
    };
    for (const auto& mapping : row.at("mappings"))
    {
        if (!mapping.is_string())
        {
            return Fail(Code::kField, "startup.mappings");
        }
        const auto& id = mapping.get_ref<const std::string&>();
        const auto parsed = input::content::ParseMappingId(id);
        if (!Id(id) || !parsed)
        {
            return Fail(Code::kField, "startup.mappings", id);
        }
        startup.Mappings.push_back(*parsed);
    }
    for (const auto& activation : row.at("initialMappings"))
    {
        if (auto valid = Fields(activation, "startup.initialMappings", {{"id", String}, {"priority", Int32}}); !valid)
        {
            return std::unexpected(valid.error());
        }
        const auto& id = Text(activation, "id");
        const auto parsed = input::content::ParseMappingId(id);
        if (!Id(id) || !parsed)
        {
            return Fail(Code::kField, "startup.initialMappings", id);
        }
        startup.InitialMappings.push_back({.Id = *parsed, .Priority = activation.at("priority").get<std::int32_t>()});
    }
    if (row.contains("renderDefaults"))
    {
        auto& defaults = startup.RenderDefaults.emplace();
        const auto readKey = [](const Json& value) -> std::optional<ProductKey>
        {
            if (!Fields(value, kRenderField, {{"asset", String}, {"subId", Uint32}}))
            {
                return std::nullopt;
            }
            return ProductKey{.Asset = Text(value, "asset"), .SubId = value.at("subId").get<std::uint32_t>()};
        };
        for (const auto& [name, value] : row.at("renderDefaults").items())
        {
            if (name == "optionalTextures")
            {
                if (!value.is_array())
                {
                    return Fail(Code::kField, kRenderField, name);
                }
                for (const auto& element : value)
                {
                    auto key = readKey(element);
                    if (!key)
                    {
                        return Fail(Code::kField, kRenderField, name);
                    }
                    if (!defaults.OptionalTextures.insert(std::move(*key)).second)
                    {
                        return Fail(Code::kDuplicate, kRenderField, name);
                    }
                }
            }
            else
            {
                auto key = readKey(value);
                if (!key)
                {
                    return Fail(Code::kField, kRenderField, name);
                }
                defaults.Roles.emplace(name, std::move(*key));
            }
        }
    }
    return startup;
}

[[nodiscard]] Checked<InstallMap> ReadInstall(const Json& row)
{
    if (auto valid = Fields(row, "install", {{"owners", Array}, {"externalProducts", Array}}); !valid)
    {
        return std::unexpected(valid.error());
    }
    InstallMap install;
    for (const auto& owner : row.at("owners"))
    {
        if (auto valid = Fields(owner, "install.owners",
                                {
                                    {"owner", String},
                                    {"provider", String},
                                    {"dependencies", Object},
                                    {"enabled", Boolean},
                                    {"reusable", Boolean},
                                    {"dlc", Boolean},
                                });
            !valid)
        {
            return std::unexpected(valid.error());
        }
        OwnerBinding binding{
            .Provider = Text(owner, "provider"),
            .Enabled = owner.at("enabled").get<bool>(),
            .Reusable = owner.at("reusable").get<bool>(),
            .Dlc = owner.at("dlc").get<bool>(),
        };
        for (const auto& [key, required] : owner.at("dependencies").items())
        {
            if (!required.is_boolean())
            {
                return Fail(Code::kField, "install.dependencies", key);
            }
            binding.Dependencies.emplace(key, required.get<bool>());
        }
        if (!install.Owners.emplace(Text(owner, "owner"), std::move(binding)).second)
        {
            return Fail(Code::kDuplicate, "install.owners", Text(owner, "owner"));
        }
    }
    for (const auto& product : row.at("externalProducts"))
    {
        if (auto valid = Fields(product, "install.externalProducts",
                                {
                                    {"asset", String},
                                    {"subId", Uint32},
                                    {"owner", String},
                                    {"provider", String},
                                    {"kind", String},
                                    {"required", Boolean},
                                    {"dlc", Boolean},
                                });
            !valid)
        {
            return std::unexpected(valid.error());
        }
        const ProductKey key{.Asset = Text(product, "asset"), .SubId = product.at("subId").get<std::uint32_t>()};
        if (!install.ExternalProducts
                 .emplace(key,
                          ExternalProduct{
                              .Owner = Text(product, "owner"),
                              .Provider = Text(product, "provider"),
                              .Kind = Text(product, "kind"),
                              .Required = product.at("required").get<bool>(),
                              .Dlc = product.at("dlc").get<bool>(),
                          })
                 .second)
        {
            return Fail(Code::kDuplicate, "install.externalProducts", key.Asset);
        }
    }
    return install;
}

[[nodiscard]] Json EncodeInstall(const InstallMap& install)
{
    auto owners = Json::array();
    for (const auto& [owner, binding] : install.Owners)
    {
        owners.push_back({
            {"owner", owner},
            {"provider", binding.Provider},
            {"dependencies", binding.Dependencies},
            {"enabled", binding.Enabled},
            {"reusable", binding.Reusable},
            {"dlc", binding.Dlc},
        });
    }
    auto products = Json::array();
    for (const auto& [key, product] : install.ExternalProducts)
    {
        products.push_back({
            {"asset", key.Asset},
            {"subId", key.SubId},
            {"owner", product.Owner},
            {"provider", product.Provider},
            {"kind", product.Kind},
            {"required", product.Required},
            {"dlc", product.Dlc},
        });
    }
    return {{"owners", std::move(owners)}, {"externalProducts", std::move(products)}};
}

[[nodiscard]] Json EncodeStartup(const Startup& startup)
{
    const auto& settings = startup.Window;
    auto mappings = Json::array();
    for (const auto& id : startup.Mappings)
    {
        mappings.push_back(input::content::FormatMappingId(id));
    }
    auto initial = Json::array();
    for (const auto& activation : startup.InitialMappings)
    {
        initial.push_back({{"id", input::content::FormatMappingId(activation.Id)}, {"priority", activation.Priority}});
    }
    Json result{
        {
            "window",
            {
                {"title", settings.Title},
                {"width", settings.Content.Width},
                {"height", settings.Content.Height},
                {"mode", settings.Display == window::Mode::kWindowed ? "Windowed" : "Borderless"},
                {"resizable", settings.Resizable},
            },
        },
        {"mappings", std::move(mappings)},
        {"initialMappings", std::move(initial)},
    };
    if (startup.RenderDefaults)
    {
        const auto encode = [](const ProductKey& key) { return Json{{"asset", key.Asset}, {"subId", key.SubId}}; };
        auto defaults = Json::object();
        for (const auto& [name, key] : startup.RenderDefaults->Roles)
        {
            defaults.emplace(name, encode(key));
        }
        auto optional = Json::array();
        for (const auto& key : startup.RenderDefaults->OptionalTextures)
        {
            optional.push_back(encode(key));
        }
        defaults.emplace("optionalTextures", std::move(optional));
        result.emplace("renderDefaults", std::move(defaults));
    }
    return result;
}

[[nodiscard]] Checked<Bytes> ReadVerified(const Source& source, std::string_view path, std::uint64_t size,
                                          std::string_view sha256, std::string_view sizeField,
                                          std::string_view digestField)
{
    if (std::cmp_greater(size, Bytes{}.max_size()))
    {
        return Fail(Code::kLimit, sizeField, path);
    }
    auto bytes = source.Read(path, size);
    if (!bytes)
    {
        return std::unexpected(std::move(bytes.error()));
    }
    if (bytes->size() != size)
    {
        return Fail(Code::kField, sizeField, path);
    }
    if (DigestOf(*bytes) != sha256)
    {
        return Fail(Code::kConflict, digestField, path);
    }
    return bytes;
}
} // namespace

bool IsReleaseSegment(std::string_view segment)
{
    constexpr std::size_t kMaxComponentBytes = 255;
    const auto alnum = [](char c)
    { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); };
    return !segment.empty() && segment.size() <= kMaxComponentBytes && alnum(segment.front()) &&
           alnum(segment.back()) &&
           std::ranges::all_of(segment, [&](char c) { return alnum(c) || c == '-' || c == '_' || c == '.'; }) &&
           asset::detail::IsPortableAssetComponent(std::filesystem::path{segment});
}

std::string CatalogPath(std::size_t ordinal, std::size_t count)
{
    return count == 1 ? std::string{kCatalogName}
                      : "Domains/" + std::to_string(ordinal) + "/" + std::string{kCatalogName};
}

Checked<Bytes> EncodeEntry(const Entry& entry)
{
    const auto layout = entry.Root == kBundleRoot ? Layout::kBundle : Layout::kDesktop;
    if (auto valid = ValidateEntry(entry, entry.Identity, layout); !valid)
    {
        return std::unexpected(valid.error());
    }
    auto catalogs = Json::array();
    for (const auto& catalog : entry.Catalogs)
    {
        catalogs.push_back({
            {"owner", catalog.Owner},
            {"provider", catalog.Provider},
            {"version", catalog.Version},
            {"path", catalog.Path},
            {"size", catalog.Size},
            {"sha256", catalog.Sha256},
        });
    }
    Json root{
        {"version", kEntryVersion},
        {"projectId", entry.Identity.ProjectId},
        {"target", entry.Identity.Target},
        {"root", entry.Root},
        {"catalogs", std::move(catalogs)},
        {"install", EncodeInstall(entry.Install)},
        {"startup", EncodeStartup(entry.Startup)},
    };
    if (entry.Revision && entry.InputManifestHash)
    {
        root.emplace("revision", *entry.Revision);
        root.emplace("inputManifestHash", *entry.InputManifestHash);
    }
    const auto text = root.dump();
    if (text.size() > kMaxEntryBytes)
    {
        return Fail(Code::kLimit, kEntryName);
    }
    const auto bytes = std::as_bytes(std::span{text});
    return Bytes{bytes.begin(), bytes.end()};
}

Checked<Entry> DecodeEntry(std::span<const std::byte> bytes, const Identity& expected, Layout layout)
{
    if (bytes.size() > kMaxEntryBytes)
    {
        return Fail(Code::kLimit, kEntryName);
    }
    if (bytes.empty())
    {
        return Fail(Code::kSyntax, kEntryName);
    }
    // JSON 库接收 UTF-8 字节，显式排除可能被词法器当作结束符的原始 NUL。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    if (text.contains('\0') || text.starts_with("\xef\xbb\xbf"))
    {
        return Fail(Code::kSyntax, kEntryName);
    }
    EntrySax scan;
    if (!Json::sax_parse(text, &scan))
    {
        return std::unexpected(scan.Error());
    }
    const auto root = Json::parse(text, nullptr, false);
    const auto shape = layout == Layout::kDesktop ? Fields(root, kEntryName,
                                                           {
                                                               {"version", Uint32},
                                                               {"projectId", String},
                                                               {"target", String},
                                                               {"root", String},
                                                               {"catalogs", Array},
                                                               {"install", Object},
                                                               {"startup", Object},
                                                               {"revision", Uint64},
                                                               {"inputManifestHash", String},
                                                           })
                                                  : Fields(root, kEntryName,
                                                           {
                                                               {"version", Uint32},
                                                               {"projectId", String},
                                                               {"target", String},
                                                               {"root", String},
                                                               {"catalogs", Array},
                                                               {"install", Object},
                                                               {"startup", Object},
                                                           });
    if (!shape)
    {
        return std::unexpected(shape.error());
    }
    if (root.at("version").get<std::uint32_t>() != kEntryVersion)
    {
        return Fail(Code::kVersion, "version");
    }
    Entry entry{
        .Identity = {.ProjectId = Text(root, "projectId"), .Target = Text(root, "target")},
        .Root = Text(root, "root"),
    };
    if (layout == Layout::kDesktop)
    {
        entry.Revision = root.at("revision").get<std::uint64_t>();
        entry.InputManifestHash = Text(root, "inputManifestHash");
    }
    for (const auto& catalog : root.at("catalogs"))
    {
        if (auto valid = Fields(catalog, "catalogs",
                                {
                                    {"owner", String},
                                    {"provider", String},
                                    {"version", Uint32},
                                    {"path", String},
                                    {"size", Uint64},
                                    {"sha256", String},
                                });
            !valid)
        {
            return std::unexpected(valid.error());
        }
        entry.Catalogs.push_back({
            .Owner = Text(catalog, "owner"),
            .Provider = Text(catalog, "provider"),
            .Version = catalog.at("version").get<std::uint32_t>(),
            .Path = Text(catalog, "path"),
            .Size = catalog.at("size").get<std::uint64_t>(),
            .Sha256 = Text(catalog, "sha256"),
        });
    }
    auto install = ReadInstall(root.at("install"));
    if (!install)
    {
        return std::unexpected(std::move(install.error()));
    }
    entry.Install = std::move(*install);
    auto startup = ReadStartup(root.at("startup"));
    if (!startup)
    {
        return std::unexpected(std::move(startup.error()));
    }
    entry.Startup = std::move(*startup);
    if (auto valid = ValidateEntry(entry, expected, layout); !valid)
    {
        return std::unexpected(valid.error());
    }
    return entry;
}

Checked<void> CheckRenderDefaults(const RenderDefaults& defaults, const CatalogIndex& index)
{
    if (auto valid = ValidateRenderDefaults(defaults); !valid)
    {
        return valid;
    }
    for (const auto& [name, key] : defaults.Roles)
    {
        const auto role = std::ranges::find(kRenderRoles, name, &RenderRole::Name);
        const auto product = index.Products.find(key);
        const auto* owner = key.Asset == role->EngineAsset ? "Engine" : "Project";
        if (product == index.Products.end() || product->second.Product.Kind != role->Kind ||
            product->second.CatalogOrdinal >= index.Owners.size() ||
            index.Owners.at(product->second.CatalogOrdinal) != owner)
        {
            return Fail(Code::kConflict, kRenderField, name);
        }
    }
    if (defaults.OptionalTextures.empty())
    {
        return {};
    }
    // Soft 纹理可以暂缺，已知类型及任何 Hard 边都不能被显示策略覆盖。
    for (const auto& [key, item] : index.Products)
    {
        if (defaults.OptionalTextures.contains(key) && item.Product.Kind != "Texture")
        {
            return Fail(Code::kConflict, kRenderField, key.Asset);
        }
        for (const auto& edge : item.Product.Dependencies)
        {
            if (defaults.OptionalTextures.contains(edge.Id) && (edge.Kind != "Texture" || edge.Load == "Hard"))
            {
                return Fail(Code::kConflict, kRenderField, edge.Id.Asset);
            }
        }
    }
    return {};
}

Checked<DeploymentView> OpenDeployment(Source source, const Identity& expected, Layout layout)
{
    auto bytes = source.Read(kEntryName, kMaxEntryBytes);
    // 桌面替换可能发生在打开旧文件与核对其目录项之间。重读同一固定根，
    // 保留对入口精确拼写、独占文件身份及同卷归属的校验。
    constexpr unsigned kDesktopReadAttempts = 4;
    for (unsigned attempt = 1;
         layout == Layout::kDesktop && !bytes && bytes.error().Code == Code::kPath && attempt < kDesktopReadAttempts;
         ++attempt)
    {
        bytes = source.Read(kEntryName, kMaxEntryBytes);
    }
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    auto entry = DecodeEntry(*bytes, expected, layout);
    if (!entry)
    {
        return std::unexpected(std::move(entry.error()));
    }
    auto root = std::move(source).Bind(entry->Root);
    if (!root)
    {
        return std::unexpected(std::move(root.error()));
    }
    std::vector<Catalog> catalogs;
    catalogs.reserve(entry->Catalogs.size());
    CatalogSetBudget budget;
    for (const auto& binding : entry->Catalogs)
    {
        const auto raw =
            ReadVerified(*root, binding.Path, binding.Size, binding.Sha256, "catalogs.size", "catalogs.sha256");
        if (!raw)
        {
            return std::unexpected(raw.error());
        }
        auto catalog = DecodeCatalog(*raw, expected);
        if (!catalog)
        {
            catalog.error().Member = binding.Path + ":" + catalog.error().Member;
            return std::unexpected(std::move(catalog.error()));
        }
        if (catalog->Owner != binding.Owner)
        {
            return Fail(Code::kIdentity, "catalogs.owner", binding.Path);
        }
        if (auto within = budget.Include(*catalog); !within)
        {
            return std::unexpected(std::move(within.error()));
        }
        catalogs.push_back(std::move(*catalog));
    }
    auto index = IndexCatalogs(catalogs, entry->Install);
    if (!index)
    {
        return std::unexpected(std::move(index.error()));
    }
    if (auto providers = CheckStartupProviders(*index); !providers)
    {
        return std::unexpected(providers.error());
    }
    if (entry->Startup.RenderDefaults)
    {
        if (auto checked = CheckRenderDefaults(*entry->Startup.RenderDefaults, *index); !checked)
        {
            return std::unexpected(std::move(checked.error()));
        }
    }
    return DeploymentView{.Source = std::move(*root), .Entry = std::move(*entry), .Index = std::move(*index)};
}

std::string BlockMemberPath(const CatalogBinding& binding, std::string_view member)
{
    const auto separator = binding.Path.rfind('/');
    auto path = binding.Path.substr(0, separator == std::string::npos ? 0 : separator + 1);
    path.append(member);
    return path;
}

Checked<Bytes> ReadBlock(const DeploymentView& view, const BlockKey& key)
{
    const auto block = view.Index.Blocks.find(key);
    if (block == view.Index.Blocks.end() || block->second.CatalogOrdinal >= view.Entry.Catalogs.size())
    {
        return Fail(Code::kField, "block");
    }
    const auto& binding = view.Entry.Catalogs.at(block->second.CatalogOrdinal);
    const auto& member = block->second.Member;
    const auto path = BlockMemberPath(binding, member.Name);
    return ReadVerified(view.Source, path, member.Size, member.Sha256, "block.size", "block.sha256");
}
} // namespace pg::deployment
