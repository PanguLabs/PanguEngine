#include "SceneSourceFile.h"
#include <AssetFileSystem.h>
#include <AssetScan.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h> // IWYU pragma: keep
#include <fileapi.h>
#include <minwinbase.h>
#include <minwindef.h>
#include <winbase.h>
#include <winnt.h>
#include <winternl.h>
// Windows 用户态 SDK 未提供含 POSIX 替换语义的原生改名声明。
extern "C" NTSYSAPI NTSTATUS NTAPI NtSetInformationFile(HANDLE file, PIO_STATUS_BLOCK status, PVOID information,
                                                        ULONG size, ULONG informationClass);
#else
#include <cstdio>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <SceneContentTypes.h>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>

namespace pg::editor::detail
{
namespace
{
namespace fs = std::filesystem;
namespace files = asset_tools::detail;
using files::AssetFile;
using files::EditAccess;

// 同 AssetScan 的摘要。绑定句柄取得的身份与实际解码的字节，时间戳不参与判断。
[[nodiscard]] std::uint64_t Digest(std::string_view bytes)
{
    std::uint64_t hash = 14695981039346656037ULL;
    for (const char byte : bytes)
    {
        hash = (hash ^ static_cast<unsigned char>(byte)) * 1099511628211ULL;
    }
    return hash;
}

[[nodiscard]] std::optional<SceneInput> ReadBound(const files::AssetDirectory& parent, const AssetFile& file)
{
    const auto identity = file.Identity();
    if (!identity)
    {
        return {};
    }
    SceneInput input{.Version = {.Parent = parent.Identity, .File = *identity}, .Bytes = {}};
    std::array<char, 8192> buffer{};
    for (;;)
    {
        const auto count = file.Read(buffer);
        if (!count || *count > scene::kMaxSceneSourceBytes - input.Bytes.size())
        {
            return {};
        }
        if (*count == 0)
        {
            input.Version.Digest = Digest(input.Bytes);
            return input;
        }
        input.Bytes.append(buffer.data(), *count);
    }
}

[[nodiscard]] bool Protect(const AssetFile& file)
{
#ifdef _WIN32
    OVERLAPPED position{};
    return LockFileEx(file.Native(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD,
                      &position) != 0;
#else
    return flock(file.Native(), LOCK_EX | LOCK_NB) == 0;
#endif
}

[[nodiscard]] bool WriteTemporary(const AssetFile& file, std::string_view bytes)
{
#ifdef _WIN32
    DWORD count{};
    return WriteFile(file.Native(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) != 0 &&
           count == bytes.size() && FlushFileBuffers(file.Native()) != 0;
#else
    while (!bytes.empty())
    {
        const auto count = write(file.Native(), bytes.data(), bytes.size());
        if (count <= 0)
        {
            return false;
        }
        bytes.remove_prefix(static_cast<std::size_t>(count));
    }
    return fsync(file.Native()) == 0;
#endif
}

struct TemporaryScene
{
    const files::AssetDirectory* Parent;
    fs::path Name;
    const AssetFile* File;
    bool Published{};

    TemporaryScene(const files::AssetDirectory& parent, fs::path name, const AssetFile& file)
        : Parent(&parent)
        , Name(std::move(name))
        , File(&file)
    {
    }
    TemporaryScene(const TemporaryScene&) = delete;
    TemporaryScene& operator=(const TemporaryScene&) = delete;
    TemporaryScene(TemporaryScene&&) = delete;
    TemporaryScene& operator=(TemporaryScene&&) = delete;

    ~TemporaryScene()
    {
        if (Published)
        {
            return;
        }
#ifdef _WIN32
        FILE_DISPOSITION_INFO disposition{.DeleteFile = TRUE};
        SetFileInformationByHandle(File->Native(), FileDispositionInfo, &disposition, sizeof(disposition));
#else
        if (SameFile())
        {
            unlinkat(Parent->File.Native(), Name.c_str(), 0);
        }
#endif
    }

    [[nodiscard]] bool SameFile() const
    {
        const auto member = OpenEditFile(*Parent, Name, EditAccess::kRead);
        const auto id = File->Identity();
        return member && id && member->Identity() == *id;
    }

    [[nodiscard]] bool Publish(const fs::path& target)
    {
#ifdef _WIN32
        // 由临时句柄在同一目录改名。旧文件读者可以继续读完持有的版本。
        constexpr auto kOffset = offsetof(FILE_RENAME_INFO, FileName);
        const auto& name = target.native();
        const auto size = kOffset + ((name.size() + 1) * sizeof(wchar_t));
        std::vector<std::byte> buffer(size);
        FILE_RENAME_INFO rename{};
        constexpr DWORD kReplaceExisting = 1;
        constexpr DWORD kPosixSemantics = 2;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access) SDK 用联合体承载原生改名标志。
        rename.Flags = kReplaceExisting | kPosixSemantics;
        rename.FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
        std::ranges::copy(std::as_bytes(std::span{&rename, 1}).first(kOffset), buffer.begin());
        std::ranges::copy(std::as_bytes(std::span{name}), std::span(buffer).subspan(kOffset).begin());
        constexpr ULONG kFileRenameInformationEx = 65;
        IO_STATUS_BLOCK result{};
        Published = NtSetInformationFile(File->Native(), &result, buffer.data(), static_cast<ULONG>(size),
                                         kFileRenameInformationEx) >= 0;
#else
        const auto directory = Parent->File.Native();
        Published = SameFile() && renameat(directory, Name.c_str(), directory, target.c_str()) == 0;
#endif
        return Published;
    }
};
} // namespace

std::optional<SceneInput> ReadSceneVersion(const fs::path& path)
{
    const auto parent = files::OpenRoot(path.parent_path());
    if (!parent)
    {
        return {};
    }
    const auto file = OpenEditFile(**parent, path.filename(), EditAccess::kRead);
    return file ? ReadBound(**parent, *file) : std::nullopt;
}

std::expected<SceneVersion, SceneSaveFailure> ReplaceSceneVersion(const fs::path& path, const SceneVersion& expected,
                                                                  std::string_view bytes,
                                                                  const std::optional<asset_tools::FileRecord>& origin)
{
    const auto rootUnchanged = [&]
    {
        if (!origin)
        {
            return true;
        }
        const auto root = files::OpenRoot(origin->Root);
        return root && (*root)->Identity == origin->RootIdentity;
    };
    constexpr auto kChanged = std::unexpected(SceneSaveFailure::kChanged);
    constexpr auto kWrite = std::unexpected(SceneSaveFailure::kWrite);
    const auto parent = files::OpenRoot(path.parent_path());
    if (!parent || (*parent)->Identity != expected.Parent || !rootUnchanged())
    {
        return kChanged;
    }
    const auto name = path.filename();
    const auto input = OpenEditFile(**parent, name, EditAccess::kProtect);
    if (!input || input->Identity() != expected.File || !Protect(*input))
    {
        return kChanged;
    }
    static std::atomic<std::uint64_t> sequence{};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path temp =
        std::format(".pangu-scene-{}-{}.tmp", ticks, sequence.fetch_add(1, std::memory_order_relaxed));
    const auto output = OpenEditFile(**parent, temp, EditAccess::kCreate);
    if (!output)
    {
        return kWrite;
    }
    TemporaryScene pending(**parent, temp, *output);
    const auto identity = output->Identity();
    if (!identity || !WriteTemporary(*output, bytes))
    {
        return kWrite;
    }
    // 最终在写保护内复核旧句柄内容及目录项，成功后以临时句柄身份绑定下一次保存。
    const auto verified = ReadBound(**parent, *input);
    const auto live = files::OpenRoot(path.parent_path());
    const auto member = OpenEditFile(**parent, name, EditAccess::kRead);
    if (!verified || verified->Version != expected || !live || (*live)->Identity != expected.Parent ||
        !rootUnchanged() || !member || member->Identity() != expected.File)
    {
        return kChanged;
    }
    if (!pending.Publish(name))
    {
        return kWrite;
    }
    return SceneVersion{.Parent = expected.Parent, .File = *identity, .Digest = Digest(bytes)};
}
} // namespace pg::editor::detail
