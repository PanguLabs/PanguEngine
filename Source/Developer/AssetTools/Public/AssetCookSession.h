#pragma once

#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>

namespace pg::asset_tools
{
struct PublishedPair
{
    std::string CatalogHash;
    std::string InputManifestHash;
    bool operator==(const PublishedPair&) const = default;
};

struct PublicationIdentity
{
    std::string ProjectId;
    std::string Target;
};

class CookSession
{
public:
    CookSession(const CookSession&) = delete;
    CookSession& operator=(const CookSession&) = delete;
    CookSession(CookSession&&) noexcept;
    CookSession& operator=(CookSession&&) noexcept;
    ~CookSession();

    [[nodiscard]] RefreshResult Refresh();
    [[nodiscard]] const std::filesystem::path& Destination() const;
    [[nodiscard]] Result<void> LockPublicationDestination(const std::filesystem::path& destination);
    [[nodiscard]] Result<void> RecordPublication(const PublishedPair& pair);
    // 调用方应从实际入口及其目录验证当前摘要对。
    [[nodiscard]] Result<std::optional<PublishedPair>> ReadPublication(const PublishedPair& actual) const;
    [[nodiscard]] std::expected<CookPlan, CookError> Plan(const RefreshResult& refreshed,
                                                          CookSelection selection) const;
    [[nodiscard]] Result<void> Revalidate(const CookPlan& plan) const;
    [[nodiscard]] Result<void> Revalidate(const CookPlan& plan, std::span<const FileRecord> extraInputs) const;

private:
    friend Result<CookSession> BeginCook(const ScanRequest& scan, const std::filesystem::path& destination,
                                         PublicationIdentity identity);
    struct State;
    explicit CookSession(std::unique_ptr<State> state);
    std::unique_ptr<State> Session;
};

// ScanRequest 借用的分析数据须保持有效且不变，直至会话结束。
[[nodiscard]] Result<CookSession> BeginCook(const ScanRequest& scan, const std::filesystem::path& destination,
                                            PublicationIdentity identity = {});
} // namespace pg::asset_tools
