#include "Catalog.h"
#include "MemberPath.h"

#include <PortableAssetPath.h>
#include <algorithm>
#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <nlohmann/json.hpp>
#include <optional>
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
using Json = nlohmann::json;

[[nodiscard]] std::unexpected<DeploymentError> Fail(DeploymentErrorCode code, std::string_view field,
                                                    std::string_view member = {})
{
    return std::unexpected(DeploymentError{.Code = code, .Field = std::string{field}, .Member = std::string{member}});
}

enum class Shape : std::uint8_t
{
    kCatalog,
    kProduct,
    kDependency,
    kMember,
    kProducts,
    kDependencies,
    kMembers,
    kTags,
    kString,
    kUint32,
    kUint64,
    kInvalid,
};

struct Field
{
    std::string_view Name;
    Shape Type{};
    bool Optional{};
};

constexpr std::array kCatalogFields{
    Field{.Name = "version", .Type = Shape::kUint32},    Field{.Name = "projectId", .Type = Shape::kString},
    Field{.Name = "owner", .Type = Shape::kString},      Field{.Name = "target", .Type = Shape::kString},
    Field{.Name = "products", .Type = Shape::kProducts}, Field{.Name = "members", .Type = Shape::kMembers},
};
constexpr std::array kProductFields{
    Field{.Name = "asset", .Type = Shape::kString},
    Field{.Name = "subId", .Type = Shape::kUint32},
    Field{.Name = "kind", .Type = Shape::kString},
    Field{.Name = "encoding", .Type = Shape::kString},
    Field{.Name = "encodingVersion", .Type = Shape::kUint32},
    Field{.Name = "member", .Type = Shape::kString},
    Field{.Name = "key", .Type = Shape::kString, .Optional = true},
    Field{.Name = "dependencies", .Type = Shape::kDependencies},
    Field{.Name = "tags", .Type = Shape::kTags, .Optional = true},
};
constexpr std::array kDependencyFields{
    Field{.Name = "asset", .Type = Shape::kString},
    Field{.Name = "subId", .Type = Shape::kUint32},
    Field{.Name = "kind", .Type = Shape::kString},
    Field{.Name = "load", .Type = Shape::kString},
    Field{.Name = "location", .Type = Shape::kString},
    Field{.Name = "scope", .Type = Shape::kString},
    Field{.Name = "provider", .Type = Shape::kString, .Optional = true},
};
constexpr std::array kMemberFields{
    Field{.Name = "name", .Type = Shape::kString},
    Field{.Name = "size", .Type = Shape::kUint64},
    Field{.Name = "sha256", .Type = Shape::kString},
    Field{.Name = "storage", .Type = Shape::kString},
};

[[nodiscard]] std::span<const Field> ObjectFields(Shape shape)
{
    switch (shape)
    {
    case Shape::kCatalog:
        return kCatalogFields;
    case Shape::kProduct:
        return kProductFields;
    case Shape::kDependency:
        return kDependencyFields;
    case Shape::kMember:
        return kMemberFields;
    default:
        return {};
    }
}

[[nodiscard]] Shape ArrayElement(Shape shape)
{
    switch (shape)
    {
    case Shape::kProducts:
        return Shape::kProduct;
    case Shape::kDependencies:
        return Shape::kDependency;
    case Shape::kMembers:
        return Shape::kMember;
    case Shape::kTags:
        return Shape::kString;
    default:
        return Shape::kInvalid;
    }
}

// 先以固定存储验证结构、计数和数值类型。受限输入才进入 DOM 和目录索引。
class CatalogSax final : public nlohmann::json_sax<Json>
{
public:
    bool null() override { return Reject(DeploymentErrorCode::kField); }
    bool boolean(bool /*value*/) override { return Reject(DeploymentErrorCode::kField); }
    bool number_integer(number_integer_t /*value*/) override { return Reject(DeploymentErrorCode::kField); }
    bool number_float(number_float_t /*value*/, const string_t& /*token*/) override
    {
        return Reject(DeploymentErrorCode::kField);
    }
    bool binary(binary_t& /*value*/) override { return Reject(DeploymentErrorCode::kField); }

    bool number_unsigned(number_unsigned_t number) override
    {
        const auto type = Consume();
        return type == Shape::kUint64 ||
               (type == Shape::kUint32 && number <= std::numeric_limits<std::uint32_t>::max()) ||
               Reject(DeploymentErrorCode::kField);
    }

    bool string(string_t& value) override
    {
        return Consume() == Shape::kString && Bound(DeploymentBound::kStringBytes, value.size(), CurrentField());
    }

    bool start_object(std::size_t /*elements*/) override
    {
        const auto type = Consume();
        return (!ObjectFields(type).empty() && Push(type)) || Reject(DeploymentErrorCode::kField);
    }

    bool key(string_t& value) override
    {
        auto& frame = Stack.at(Depth - 1);
        if (!Bound(DeploymentBound::kStringBytes, value.size(), CurrentField()))
        {
            return false;
        }
        const auto fields = ObjectFields(frame.Type);
        const auto match = std::ranges::find(fields, value, &Field::Name);
        if (match == fields.end())
        {
            return Reject(DeploymentErrorCode::kField, value);
        }
        frame.Current = *match;
        const auto index = static_cast<std::size_t>(match - fields.begin());
        if (frame.Seen.test(index))
        {
            return Reject(DeploymentErrorCode::kDuplicate);
        }
        frame.Seen.set(index);
        return true;
    }

    bool end_object() override
    {
        const auto& frame = Stack.at(Depth - 1);
        std::size_t index = 0;
        for (const auto& field : ObjectFields(frame.Type))
        {
            if (!frame.Seen.test(index++) && !field.Optional)
            {
                return Reject(DeploymentErrorCode::kField, field.Name);
            }
        }
        --Depth;
        return true;
    }

    bool start_array(std::size_t /*elements*/) override
    {
        const auto type = Consume();
        return (ArrayElement(type) != Shape::kInvalid && Push(type)) || Reject(DeploymentErrorCode::kField);
    }

    bool end_array() override
    {
        --Depth;
        return true;
    }

    bool parse_error(std::size_t /*position*/, const std::string& /*token*/, const Json::exception& /*error*/) override
    {
        return Reject(DeploymentErrorCode::kSyntax);
    }

    [[nodiscard]] DeploymentError Error() const
    {
        return Failure.value_or(
            DeploymentError{.Code = DeploymentErrorCode::kField, .Field = std::string(CurrentField())});
    }

private:
    struct Frame
    {
        Shape Type{};
        std::string_view Name;
        Field Current;
        std::bitset<kProductFields.size()> Seen;
        std::size_t Count{};
    };

    [[nodiscard]] std::string_view CurrentField() const
    {
        if (Depth == 0)
        {
            return "catalog";
        }
        const auto& frame = Stack.at(Depth - 1);
        return frame.Current.Name.empty() ? frame.Name : frame.Current.Name;
    }

    [[nodiscard]] bool Reject(DeploymentErrorCode code, std::string_view name = {})
    {
        if (!Failure)
        {
            Failure = DeploymentError{.Code = code, .Field = std::string(name.empty() ? CurrentField() : name)};
        }
        return false;
    }

    [[nodiscard]] bool Bound(DeploymentBound bound, std::size_t size, std::string_view name)
    {
        const auto result = CheckDeploymentBound(bound, size, name);
        if (!result)
        {
            Failure = result.error();
            return false;
        }
        return true;
    }

    [[nodiscard]] bool Push(Shape shape)
    {
        const auto field = CurrentField();
        if (!Bound(DeploymentBound::kDepth, Depth + 1, field))
        {
            return false;
        }
        Stack.at(Depth++) = Frame{.Type = shape, .Name = field};
        return true;
    }

    [[nodiscard]] Shape Consume()
    {
        if (Depth == 0)
        {
            return Shape::kCatalog;
        }
        auto& frame = Stack.at(Depth - 1);
        const auto element = ArrayElement(frame.Type);
        if (element == Shape::kInvalid)
        {
            return frame.Current.Type;
        }
        if (!Bound(DeploymentBound::kRecords, ++frame.Count, frame.Name) ||
            (frame.Type == Shape::kDependencies && !Bound(DeploymentBound::kDependencies, ++Dependencies, frame.Name)))
        {
            return Shape::kInvalid;
        }
        return element;
    }

    std::array<Frame, kMaxDeploymentDepth> Stack{};
    std::size_t Depth{};
    std::size_t Dependencies{};
    std::optional<DeploymentError> Failure;
};

[[nodiscard]] bool LowerHex(std::string_view value, std::size_t length)
{
    return value.size() == length &&
           std::ranges::all_of(value, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

[[nodiscard]] bool ValidId(std::string_view value)
{
    constexpr std::size_t kIdLength = 32;
    return LowerHex(value, kIdLength) && std::ranges::any_of(value, [](char c) { return c != '0'; });
}

[[nodiscard]] bool Lower(char c) { return c >= 'a' && c <= 'z'; }

[[nodiscard]] bool LowerOrDigit(char c) { return Lower(c) || (c >= '0' && c <= '9'); }

[[nodiscard]] bool ValidPlugin(std::string_view id)
{
    while (!id.empty())
    {
        const auto period = id.find('.');
        const auto part = id.substr(0, period);
        if (part.empty() || !Lower(part.front()) || !LowerOrDigit(part.back()) || part.contains("--") ||
            !std::ranges::all_of(part, [](char c) { return LowerOrDigit(c) || c == '-'; }))
        {
            return false;
        }
        if (period == std::string_view::npos)
        {
            return true;
        }
        id.remove_prefix(period + 1);
    }
    return false;
}

[[nodiscard]] bool ValidOwner(std::string_view owner)
{
    if (owner == "Project" || owner == "Engine")
    {
        return true;
    }
    const auto delimiter = owner.find('/');
    if (delimiter == std::string_view::npos)
    {
        return false;
    }
    const auto domain = owner.substr(0, delimiter);
    const auto id = owner.substr(delimiter + 1);
    return (domain == "EnginePlugin" || domain == "ProjectPlugin") && ValidPlugin(id) && MemberKey(id);
}

[[nodiscard]] Checked<void> CheckText(std::string_view text, std::string_view field, std::string_view member = {})
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kStringBytes, text.size(), field); !bounded)
    {
        bounded.error().Member = member;
        return bounded;
    }
    if (text.empty() || !asset::detail::IsValidUtf8(text) ||
        std::ranges::any_of(text, [](unsigned char c) { return c < ' '; }))
    {
        return Fail(DeploymentErrorCode::kField, field, member);
    }
    return {};
}

[[nodiscard]] Checked<void> CheckIdentity(const Catalog& catalog, const Identity& expected)
{
    const auto& identity = catalog.Identity;
    if (!ValidId(identity.ProjectId) || identity.ProjectId != expected.ProjectId)
    {
        return Fail(DeploymentErrorCode::kIdentity, "projectId");
    }
    if (auto valid = CheckText(identity.Target, "target"); !valid)
    {
        return valid;
    }
    if (identity.Target != expected.Target || !LowerOrDigit(identity.Target.front()) ||
        !LowerOrDigit(identity.Target.back()) ||
        !std::ranges::all_of(identity.Target, [](char c) { return LowerOrDigit(c) || c == '-' || c == '_'; }))
    {
        return Fail(DeploymentErrorCode::kIdentity, "target");
    }
    if (auto valid = CheckText(catalog.Owner, "owner"); !valid)
    {
        return valid;
    }
    return ValidOwner(catalog.Owner) ? Checked<void>{} : Fail(DeploymentErrorCode::kField, "owner");
}

[[nodiscard]] Checked<void> CheckDependency(const CatalogDependency& dependency, std::string_view member)
{
    if (!ValidId(dependency.Id.Asset))
    {
        return Fail(DeploymentErrorCode::kField, "dependencies.asset", member);
    }
    if (auto valid = CheckText(dependency.Kind, "dependencies.kind", member); !valid)
    {
        return valid;
    }
    if (dependency.Load != "Hard" && dependency.Load != "Soft")
    {
        return Fail(DeploymentErrorCode::kField, "dependencies.load", member);
    }
    if (dependency.Location != "Local" && dependency.Location != "External")
    {
        return Fail(DeploymentErrorCode::kField, "dependencies.location", member);
    }
    if (dependency.Scope != "Runtime")
    {
        return Fail(DeploymentErrorCode::kField, "dependencies.scope", member);
    }
    if (dependency.Provider)
    {
        if (auto valid = CheckText(*dependency.Provider, "dependencies.provider", member); !valid)
        {
            return valid;
        }
    }
    if ((dependency.Location == "External") != dependency.Provider.has_value())
    {
        return Fail(DeploymentErrorCode::kField, "dependencies.provider", member);
    }
    return {};
}

[[nodiscard]] Checked<void> CheckProduct(const CatalogProduct& product, std::size_t& dependencyCount)
{
    if (!ValidId(product.Id.Asset))
    {
        return Fail(DeploymentErrorCode::kField, "asset", product.Member);
    }
    if (product.EncodingVersion == 0)
    {
        return Fail(DeploymentErrorCode::kField, "encodingVersion", product.Member);
    }
    if (auto valid = CheckText(product.Kind, "kind", product.Member); !valid)
    {
        return valid;
    }
    if (auto valid = CheckText(product.Encoding, "encoding", product.Member); !valid)
    {
        return valid;
    }
    if (auto valid = CheckText(product.Member, "member", product.Member); !valid)
    {
        return valid;
    }
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, product.Dependencies.size(), "dependencies");
        !bounded)
    {
        return bounded;
    }
    dependencyCount += product.Dependencies.size();
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kDependencies, dependencyCount, "dependencies"); !bounded)
    {
        return bounded;
    }
    for (const auto& dependency : product.Dependencies)
    {
        if (auto valid = CheckDependency(dependency, product.Member); !valid)
        {
            return valid;
        }
    }
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kRecords, product.Tags.size(), "tags"); !bounded)
    {
        return bounded;
    }
    for (const auto& tag : product.Tags)
    {
        if (auto valid = CheckText(tag, "tags", product.Member); !valid)
        {
            return valid;
        }
    }
    if (!std::ranges::is_sorted(product.Tags) || std::ranges::adjacent_find(product.Tags) != product.Tags.end())
    {
        return Fail(DeploymentErrorCode::kDuplicate, "tags", product.Member);
    }
    return {};
}

[[nodiscard]] const std::string& Text(const Json& row, const char* key)
{
    return row.at(key).get_ref<const std::string&>();
}

[[nodiscard]] std::optional<std::string> OptionalText(const Json& row, const char* name)
{
    const auto field = row.find(name);
    return field == row.end() ? std::nullopt : std::optional(field->get<std::string>());
}

[[nodiscard]] ProductKey ReadProductKey(const Json& row)
{
    return {.Asset = Text(row, "asset"), .SubId = row.at("subId").get<std::uint32_t>()};
}

[[nodiscard]] CatalogProduct ReadProduct(const Json& row)
{
    CatalogProduct product{
        .Id = ReadProductKey(row),
        .Kind = Text(row, "kind"),
        .Encoding = Text(row, "encoding"),
        .EncodingVersion = row.at("encodingVersion").get<std::uint32_t>(),
        .Member = Text(row, "member"),
        .Key = OptionalText(row, "key"),
    };
    for (const auto& dep : row.at("dependencies"))
    {
        product.Dependencies.push_back({
            .Id = ReadProductKey(dep),
            .Kind = Text(dep, "kind"),
            .Load = Text(dep, "load"),
            .Location = Text(dep, "location"),
            .Scope = Text(dep, "scope"),
            .Provider = OptionalText(dep, "provider"),
        });
    }
    if (const auto tags = row.find("tags"); tags != row.end())
    {
        product.Tags = tags->get<std::vector<std::string>>();
    }
    return product;
}
} // namespace

Checked<void> CheckDeploymentBound(DeploymentBound bound, std::size_t value, std::string_view field)
{
    constexpr std::array kLimits{
        kMaxDeploymentBytes,       kMaxDeploymentRecords, kMaxCatalogDependencies,
        kMaxDeploymentStringBytes, kMaxDeploymentDepth,
    };
    return value <= kLimits.at(std::to_underlying(bound)) ? Checked<void>{} : Fail(DeploymentErrorCode::kLimit, field);
}

Checked<void> ValidateCatalog(const Catalog& catalog, const Identity& expected)
{
    if (auto identity = CheckIdentity(catalog, expected); !identity)
    {
        return identity;
    }
    if (auto limit = CheckDeploymentBound(DeploymentBound::kRecords, catalog.Products.size(), "products"); !limit)
    {
        return limit;
    }
    if (auto limit = CheckDeploymentBound(DeploymentBound::kRecords, catalog.Members.size(), "members"); !limit)
    {
        return limit;
    }
    if (!std::ranges::is_sorted(catalog.Products, {}, &CatalogProduct::Id) ||
        !std::ranges::is_sorted(catalog.Members, {}, &CatalogMember::Name))
    {
        return Fail(DeploymentErrorCode::kField, "order");
    }
    std::vector<std::string_view> memberNames;
    std::set<std::string_view> unclaimed;
    for (const auto& member : catalog.Members)
    {
        if (member.Storage != "file")
        {
            return Fail(DeploymentErrorCode::kField, "storage", member.Name);
        }
        constexpr std::size_t kHashHexSize = 64;
        if (!LowerHex(member.Sha256, kHashHexSize))
        {
            return Fail(DeploymentErrorCode::kField, "sha256", member.Name);
        }
        memberNames.push_back(member.Name);
        if (member.Name != kInputIndexName)
        {
            unclaimed.insert(member.Name);
        }
        else if (catalog.Owner != "Project")
        {
            return Fail(DeploymentErrorCode::kConflict, "members", member.Name);
        }
    }
    if (auto paths = ValidateMemberPaths(memberNames); !paths)
    {
        return paths;
    }
    if (std::ranges::adjacent_find(catalog.Products, {}, &CatalogProduct::Id) != catalog.Products.end())
    {
        return Fail(DeploymentErrorCode::kDuplicate, "products");
    }
    std::set<std::string> keys;
    std::size_t dependencyCount = 0;
    for (const auto& product : catalog.Products)
    {
        if (auto checked = CheckProduct(product, dependencyCount); !checked)
        {
            return checked;
        }
        if (unclaimed.erase(product.Member) != 1U)
        {
            return Fail(DeploymentErrorCode::kConflict, "member", product.Member);
        }
        if (product.Key)
        {
            if (product.Id.SubId != 0 || !product.Key->starts_with('/') ||
                product.Key->find('/', 1) == std::string::npos)
            {
                return Fail(DeploymentErrorCode::kField, "key", product.Member);
            }
            if (auto valid = CheckText(*product.Key, "key", product.Member); !valid)
            {
                return valid;
            }
            auto key = MemberKey(std::string_view{*product.Key}.substr(1));
            if (!key || !keys.insert(std::move(*key)).second)
            {
                return Fail(DeploymentErrorCode::kConflict, "key", product.Member);
            }
        }
    }
    if (!unclaimed.empty())
    {
        return Fail(DeploymentErrorCode::kConflict, "members", *unclaimed.begin());
    }
    return {};
}

Checked<Catalog> DecodeCatalog(std::span<const std::byte> bytes, const Identity& expected)
{
    if (auto bounded = CheckDeploymentBound(DeploymentBound::kBytes, bytes.size(), "catalog"); !bounded)
    {
        return std::unexpected(bounded.error());
    }
    if (bytes.empty())
    {
        return Fail(DeploymentErrorCode::kSyntax, "catalog");
    }
    // JSON 库按 char 读取 UTF-8 字节。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    CatalogSax syntax;
    // JSON 词法器也用 NUL 表示输入结束，必须先排除嵌入的原始 NUL。
    if (text.contains('\0') || text.starts_with("\xef\xbb\xbf"))
    {
        return Fail(DeploymentErrorCode::kSyntax, "catalog");
    }
    if (!Json::sax_parse(text, &syntax))
    {
        return std::unexpected(syntax.Error());
    }

    const auto root = Json::parse(text, nullptr, false);
    if (root.is_discarded())
    {
        return Fail(DeploymentErrorCode::kSyntax, "catalog");
    }
    if (root.at("version").get<std::uint32_t>() != kCatalogVersion)
    {
        return Fail(DeploymentErrorCode::kVersion, "version");
    }
    Catalog catalog{
        .Identity = {.ProjectId = Text(root, "projectId"), .Target = Text(root, "target")},
        .Owner = Text(root, "owner"),
    };
    if (auto valid = CheckIdentity(catalog, expected); !valid)
    {
        return std::unexpected(valid.error());
    }
    for (const auto& product : root.at("products"))
    {
        catalog.Products.push_back(ReadProduct(product));
    }
    for (const auto& member : root.at("members"))
    {
        catalog.Members.push_back({
            .Name = Text(member, "name"),
            .Size = member.at("size").get<std::uint64_t>(),
            .Sha256 = Text(member, "sha256"),
            .Storage = Text(member, "storage"),
        });
    }
    if (auto valid = ValidateCatalog(catalog, expected); !valid)
    {
        return std::unexpected(valid.error());
    }
    return catalog;
}
} // namespace pg::deployment
