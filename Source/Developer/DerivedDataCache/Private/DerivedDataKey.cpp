#include "DerivedDataKey.h"

#include "Sha256.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::ddc
{
namespace
{
namespace fs = std::filesystem;

std::string EncodeHex(std::span<const std::byte> bytes)
{
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string output;
    output.reserve(bytes.size() * 2);
    for (const auto byte : bytes)
    {
        const auto value = std::to_integer<unsigned>(byte);
        output += kDigits.at(value >> 4U);
        output += kDigits.at(value & 0x0fU);
    }
    return output;
}

enum class KeyTag : std::uint8_t
{
    kText = 1,
    kVersion = 2,
    kDigest = 3,
    kParameters = 4,
    kInputs = 5,
    kTargetParameters = 6,
    kValues = 7,
};

class KeyEncoding
{
public:
    void WriteText(std::string_view text) { WriteField(KeyTag::kText, std::as_bytes(std::span{text})); }

    void WriteVersion(std::uint32_t version)
    {
        WriteHeader(KeyTag::kVersion, sizeof(version));
        WriteNumber(version, sizeof(version));
    }

    void WriteDigest(const ContentHash& hash) { WriteField(KeyTag::kDigest, hash.Bytes); }

    void WriteCollection(KeyTag tag, std::size_t count) { WriteHeader(tag, count); }

    [[nodiscard]] BuildKey Digest() const { return {HashBytes(Bytes).Bytes}; }

private:
    void WriteNumber(std::uint64_t number, std::size_t width)
    {
        constexpr unsigned kByteBits = 8;
        for (auto remaining = width; remaining > 0; --remaining)
        {
            Bytes.push_back(static_cast<std::byte>(number >> ((remaining - 1) * kByteBits)));
        }
    }

    // 字段记录字节数，集合记录条目数。长度和版本均固定为大端。
    void WriteHeader(KeyTag tag, std::uint64_t length)
    {
        Bytes.push_back(static_cast<std::byte>(tag));
        WriteNumber(length, sizeof(length));
    }

    void WriteField(KeyTag tag, std::span<const std::byte> bytes)
    {
        WriteHeader(tag, bytes.size());
        Bytes.append_range(bytes);
    }

    std::vector<std::byte> Bytes;
};

std::unexpected<Error> DuplicateName(std::string_view section, const std::string& name)
{
    return std::unexpected(Error{
        .Stage = ErrorStage::kMakeBuildKey,
        .Key = name,
        .Reason = std::string(section) + " 中的名称重复",
    });
}

template <typename Entry, typename WriteValue>
Result<void> WriteMap(KeyEncoding& output, KeyTag tag, std::string_view section, const std::vector<Entry>& entries,
                      WriteValue writeValue)
{
    std::vector<const Entry*> ordered;
    ordered.reserve(entries.size());
    for (const auto& entry : entries)
    {
        ordered.push_back(&entry);
    }
    std::ranges::sort(ordered, {}, &Entry::Name);
    output.WriteCollection(tag, ordered.size());
    const Entry* previous = nullptr;
    for (const auto* entry : ordered)
    {
        if (previous != nullptr && previous->Name == entry->Name)
        {
            return DuplicateName(section, entry->Name);
        }
        output.WriteText(entry->Name);
        writeValue(*entry);
        previous = entry;
    }
    return {};
}

std::unexpected<Error> DomainFailure(const fs::path& path, std::string reason)
{
    return std::unexpected(Error{.Stage = ErrorStage::kResolveDomain, .Path = path, .Reason = std::move(reason)});
}

Result<void> CheckDirectory(const fs::path& path)
{
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found && (!error || error == std::errc::no_such_file_or_directory))
    {
        // 冷缓存下尚未存在的目录由存储端创建。
        return {};
    }
    if (error)
    {
        return DomainFailure(path, error.message());
    }
    if (fs::is_symlink(status))
    {
        return DomainFailure(path, "域路径包含链接");
    }
    if (!fs::is_directory(status))
    {
        return DomainFailure(path, "域路径包含非目录项");
    }
    const auto actual = fs::canonical(path, error);
    if (error)
    {
        return DomainFailure(path, error.message());
    }
    // 也拒绝被宿主报告为目录的重解析点，避免把两个域映射到同一目录。
    if (actual != path)
    {
        return DomainFailure(path, "域路径被重定向");
    }
    return {};
}
} // namespace

std::string BuildKey::ToHex() const { return EncodeHex(Bytes); }

std::string ContentHash::ToHex() const { return EncodeHex(Bytes); }

ContentHash HashBytes(std::span<const std::byte> bytes) { return ComputeSha256(bytes); }

Result<Domain> ResolveDomain(const DomainRequest& request)
{
    if (!request.Checkout.is_absolute())
    {
        return DomainFailure(request.Checkout, "checkout 必须使用绝对路径");
    }
    if (!request.BuildRoot.is_absolute())
    {
        return DomainFailure(request.BuildRoot, "BuildRoot 必须使用绝对路径");
    }
    std::error_code error;
    const auto root = fs::canonical(request.Checkout, error);
    if (error)
    {
        return DomainFailure(request.Checkout, error.message());
    }
    if (!fs::is_directory(root, error))
    {
        return DomainFailure(root, error ? error.message() : "checkout 不是目录");
    }
    const auto buildRoot = fs::weakly_canonical(request.BuildRoot, error);
    if (error)
    {
        return DomainFailure(request.BuildRoot, error.message());
    }
    if (auto checked = CheckDirectory(buildRoot); !checked)
    {
        return std::unexpected(std::move(checked.error()));
    }

    std::string_view type;
    switch (request.Type)
    {
    case DomainType::kEngine:
        type = "Engine";
        break;
    case DomainType::kNativeProject:
        type = "NativeProject";
        break;
    default:
        return DomainFailure(request.BuildRoot, "未知缓存域类型");
    }
    const auto canonicalPath = root.generic_u8string();
    const auto identity = HashBytes(std::as_bytes(std::span{canonicalPath})).ToHex();
    auto directory = buildRoot;
    for (const auto component : {std::string_view{"DerivedDataCache"}, type, std::string_view{identity}})
    {
        directory /= component;
        if (auto checked = CheckDirectory(directory); !checked)
        {
            return std::unexpected(std::move(checked.error()));
        }
    }
    return Domain{.Type = request.Type, .Root = root, .Directory = std::move(directory)};
}

Result<BuildKey> MakeBuildKey(const KeyInputs& inputs)
{
    KeyEncoding output;
    output.WriteText("Pangu.DDC.BuildKey");
    output.WriteVersion(inputs.KeyFormatVersion);
    output.WriteText(inputs.Generator);
    output.WriteVersion(inputs.AlgorithmVersion);
    const auto writeParameter = [&output](const Parameter& parameter) { output.WriteText(parameter.Value); };
    if (auto written = WriteMap(output, KeyTag::kParameters, "Parameters", inputs.Parameters, writeParameter); !written)
    {
        return std::unexpected(std::move(written.error()));
    }
    if (auto written = WriteMap(output, KeyTag::kInputs, "Inputs", inputs.Inputs,
                                [&output](const InputDigest& input) { output.WriteDigest(input.Hash); });
        !written)
    {
        return std::unexpected(std::move(written.error()));
    }
    if (auto written =
            WriteMap(output, KeyTag::kTargetParameters, "TargetParameters", inputs.TargetParameters, writeParameter);
        !written)
    {
        return std::unexpected(std::move(written.error()));
    }

    std::set<std::string_view> names;
    output.WriteCollection(KeyTag::kValues, inputs.Values.size());
    for (const auto& value : inputs.Values)
    {
        if (!names.insert(value.Name).second)
        {
            return DuplicateName("Values", value.Name);
        }
        output.WriteText(value.Name);
        output.WriteText(value.Format);
        output.WriteVersion(value.Version);
    }
    return output.Digest();
}
} // namespace pg::ddc
