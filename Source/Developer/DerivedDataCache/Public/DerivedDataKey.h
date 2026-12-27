#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace pg::ddc
{
struct BuildKey
{
    std::array<std::byte, 32> Bytes{};

    bool operator==(const BuildKey&) const = default;
    [[nodiscard]] std::string ToHex() const;
};

struct ContentHash
{
    std::array<std::byte, 32> Bytes{};

    bool operator==(const ContentHash&) const = default;
    [[nodiscard]] std::string ToHex() const;
};

enum class DomainType : std::uint8_t
{
    kEngine,
    kNativeProject,
};

struct DomainRequest
{
    DomainType Type{};
    std::filesystem::path BuildRoot;
    // Engine 域传 Engine checkout，Native Project 域传实际项目工作区。
    std::filesystem::path Checkout;
};

struct Domain
{
    DomainType Type{};
    std::filesystem::path Root;
    std::filesystem::path Directory;
};

enum class ErrorStage : std::uint8_t
{
    kResolveDomain,
    kMakeBuildKey,
    kOpenCache,
    kReadRecord,
    kValidate,
    kGenerate,
    kWriteRecord,
};

enum class ErrorCode : std::uint8_t
{
    kInvalid,
    kNotFound,
    kIo,
    kCorrupt,
    kConflict,
    kBudgetExceeded,
    kBusy,
    kValidationUnavailable,
};

struct Error
{
    ErrorStage Stage{};
    std::filesystem::path Path;
    std::string Key;
    std::string Reason;
    ErrorCode Code{ErrorCode::kInvalid};
};

template <typename T>
using Result = std::expected<T, Error>;

struct Parameter
{
    std::string Name;
    std::string Value;
};

struct InputDigest
{
    std::string Name;
    ContentHash Hash;
};

struct ValueSpec
{
    std::string Name;
    std::string Format;
    std::uint32_t Version{};

    bool operator==(const ValueSpec&) const = default;
};

struct KeyInputs
{
    std::string Generator;
    std::uint32_t AlgorithmVersion{};
    std::uint32_t KeyFormatVersion{1};
    // 映射用逻辑名称，列表顺序不影响键。
    std::vector<Parameter> Parameters;
    std::vector<InputDigest> Inputs;
    std::vector<Parameter> TargetParameters;
    // 输出契约保留调用方声明的顺序。
    std::vector<ValueSpec> Values;
};

[[nodiscard]] Result<Domain> ResolveDomain(const DomainRequest& request);
[[nodiscard]] Result<BuildKey> MakeBuildKey(const KeyInputs& inputs);
[[nodiscard]] ContentHash HashBytes(std::span<const std::byte> bytes);
} // namespace pg::ddc
