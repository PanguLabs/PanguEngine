#pragma once

#include <AssetIdentity.h>
#include <Result.h>
#include <TaskScheduler.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

namespace pg::editor
{
class EditorAssetIndex;

struct PreviewStamp
{
    std::uint64_t Session{};
    std::uint64_t Revision{};
    std::uint64_t Attempt{};
    std::string Fingerprint;
    std::string Batch;
    std::string Target;
    bool operator==(const PreviewStamp&) const = default;
};

struct PreviewTools
{
    std::filesystem::path EngineRoot;
    std::filesystem::path BuildRoot;
    std::filesystem::path BuildTool;
    std::filesystem::path AssetTool;
    std::filesystem::path Converter;
    std::filesystem::path Patch;
    std::string Platform;
    std::string Architecture;
    std::string Configuration;
    std::string Variant;
    std::string Target;
};

struct PreviewRequest
{
    std::filesystem::path Project;
    std::filesystem::path Policy;
    std::uint64_t Revision{};
    std::string Fingerprint;
    PreviewTools Tools;
    std::vector<asset_tools::ProductId> Roots;
    std::shared_ptr<const EditorAssetIndex> Inputs;
    // 仅在 Work 调用中设置和使用。
    std::stop_token Stop;
};

struct PreviewProduct
{
    std::string InputHash;
    std::string ContentHash;
    bool Rebuilt{};
};

struct PreviewResult
{
    PreviewStamp Stamp;
    std::filesystem::path Payload{};
    scene::AssetId ProjectId{};
    std::string ManifestHash;
    std::string CatalogHash;
    std::string InputManifestHash;
    std::map<asset_tools::ProductId, PreviewProduct> Products;
    std::string Diagnostic;
    // 复扫也走同一队列，扫描成功与发布成功分别交付。
    std::shared_ptr<EditorAssetIndex> Scanned;
    std::string DiskFingerprint;
    std::string BuildFingerprint;
};

// 仅宿主线程提交、收取和排空。独立的有限调度器不占用 EngineHost 的进度线程。
class PreviewBuildQueue final
{
public:
    using Worker = std::function<PreviewResult(const PreviewRequest&, const PreviewStamp&)>;
    explicit PreviewBuildQueue(Worker worker, task::TaskProtection protection = {});
    ~PreviewBuildQueue();
    PreviewBuildQueue(const PreviewBuildQueue&) = delete;
    PreviewBuildQueue& operator=(const PreviewBuildQueue&) = delete;
    PreviewBuildQueue(PreviewBuildQueue&&) = delete;
    PreviewBuildQueue& operator=(PreviewBuildQueue&&) = delete;

    [[nodiscard]] pg::Result<PreviewStamp> Submit(PreviewRequest request);
    [[nodiscard]] std::optional<PreviewResult> TakeCurrent();
    [[nodiscard]] bool Idle();
    void NewSession();
    void BeginClose();
    [[nodiscard]] pg::Status Drain();

private:
    std::optional<task::TaskProtection> Protection;
    Worker Run;
    std::unique_ptr<task::TaskScheduler> Scheduler;
    std::uint64_t Session{};
    std::uint64_t Attempt{};
    struct Delivery;
    std::shared_ptr<Delivery> Current;
};
} // namespace pg::editor
