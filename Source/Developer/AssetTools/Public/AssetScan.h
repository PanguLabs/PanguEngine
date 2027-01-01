#pragma once

#include <AssetIdentity.h>
#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::asset_tools
{
enum class AssetScope : std::uint8_t
{
    kRuntime = 1,
    kEditor = 2,
    kTool = 4,
    kAll = 7,
};

struct AssetMountDelivery
{
    std::string ProviderPluginId;
    bool Dlc{};
};

struct AssetMount
{
    std::string VirtualPrefix;
    std::filesystem::path PhysicalRoot;
    std::string Owner;
    AssetScope Scope{AssetScope::kAll};
    bool ReadOnly{true};
    // 同一原 Owner 可以通过不同交付单元挂载。缺省继承 Owner 的交付角色。
    std::optional<AssetMountDelivery> Delivery;
};

enum class FileRole : std::uint8_t
{
    kNativeSource,
    kExternalSource,
    kSidecar,
    kAuxiliary,
};

// 文件角色取决于折叠后的逻辑名，项目发现只需检查后缀，不读取源或计算摘要。
[[nodiscard]] std::optional<FileRole> ClassifyAssetFile(std::string_view foldedKey);

struct FileRecord
{
    std::string MountPrefix;
    std::filesystem::path Root;
    std::filesystem::path OriginalPath;
    std::string Key;
    FileRole Role{};
    std::string PairedKey;
    std::uint64_t Length{};
    std::uint64_t Digest{};
    // 仅用于同一宿主上的重读验证。
    std::array<std::uint64_t, 3> RootIdentity{};
    std::optional<std::array<std::uint64_t, 3>> PhysicalIdentity;
    // 辅助输入沿用作者路径重读。规范键取自通过句柄解析的实际路径。
    std::filesystem::path ResolvedPath{};
    // 按需输入的规范化访问键，用于检查链接展开前的路径冲突与别名。
    std::string AccessKey;

    bool operator==(const FileRecord&) const = default;
};

struct ScanMember
{
    std::string Key;
    std::filesystem::path Relative;
    bool operator==(const ScanMember&) const = default;
};

struct ScanResult
{
    // 路径无效、无法检查全部来源或名称有歧义时为 false。
    bool Complete{true};
    std::vector<FileRecord> Files;
    std::vector<AssetIssue> Issues;
    // 包括未解析为资产的目录项，用于复核原样成员集合。
    std::vector<ScanMember> Members;
};

[[nodiscard]] ScanResult ScanAssets(std::span<const AssetMount> mounts);

// 重新检查挂载根身份与边界，并核对读取内容的长度与摘要。
// 已知超限返回 kInputTooLarge，重读期间无法复现或核对既有记录返回 kInputChanged。
// 扫描和重读都不冻结外部写入。
[[nodiscard]] std::expected<std::string, AssetIssue> ReadAssetInput(const FileRecord& file,
                                                                    std::uint64_t maxBytes = UINT64_MAX);
[[nodiscard]] std::expected<void, AssetIssue> VerifyAssetInput(const FileRecord& file);

// 供分析器读取按需发现的辅助输入。路径相对于挂载根。
[[nodiscard]] std::expected<std::string, AssetIssue> ReadAssetInput(const AssetMount& mount,
                                                                    const std::filesystem::path& relative);

// 按需读取辅助输入，沿用来源扫描时的根身份，并返回本次读取的摘要。
// 读取失败时使用同轮扫描记录区分已观察的文件失效和未枚举的缺失输入。
[[nodiscard]] std::expected<FileRecord, AssetIssue> ReadAssetInput(const FileRecord& source,
                                                                   const std::filesystem::path& relative,
                                                                   std::span<const FileRecord> scannedFiles = {});
} // namespace pg::asset_tools
