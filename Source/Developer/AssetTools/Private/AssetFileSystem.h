#pragma once

#include <AssetIdentity.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::asset_tools::detail
{
using PhysicalIdentity = std::array<std::uint64_t, 3>;

enum class EntryKind : std::uint8_t
{
    kUnknown,
    kDirectory,
    kFile,
    kLink,
    kOther,
};

class AssetFile
{
public:
#ifdef _WIN32
    using NativeHandle = void*;
    static constexpr void* kClosed = nullptr;
#else
    using NativeHandle = int;
    static constexpr NativeHandle kClosed = -1;
#endif
    AssetFile() = default;
    explicit AssetFile(NativeHandle handle);
    AssetFile(const AssetFile&) = delete;
    AssetFile& operator=(const AssetFile&) = delete;
    AssetFile(AssetFile&& other) noexcept;
    AssetFile& operator=(AssetFile&& other) noexcept;
    ~AssetFile();

    [[nodiscard]] NativeHandle Native() const { return Handle; }
    [[nodiscard]] std::expected<PhysicalIdentity, std::error_code> Identity() const;
    [[nodiscard]] std::expected<std::size_t, std::error_code> Read(std::span<char> buffer) const;

private:
    NativeHandle Handle{kClosed};
};

// 共享祖先句柄以便展开相对链接中的 ..，祖先链以挂载根结束。
struct AssetDirectory
{
    std::shared_ptr<const AssetDirectory> Parent;
    AssetFile File;
    PhysicalIdentity Identity;
    std::filesystem::path Component;
};

using Directory = std::shared_ptr<const AssetDirectory>;

struct ResolvedEntry
{
    EntryKind Kind{};
    Directory Folder;
    AssetFile File;
    std::filesystem::path Relative{};
};

struct DiskEntry
{
    std::filesystem::path Name;
    EntryKind Kind{};
};

struct DirectoryEntries
{
    std::vector<DiskEntry> Entries;
    std::error_code Error;
};

enum class ParentTraversal : std::uint8_t
{
    kDisallow,
    kWithinMount,
};

[[nodiscard]] std::expected<Directory, std::error_code> OpenRoot(const std::filesystem::path& canonical);
// 编辑器在已绑定目录下打开单个普通文件，禁止跟随链接。创建时仅接受不存在的名称。
enum class EditAccess : std::uint8_t
{
    kRead,
    kProtect,
    kCreate,
    kStage,
    kTransfer,
};
[[nodiscard]] std::expected<AssetFile, std::error_code>
OpenEditFile(const AssetDirectory& directory, const std::filesystem::path& name, EditAccess access);
[[nodiscard]] bool WriteEditFile(const AssetFile& file, std::string_view bytes);
[[nodiscard]] bool TransferEditFile(const AssetDirectory& parent, const std::filesystem::path& name,
                                    const AssetFile& file, const AssetDirectory& target,
                                    const std::filesystem::path& destination);
[[nodiscard]] bool RemoveEditFile(const AssetDirectory& parent, const std::filesystem::path& name,
                                  const AssetFile& file);
[[nodiscard]] DirectoryEntries ListDirectory(const AssetDirectory& directory);
[[nodiscard]] std::expected<ResolvedEntry, AssetIssue>
ResolveEntry(const Directory& root, Directory parent, const std::filesystem::path& canonicalRoot,
             const std::filesystem::path& relative, std::string_view key, std::string_view location, bool readFile,
             ParentTraversal traversal = ParentTraversal::kDisallow);
} // namespace pg::asset_tools::detail
