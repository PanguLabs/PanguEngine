#include "PublishedState.h"

#include <AssetBuildTask.h>
#include <AssetCookSession.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h> // IWYU pragma: keep
#include <corecrt_io.h>
#include <corecrt_wstdio.h>
#include <stdio.h>
#include <winbase.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace pg::asset_tools::detail
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;
constexpr std::string_view kName = "published.cbor";

[[nodiscard]] bool ValidHash(std::string_view value)
{
    return value.size() == 64 &&
           std::ranges::all_of(value, [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); });
}

[[nodiscard]] std::uint64_t Digest(std::span<const std::uint8_t> bytes)
{
    constexpr std::uint64_t kOffset = 14695981039346656037ULL;
    constexpr std::uint64_t kPrime = 1099511628211ULL;
    auto hash = kOffset;
    for (const auto byte : bytes)
    {
        hash = (hash ^ byte) * kPrime;
    }
    return hash;
}

[[nodiscard]] std::optional<std::uint64_t> EntryDigest(const fs::path& root)
{
    const auto path = root / "Current.json";
    std::error_code error;
    if (!fs::is_regular_file(fs::symlink_status(path, error)) || fs::hard_link_count(path, error) != 1)
    {
        return {};
    }
    const auto length = fs::file_size(path, error);
    constexpr std::uint64_t kMaxEntrySize = 4ULL * 1024ULL * 1024ULL;
    if (error || length == 0 || length > kMaxEntrySize)
    {
        return {};
    }
    Bytes entry(static_cast<std::size_t>(length));
    std::ifstream stream(path, std::ios::binary);
    // std::istream 通过 char 读取入口字节。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    stream.read(reinterpret_cast<char*>(entry.data()), static_cast<std::streamsize>(entry.size()));
    if (!stream || stream.peek() != std::char_traits<char>::eof() || stream.bad())
    {
        return {};
    }
    return Digest(entry);
}

[[nodiscard]] Bytes Encode(const fs::path& root, const PublicationIdentity& identity, const PublishedPair& pair)
{
    if (root.empty() || identity.ProjectId.empty() || identity.Target.empty() || !ValidHash(pair.CatalogHash) ||
        !ValidHash(pair.InputManifestHash))
    {
        return {};
    }
    const auto entry = EntryDigest(root);
    if (!entry)
    {
        return {};
    }
    constexpr unsigned kVersion = 1;
    auto payload = Json::to_cbor(Json::array(
        {identity.ProjectId, identity.Target, AssetPathUtf8(root), *entry, pair.CatalogHash, pair.InputManifestHash}));
    const auto length = payload.size();
    const auto digest = Digest(payload);
    return Json::to_cbor(Json::array({kVersion, length, digest, Json::binary(std::move(payload))}));
}

[[nodiscard]] bool Matches(const fs::path& file, const Bytes& expected)
{
    std::error_code error;
    if (expected.empty() || !fs::is_regular_file(fs::symlink_status(file, error)) ||
        fs::hard_link_count(file, error) != 1 || fs::file_size(file, error) != expected.size() || error)
    {
        return false;
    }
    // std::istream 通过 char 读取 CBOR 字节。
    Bytes actual(expected.size());
    std::ifstream stream(file, std::ios::binary);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    stream.read(reinterpret_cast<char*>(actual.data()), static_cast<std::streamsize>(actual.size()));
    return stream && stream.peek() == std::char_traits<char>::eof() && !stream.bad() && actual == expected;
}

[[nodiscard]] std::unexpected<AssetIssue> Fail(std::string reason)
{
    return std::unexpected(AssetIssue{
        .Category = AssetIssueCategory::kUnreadable,
        .Location = std::string{kName},
        .Reason = std::move(reason),
    });
}
} // namespace

std::optional<PublishedPair> ReadPublishedState(const fs::path& directory, const fs::path& root,
                                                const PublicationIdentity& identity, const PublishedPair& actual)
{
    // 入口已由调用方验证。按其真实绑定重建封套，损坏记录无需解析。
    return Matches(directory / kName, Encode(root, identity, actual)) ? std::optional{actual} : std::nullopt;
}

Result<void> WritePublishedState(const fs::path& directory, const fs::path& root, const PublicationIdentity& identity,
                                 const PublishedPair& pair)
{
    const auto bytes = Encode(root, identity, pair);
    if (bytes.empty())
    {
        return Fail("缺少有效的发布身份或摘要");
    }
    const auto destination = directory / kName;
    if (Matches(destination, bytes))
    {
        return {};
    }
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto staged = directory / ("published.cbor.tmp-" + std::to_string(stamp));
#ifdef _WIN32
    std::FILE* opened{};
    if (_wfopen_s(&opened, staged.c_str(), L"wbx") != 0)
    {
        return Fail("无法独占创建发布记录临时文件");
    }
#else
    auto* const opened = std::fopen(staged.c_str(), "wbx");
#endif
    std::unique_ptr<std::FILE, decltype(&std::fclose)> stream{opened, &std::fclose};
    if (stream == nullptr)
    {
        return Fail("无法独占创建发布记录临时文件");
    }
    const bool flushed =
        std::fwrite(bytes.data(), 1, bytes.size(), stream.get()) == bytes.size() && std::fflush(stream.get()) == 0;
#ifdef _WIN32
    const bool synced = flushed && _commit(_fileno(stream.get())) == 0;
#else
    const bool synced = flushed && fsync(fileno(stream.get())) == 0;
#endif
    const bool closed = std::fclose(stream.release()) == 0;
    std::error_code error;
    if (closed && synced && Matches(staged, bytes))
    {
#ifdef _WIN32
        if (MoveFileExW(staged.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0)
        {
            return {};
        }
#else
        fs::rename(staged, destination, error);
        if (!error)
        {
            const auto handle = open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
            if (handle >= 0)
            {
                const bool directorySynced = fsync(handle) == 0;
                if (close(handle) == 0 && directorySynced)
                {
                    return {};
                }
            }
            return Fail("发布记录已切换，但数据库目录同步失败");
        }
#endif
    }
    fs::remove(staged, error);
    return Fail("无法同步或替换发布记录");
}
} // namespace pg::asset_tools::detail
