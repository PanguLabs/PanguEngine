#pragma once

#include <AssetBuildTask.h>
#include <AssetCookPlan.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>

namespace pg::asset_tools
{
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
    [[nodiscard]] std::expected<CookPlan, CookError> Plan(const RefreshResult& refreshed,
                                                          CookSelection selection) const;
    [[nodiscard]] Result<void> Revalidate(const CookPlan& plan) const;
    [[nodiscard]] Result<void> Revalidate(const CookPlan& plan, std::span<const FileRecord> extraInputs) const;

private:
    friend Result<CookSession> BeginCook(const ScanRequest& scan, const std::filesystem::path& destination);
    struct State;
    explicit CookSession(std::unique_ptr<State> state);
    std::unique_ptr<State> Session;
};

// ScanRequest 借用的分析数据须保持有效且不变，直至会话结束。
[[nodiscard]] Result<CookSession> BeginCook(const ScanRequest& scan, const std::filesystem::path& destination);
} // namespace pg::asset_tools
