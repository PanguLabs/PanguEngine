#include "BuiltinRecipes.h"
#include <AssetAnalysisTypes.h>
#include <AssetBuildTask.h>
#include <AssetRegistry.h>

#include <AssetIdentity.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <variant>

namespace pg::build
{
namespace
{
using namespace asset_tools;
using Json = nlohmann::json;

constexpr std::string_view kMagic = "PGMATERIAL";
constexpr unsigned kVersion = 1;

// CBOR 第 5 位以下记录参数或其字节宽度，v1 只接受最短的定长表达。
[[nodiscard]] std::optional<std::uint64_t> ReadCborArgument(unsigned info, std::span<const std::byte>& bytes)
{
    constexpr unsigned kFirstExtended = 24;
    constexpr unsigned kLastExtended = 27;
    if (info < kFirstExtended)
    {
        return info;
    }
    if (info > kLastExtended)
    {
        return std::nullopt;
    }
    const std::size_t width = std::size_t{1} << (info - kFirstExtended);
    if (width > bytes.size())
    {
        return std::nullopt;
    }
    std::uint64_t value{};
    for (const auto byte : bytes.first(width))
    {
        value = (value << 8U) | std::to_integer<unsigned>(byte);
    }
    bytes = bytes.subspan(width);
    constexpr std::array<std::uint64_t, 4> kMinimum{24, 256, 65536, 4294967296};
    return value >= kMinimum.at(info - kFirstExtended) ? std::optional(value) : std::nullopt;
}

[[nodiscard]] bool HasRecipeEnvelope(std::span<const std::byte> bytes, std::size_t maxDepth)
{
    constexpr unsigned kNull = 0xf6;
    constexpr unsigned kUnsigned = 0;
    constexpr unsigned kText = 3;
    constexpr unsigned kArray = 4;
    constexpr unsigned kMajorShift = 5;
    constexpr unsigned kArgumentMask = 31;
    // 外层文档占一槽，场景封套及资源表和每行各占一槽。
    std::array<std::uint64_t, 4> remaining{1};
    std::size_t depth = 1;
    while (depth != 0U)
    {
        auto& count = remaining.at(depth - 1U);
        if (count == 0U)
        {
            --depth;
            continue;
        }
        if (bytes.empty())
        {
            return false;
        }
        --count;
        const auto header = std::to_integer<unsigned>(bytes.front());
        bytes = bytes.subspan(1);
        if (header == kNull)
        {
            continue;
        }
        const auto major = header >> kMajorShift;
        const auto argument = ReadCborArgument(header & kArgumentMask, bytes);
        if (!argument)
        {
            return false;
        }
        if (major == kUnsigned)
        {
            continue;
        }
        if (*argument > bytes.size())
        {
            return false;
        }
        if (major == kText)
        {
            bytes = bytes.subspan(static_cast<std::size_t>(*argument));
            continue;
        }
        if (major != kArray || depth > maxDepth || depth == remaining.size())
        {
            return false;
        }
        remaining.at(depth++) = *argument;
    }
    return bytes.empty();
}
[[nodiscard]] bool IsRuntimeResource(const PlannedReference& reference)
{
    const auto* id = std::get_if<ProductId>(&reference.Edge.To);
    return id != nullptr && id->Asset.IsValid() && reference.Edge.Policy.Scope == ReferenceScope::kRuntime &&
           (reference.Edge.Policy.Load == ReferenceLoad::kHard || reference.Edge.Policy.Load == ReferenceLoad::kSoft) &&
           (reference.Edge.Policy.Location == ReferenceLocation::kLocal ||
            reference.Edge.Policy.Location == ReferenceLocation::kExternal);
}

[[nodiscard]] const BuildOutput* MaterialOutput(const BuildTask& task)
{
    if (task.Kind != BuildTaskKind::kMaterial || task.Outputs.size() != 1U || task.Registry() == nullptr)
    {
        return nullptr;
    }
    const auto& output = task.Outputs.front();
    const auto* source = task.Registry()->FindSourceAt(task.SourceKey);
    if (output.Kind != AssetKind::kMaterial || output.Id.SubId != 0U || source == nullptr ||
        source->Analysis.Id != output.Id.Asset || source->Analysis.Kind != AssetKind::kMaterial ||
        source->Analysis.References.size() != 1U ||
        !task.Registry()->MatchesCookReferences(output.Id, output.References))
    {
        return nullptr;
    }
    if (output.References.empty())
    {
        return source->Analysis.References.front().Policy.Scope == ReferenceScope::kEditorOnly ? &output : nullptr;
    }
    if (output.References.size() != 1U || output.References.front().Kind != AssetKind::kTexture ||
        !IsRuntimeResource(output.References.front()))
    {
        return nullptr;
    }
    return &output;
}
} // namespace

namespace detail
{
Json ReadRecipeEnvelope(std::span<const std::byte> bytes, std::size_t maxDepth)
{
    // DOM 在字符串回调前读取文本块，因此先逐项检查长度和容器边界。
    if (!HasRecipeEnvelope(bytes, maxDepth))
    {
        return {};
    }
    return Json::from_cbor(RecipeText(bytes), true, false);
}

// 固定槽顺序由 Scene 和 Material 的 v1 封套共享。
Json ResourceDescriptor(const asset_tools::PlannedReference& reference)
{
    const auto& id = std::get<ProductId>(reference.Edge.To);
    const auto& policy = reference.Edge.Policy;
    return Json::array({FormatAssetId(id.Asset), id.SubId, reference.Kind, policy.Load, policy.Location, policy.Scope});
}

bool MatchesResourceDescriptor(const Json& row, const asset_tools::PlannedReference& reference)
{
    return IsRuntimeResource(reference) && row.is_array() && row.size() == 6U && row.at(0).is_string() &&
           row.at(1).is_number_unsigned() && row.at(2).is_number_unsigned() && row.at(3).is_number_unsigned() &&
           row.at(4).is_number_unsigned() && row.at(5).is_number_unsigned() && row == ResourceDescriptor(reference);
}

Result<void> ValidateMaterial(const BuildTask& task, std::span<const std::byte> bytes)
{
    const auto* output = MaterialOutput(task);
    if (output == nullptr)
    {
        return RecipeError(task.SourceKey, "材质任务缺少有效的纹理声明");
    }
    constexpr std::size_t kMaxMaterialBytes = 256;
    if (bytes.size() > kMaxMaterialBytes)
    {
        return RecipeError(task.SourceKey, "材质 Recipe 超过 v1 封套大小限制");
    }
    const auto wire = ReadRecipeEnvelope(bytes, 2);
    if (!wire.is_array() || wire.size() != 4U || wire.at(0) != Json(kMagic) || !wire.at(1).is_number_unsigned() ||
        wire.at(1) != kVersion || wire.at(2) != FormatAssetId(output->Id.Asset) ||
        (output->References.empty() ? !wire.at(3).is_null()
                                    : !MatchesResourceDescriptor(wire.at(3), output->References.front())))
    {
        return RecipeError(task.SourceKey, "材质 Recipe 版本、身份或纹理绑定不符合任务");
    }
    return {};
}
} // namespace detail

Result<Bytes> EncodeMaterial(const BuildTask& task)
{
    const auto* output = MaterialOutput(task);
    if (output == nullptr)
    {
        return detail::RecipeError(task.SourceKey, "材质任务缺少有效的纹理声明");
    }
    Json texture;
    if (!output->References.empty())
    {
        texture = detail::ResourceDescriptor(output->References.front());
    }
    const auto wire =
        Json::to_cbor(Json::array({kMagic, kVersion, FormatAssetId(output->Id.Asset), std::move(texture)}));
    const auto bytes = std::as_bytes(std::span(wire));
    return Bytes(bytes.begin(), bytes.end());
}
} // namespace pg::build
