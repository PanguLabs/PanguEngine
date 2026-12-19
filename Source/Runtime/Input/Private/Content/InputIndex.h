#pragma once

#include <InputMapping.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::input::content
{
struct InputIndexEntry
{
    MappingId Id;
    std::string Path;
    std::uint64_t Digest{};
};

struct InputIndex
{
    std::vector<InputIndexEntry> Entries;
    std::vector<MappingActivation> InitialMappings;
};

[[nodiscard]] std::uint64_t RecipeDigest(std::span<const std::byte> bytes) noexcept;
[[nodiscard]] std::string RecipeMember(MappingId id);
[[nodiscard]] std::string EncodeInputIndex(const InputIndex& index);
[[nodiscard]] std::expected<InputIndex, std::string> DecodeInputIndex(std::string_view text);
} // namespace pg::input::content
