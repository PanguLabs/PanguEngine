#pragma once

#include "Catalog.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pg::deployment
{
using Bytes = std::vector<std::byte>;
using PhysicalFileIdentity = std::array<std::uint64_t, 3>;

struct IdentifiedFile
{
    Bytes Content;
    PhysicalFileIdentity Identity;
};

struct PhysicalFileStamp
{
    PhysicalFileIdentity Identity{};
    std::uint64_t Length{};
    // 保留宿主时间分量，仅与同一宿主的记录比较。
    std::array<std::int64_t, 2> Modified{};
    std::array<std::int64_t, 2> Changed{};

    bool operator==(const PhysicalFileStamp&) const = default;
};

struct StampedFile
{
    Bytes Content;
    PhysicalFileStamp Stamp;
};

#ifdef _WIN32
using NativeDirectoryHandle = void*;
#else
using NativeDirectoryHandle = int;
#endif

class Source
{
public:
    // 包读取器接收包根相对路径，并在分配前检查长度上限。
    using Reader = std::function<Checked<Bytes>(std::string_view name, std::uint64_t limit)>;

    explicit Source(Reader reader);

    // 关闭同一包的所有别名。仅已借到读取器的任务可完成，文件目录不受影响。
    void RetirePackage() const;
    [[nodiscard]] bool HasReader() const;
    [[nodiscard]] Checked<Bytes> Read(std::string_view name, std::uint64_t limit) const;
    // 工具校验真实来源时，文件身份和字节均从同一个固定句柄取得。
    [[nodiscard]] Checked<IdentifiedFile> ReadIdentifiedFile(std::string_view name, std::uint64_t limit) const;
    // 文件状态和实际字节来自同一个固定句柄，并在读取前后比较状态。
    [[nodiscard]] Checked<StampedFile> ReadStampedFile(std::string_view name, std::uint64_t limit) const;
    [[nodiscard]] Checked<PhysicalFileStamp> ReadFileStamp(std::string_view name) const;
    [[nodiscard]] Checked<Source> Bind(std::string_view directory) &&;

private:
    struct FileDirectory;
    struct Package;
    explicit Source(std::shared_ptr<const FileDirectory> directory);
    friend Checked<Source> OpenFiles(const std::filesystem::path& root);
    friend Checked<Source> OpenFilesFromHandle(NativeDirectoryHandle directory);
    friend std::optional<NativeDirectoryHandle> BorrowFileDirectory(const Source& source);

    std::shared_ptr<const FileDirectory> Directory;
    std::shared_ptr<Package> Pack;
    std::string Prefix;
};

[[nodiscard]] Checked<Source> OpenFiles(const std::filesystem::path& root);
// 工具可以从已验证的目录句柄建立文件读取器，读取器持有自己的副本。
[[nodiscard]] Checked<Source> OpenFilesFromHandle(NativeDirectoryHandle directory);
// 返回文件读取器持有的目录。借用期限由读取器的生命周期限定。
[[nodiscard]] std::optional<NativeDirectoryHandle> BorrowFileDirectory(const Source& source);
} // namespace pg::deployment
