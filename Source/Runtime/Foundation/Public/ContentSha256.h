#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>

namespace pg::asset
{
namespace sha256_detail
{
inline constexpr std::size_t kBlockSize = 64;
inline constexpr unsigned kByteBits = 8;
using State = std::array<std::uint32_t, 8>;

// FIPS 180-4 的 SHA-256 初始状态与轮常量。
inline constexpr State kInitialState{
    0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
};
inline constexpr std::array<std::uint32_t, 64> kRoundConstants{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

inline void Compress(State& state, std::span<const std::byte, kBlockSize> block)
{
    std::array<std::uint32_t, kRoundConstants.size()> schedule{};
    constexpr auto kBlockWords = kBlockSize / sizeof(std::uint32_t);
    for (std::size_t index = 0; index < kBlockWords; ++index)
    {
        auto& word = schedule.at(index);
        for (const auto byte : block.subspan(index * sizeof(word), sizeof(word)))
        {
            word = (word << kByteBits) | std::to_integer<std::uint32_t>(byte);
        }
    }
    for (std::size_t index = kBlockWords; index < schedule.size(); ++index)
    {
        const auto x = schedule.at(index - 15);
        const auto y = schedule.at(index - 2);
        const auto sigma0 = std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3U);
        const auto sigma1 = std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10U);
        schedule.at(index) = schedule.at(index - 16) + sigma0 + schedule.at(index - 7) + sigma1;
    }

    auto [a, b, c, d, e, f, g, h] = state;
    for (std::size_t round = 0; round < schedule.size(); ++round)
    {
        const auto sigma1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
        const auto choose = (e & f) ^ (~e & g);
        const auto temp1 = h + sigma1 + choose + kRoundConstants.at(round) + schedule.at(round);
        const auto sigma0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
        const auto majority = (a & b) ^ (a & c) ^ (b & c);
        h = g;
        g = f;
        f = e;
        e = d + temp1;
        d = c;
        c = b;
        b = a;
        a = temp1 + sigma0 + majority;
    }
    const State working{a, b, c, d, e, f, g, h};
    for (std::size_t index = 0; index < state.size(); ++index)
    {
        state.at(index) += working.at(index);
    }
}

inline void Finish(State& state, std::span<const std::byte> tail, std::uint64_t bitLength)
{
    std::array<std::byte, kBlockSize> block{};
    std::ranges::copy(tail, block.begin());
    block.at(tail.size()) = std::byte{0x80};
    if (tail.size() >= block.size() - sizeof(bitLength))
    {
        Compress(state, block);
        block.fill(std::byte{});
    }
    for (std::size_t offset = 0; offset < sizeof(bitLength); ++offset)
    {
        block.at(block.size() - 1 - offset) = static_cast<std::byte>(bitLength >> (offset * kByteBits));
    }
    Compress(state, block);
}
} // namespace sha256_detail

[[nodiscard]] inline std::array<std::byte, 32> ContentSha256(std::span<const std::byte> bytes)
{
    using namespace sha256_detail;
    const auto bitLength = static_cast<std::uint64_t>(bytes.size()) * kByteBits;
    State state = kInitialState;
    while (bytes.size() >= kBlockSize)
    {
        Compress(state, bytes.first<kBlockSize>());
        bytes = bytes.subspan(kBlockSize);
    }
    Finish(state, bytes, bitLength);

    std::array<std::byte, 32> hash{};
    auto output = hash.rbegin();
    for (const auto word : std::ranges::reverse_view(state))
    {
        for (std::size_t offset = 0; offset < sizeof(word); ++offset)
        {
            *output++ = static_cast<std::byte>(word >> (offset * kByteBits));
        }
    }
    return hash;
}
} // namespace pg::asset
