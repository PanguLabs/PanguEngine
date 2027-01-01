#pragma once
#include <AssetBudget.h>
#include <AssetError.h>
#include <AssetLoadHandle.h>
#include <AssetUpdate.h>
#include <AuthorProject.h>
#include <EditorAssetIndex.h>
#include <PreviewBuildQueue.h>
#include <Result.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pg::editor
{
struct ProductEdge
{
    asset_tools::ProductId Id;
    std::string Kind;
    bool Soft{};
    bool External{};
    bool operator==(const ProductEdge&) const = default;
};

// 来源字段描述实际可重开的版本。失败链属于最近一次提案，旧版本仍可能匹配所查询的摘要。
struct ProductState
{
    std::string Kind;
    std::string Batch;
    std::string InputHash;
    std::string ContentHash;
    bool Accepted{};
    std::vector<asset::UpdateFailure> Failures;
    std::vector<ProductEdge> Dependencies;
};

class EditorAssetAccess
{
public:
    EditorAssetAccess() = default;
    virtual ~EditorAssetAccess() = default;
    EditorAssetAccess(const EditorAssetAccess&) = delete;
    EditorAssetAccess& operator=(const EditorAssetAccess&) = delete;
    EditorAssetAccess(EditorAssetAccess&&) = delete;
    EditorAssetAccess& operator=(EditorAssetAccess&&) = delete;

    // 只允许宿主线程在帧间调用。回调仅同步使用，退出帧循环前撤销。
    using Validator = std::function<bool(const PreviewResult&)>;
    void SetCurrent(Validator current) { Current = std::move(current); }
    [[nodiscard]] virtual pg::Result<asset::UpdateReport> Accept(const PreviewResult& result,
                                                                 asset::UpdateReason reason) = 0;
    // 空摘要查询当前已接纳来源，不表示 GPU 已就绪。
    [[nodiscard]] virtual ProductState Check(asset_tools::ProductId product, std::string_view fingerprint) const = 0;
    [[nodiscard]] virtual asset::AssetStats Inspect() const = 0;
    [[nodiscard]] virtual pg::Status Close() = 0;

    // 只记录通过发布校验、交由宿主处理的目标。部分成功仍保留失败组应当命中的摘要。
    struct Publication
    {
        scene::AssetId Project;
        std::uint64_t Domain{};
        asset_tools::AuthorRenderDefaults Defaults;
        std::shared_ptr<const asset_tools::RegistrySnapshot> Snapshot;
        std::map<asset_tools::ProductId, PreviewProduct> Products;
    };
    void RecordPublication(const EditorAssetIndex& index, const PreviewResult& result)
    {
        if (index.Author() == nullptr || index.Disk().Stale || index.Author()->ProjectId() != result.ProjectId)
        {
            Expected = {};
            return;
        }
        Expected = {
            .Project = result.ProjectId,
            .Domain = Inspect().Domain,
            .Defaults = index.Author()->RenderDefaults(),
            .Snapshot = index.Disk().Snapshot,
            .Products = result.Products,
        };
    }
    [[nodiscard]] const Publication& Published() const noexcept { return Expected; }
    [[nodiscard]] virtual pg::Status Retry(const asset::LoadReport& /*failure*/)
    {
        return std::unexpected(asset::MakeAssetError(asset::AssetError::kInvalidHandle));
    }

protected:
    [[nodiscard]] bool IsCurrent(const PreviewResult& result) const { return Current && Current(result); }

private:
    Validator Current;
    Publication Expected;
};

// 磁盘发布和宿主接纳分开。部分拒绝也保留整份提案，让管理器按实际来源重新分组。
class PreviewDelivery final
{
public:
    void ConsumerExited() noexcept { Released = true; }
    void Reset() noexcept
    {
        Pending.reset();
        Released = false;
    }

    // 普通帧没有交付时不重读磁盘。设备重建和消费者退出各允许一次重试。
    [[nodiscard]] std::optional<pg::Result<asset::UpdateReport>>
    Pump(EditorAssetAccess& access, std::optional<PreviewResult> next, std::uint64_t device,
         EditorAssetAccess::Validator current, const EditorAssetIndex* index = nullptr)
    {
        if (next)
        {
            Pending = std::move(next);
        }
        else if (!Pending || (Device == device && !Released))
        {
            return {};
        }
        else if (!current || !current(*Pending))
        {
            Reset();
            return {};
        }
        Released = false;
        Device = device;
        access.SetCurrent(std::move(current));
        auto report = access.Accept(*Pending, asset::UpdateReason::kRefresh);
        access.SetCurrent({});
        if (report && index != nullptr)
        {
            access.RecordPublication(*index, *Pending);
        }
        if (report && std::ranges::all_of(report->Groups, &asset::UpdateGroupReport::Accepted))
        {
            Reset();
        }
        return report;
    }

private:
    std::optional<PreviewResult> Pending;
    std::uint64_t Device{};
    bool Released{};
};
} // namespace pg::editor
