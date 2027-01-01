#pragma once
#include <PreviewBuildQueue.h>
#include <SceneContentTypes.h>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pg::editor
{
[[nodiscard]] PreviewTools ConfiguredPreviewTools();
// 同步重读挂载成员、文件和辅助输入，仅在实际交付候选时调用。
[[nodiscard]] bool VerifyPreviewInputs(const EditorAssetIndex& assets);
// 交付前把实际打开的 Bundle 入口和逐产品证据重新绑定到已验证的发布回执。
[[nodiscard]] bool VerifyPreviewPublication(const PreviewResult& result, std::span<const std::byte> entry);

struct PreviewWorker
{
    [[nodiscard]] static PreviewResult Run(const PreviewRequest& request, const PreviewStamp& stamp);
};

// 仅编辑线程。目录通知和显式保存只唤醒扫描，是否构建取决于完整内容复扫。
class PreviewMonitor final
{
public:
    PreviewMonitor(std::filesystem::path project, const std::filesystem::path& policy, PreviewTools tools,
                   task::TaskProtection protection = {});
    void Wake() noexcept;
    void NewSession();
    [[nodiscard]] std::optional<PreviewResult> Pump(EditorAssetIndex& assets, std::uint64_t revision,
                                                    std::span<const asset_tools::ProductId> roots, bool dirty);
    [[nodiscard]] const std::string& Diagnostic() const noexcept { return Error; }
    [[nodiscard]] bool IsCurrent(const PreviewStamp& stamp) const noexcept
    {
        return Published && Published->Stamp == stamp && PublishedDisk == LastDisk &&
               stamp.Revision == Request.Revision && stamp.Target == Request.Tools.Target && !Candidate &&
               (!Pending || Pending->Fingerprint.empty());
    }
    [[nodiscard]] bool ValidateDelivery(const EditorAssetIndex& assets, const PreviewResult& result) const;
    [[nodiscard]] pg::Status Close();

private:
    friend struct PreviewMonitorTestAccess;
    struct Watch;
    std::shared_ptr<Watch> Changes;
    void Schedule(const EditorAssetIndex& assets, std::string fingerprint);
    PreviewBuildQueue Queue;
    PreviewRequest Request;
    std::optional<PreviewStamp> Pending;
    std::optional<PreviewResult> Candidate;
    std::optional<PreviewResult> Published;
    std::string LastDisk;
    std::string PublishedDisk;
    std::chrono::steady_clock::time_point Next;
    std::uint64_t Epoch{};
    bool Dirty{};
    std::string Error;
};
} // namespace pg::editor
