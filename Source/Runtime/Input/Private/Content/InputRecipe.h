#pragma once

#include "MappingCodec.h"
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace pg::input::content
{
// JSON/CBOR 解析器需要带 char_traits 的迭代器。按字符借用原始字节，保留长度和内嵌零。
[[nodiscard]] inline std::string_view AsChars(std::span<const std::byte> bytes) noexcept
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- char 可读任意对象的字节表示。
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[nodiscard]] std::expected<std::vector<std::byte>, MappingError> EncodeRecipe(const MappingContext& mapping);

struct RecipeIssue
{
    std::optional<std::size_t> Binding;
    std::string_view Reason = "invalid or incomplete CBOR recipe";
};

// 非分配预检。原始块在解码前须保持存活且不可变，领域可据此在构造 DOM 前申请峰值预算。
class RecipeView final
{
public:
    [[nodiscard]] static std::expected<RecipeView, RecipeIssue> Inspect(std::span<const std::byte> bytes);
    [[nodiscard]] std::size_t FieldCount() const noexcept { return Fields; }
    [[nodiscard]] std::size_t BindingCount() const noexcept { return Bindings; }
    [[nodiscard]] std::span<const std::byte> Bytes() const noexcept { return Wire; }

private:
    explicit RecipeView(std::span<const std::byte> bytes)
        : Wire(bytes)
    {
    }
    std::span<const std::byte> Wire;
    std::size_t Fields{};
    std::size_t Bindings{};
};
[[nodiscard]] std::expected<MappingContext, MappingError> DecodeRecipe(MappingId expected, const RecipeView& recipe);
[[nodiscard]] std::expected<MappingContext, MappingError> DecodeRecipe(MappingId expected,
                                                                       std::span<const std::byte> bytes);
} // namespace pg::input::content
