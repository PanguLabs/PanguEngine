#pragma once

#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <AssetRegistry.h>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace pg::asset_tools
{
namespace author
{
struct Policy;
struct Decoder;
} // namespace author

struct AuthorRenderDefaults
{
    std::map<std::string, ProductId, std::less<>> Roles;
    std::set<ProductId> OptionalTextures;
};

// 策略只描述可读的根。编辑写入还须由宿主以独立的 Project 实体根白名单授权，Engine 和 Plugin 始终只读。
class AuthorProject
{
public:
    [[nodiscard]] AssetId ProjectId() const;
    // 编辑前复核本轮清单、策略和选用的 Schema，拒绝沿用过期的引用与挂载信息。
    [[nodiscard]] bool InputsUnchanged() const;
    [[nodiscard]] bool RequiresExternalValidation() const;
    [[nodiscard]] std::string_view UnverifiedExternalLocation() const;
    [[nodiscard]] std::vector<std::string> DefaultLocations(AssetId id) const;
    [[nodiscard]] const std::filesystem::path& ProjectRoot() const&;
    [[nodiscard]] const std::filesystem::path& ProjectRoot() const&& = delete;
    [[nodiscard]] const AuthorRenderDefaults& RenderDefaults() const&;
    [[nodiscard]] const AuthorRenderDefaults& RenderDefaults() const&& = delete;
    // 视图借用本策略的不可变存储，最后一个持有者释放后失效。导入预设由 Registry 在同轮扫描解析。
    [[nodiscard]] ScanRequest Scan() const&;
    [[nodiscard]] ScanRequest Scan() const&& = delete;
    [[nodiscard]] CookSelection Selection() const&;
    [[nodiscard]] CookSelection Selection() const&& = delete;

private:
    friend struct author::Decoder;
    friend Result<std::string> PreviewFingerprint(const AuthorProject& project, const RegistrySnapshot& snapshot,
                                                  std::span<const ProductId> roots);
    explicit AuthorProject(std::shared_ptr<const author::Policy> policy);
    std::shared_ptr<const author::Policy> Data;
};

[[nodiscard]] Result<AuthorProject> ReadAuthorProject(const std::filesystem::path& manifest,
                                                      const std::filesystem::path& policy, std::string_view target);
// roots 是工作区新增的磁盘产品，自动合并已保存的入口。指纹绑定分析平台，完整部署目标由 Stage 回执单独核验。
[[nodiscard]] Result<std::string> PreviewFingerprint(const AuthorProject& project, const RegistrySnapshot& snapshot,
                                                     std::span<const ProductId> roots);
} // namespace pg::asset_tools
