#pragma once
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <Error.h>
#include <PanguAssetExport.h>
#include <Result.h>
#include <TaskFunction.h>
#include <TaskScheduler.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace pg::asset
{
namespace detail
{
class RequestTable;
class LoadGraph;
struct LoadGroup;
} // namespace detail

struct ClientId
{
    std::uint64_t Domain{};
    std::uint64_t Value{};
    // 同一宿主重新装配时域和序号都可能相同。即使两份凭证均已过期，仍按原控制块区分。
    friend bool operator==(const ClientId& left, const ClientId& right) noexcept
    {
        return left.Domain == right.Domain && left.Value == right.Value && !left.Gate.owner_before(right.Gate) &&
               !right.Gate.owner_before(left.Gate);
    }

private:
    friend class detail::RequestTable;
    std::weak_ptr<detail::RecordGate> Gate;
};

enum class BatchPolicy : std::uint8_t
{
    kAllOrNothing,
    kAllowPartial,
};

struct LoadSpec
{
    ProductId Id;
    std::string Kind;
    // 入口由调用者补充场景、实体或字段位置。Catalog v1 的边只含顺序。
    // 聚合提交时允许省略位置，避免触发缺少字段初始化诊断。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string Origin{};
};

struct LoadOptions
{
    ClientId Client;
    task::Priority Priority{task::Priority::kNormal};
    // 可卸载的通知代码由调用者随请求交入保护。先销毁通知再解除保护。
    // DrainLoader 同时按通知保护的所属模块撤销交付，不影响其他模块的产品持有。
    // 常驻调用者可省略保护，显式默认值保证指定初始化完整。
    // NOLINTNEXTLINE(readability-redundant-member-init)
    task::TaskProtection Protection{};
    task::detail::TaskFunction<void() noexcept> Completion{nullptr};
};

enum class LoadStage : std::uint8_t
{
    kQueued,
    kResolve,
    kLoader,
    kBudget,
    kRead,
    kDecode,
    kDependencies,
    kFinalize,
    kCommit,
    kReady,
    kCancelled,
};

struct LoadLocation
{
    ProductId Parent;
    std::string Key;
    std::vector<AssetDependency> Fields;
};

// Requested 表示入口。Id、类型、成员及各代次均指实际执行或失败的产品。
struct LoadReport
{
    LoadSpec Requested;
    LoadStage Stage{};
    std::uint64_t Domain{};
    ProductId Id;
    std::uint64_t Batch{};
    std::uint64_t Generation{};
    std::uint64_t Revision{};
    std::uint64_t Attempt{};
    std::string Member;
    std::string ExpectedKind;
    std::string ActualKind;
    std::vector<LoadLocation> Chain;
    std::vector<AssetDependency> Fields;
    std::optional<Error> Failure;

private:
    friend class detail::LoadGraph;
    friend class detail::RequestTable;
    // 同一 Hard 计划未驻留的其他成员。只记录身份及已核准的冷读峰值，不延长预留或载荷寿命。
    struct ColdMember
    {
        ProductId Id;
        std::uint64_t Bytes{};
    };
    std::vector<ColdMember> ColdPeers;
    // 只有进入失败缓存的报告才可重试，保留报告不延长管理器寿命。
    std::weak_ptr<detail::RecordGate> RetryGate;
};

// 支持跨线程查询和取消。修改同一句柄变量由调用者同步。宿主推进时裁决终态，通知最多一次。
class PG_ASSET_API AssetLoadHandle final
{
public:
    AssetLoadHandle() = default;
    ~AssetLoadHandle();
    AssetLoadHandle(const AssetLoadHandle&) = delete;
    AssetLoadHandle& operator=(const AssetLoadHandle&) = delete;
    AssetLoadHandle(AssetLoadHandle&&) noexcept;
    AssetLoadHandle& operator=(AssetLoadHandle&& other) noexcept;
    [[nodiscard]] bool IsActive() const;
    [[nodiscard]] bool IsComplete() const;
    [[nodiscard]] Status Cancel();
    void Release() noexcept;
    // 逐项保留原始结果。Get 还要求整组已结束且策略允许交付。
    [[nodiscard]] Result<LoadReport> InspectItem(std::size_t index) const;
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> Get(std::size_t index = 0) const
    {
        auto held = AcquireResult(index, AssetType<T>::kKind, typeid(T));
        if (!held)
        {
            return std::unexpected(held.error());
        }
        return AssetHandle<T>(std::move(*held));
    }

private:
    friend class detail::RequestTable;
    explicit AssetLoadHandle(std::shared_ptr<detail::LoadGroup> state) noexcept;
    [[nodiscard]] Result<detail::External> AcquireResult(std::size_t index, std::string_view kind,
                                                         const std::type_info& type) const;
    std::shared_ptr<detail::LoadGroup> State;
};
} // namespace pg::asset
