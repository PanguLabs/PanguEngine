#pragma once
#include <AssetHandle.h>
#include <AssetIdentityTypes.h>
#include <AssetLoader.h>
#include <AssetSource.h>
#include <Error.h>
#include <Result.h>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace pg::asset
{
namespace detail
{
class RequestTable;
class UpdateGroup;
struct RecordGate;
} // namespace detail
enum class UpdateReason : std::uint8_t
{
    kRefresh,
    kMigration,
    kRollback,
};

// 每次完整目录提案取代前一次提案。票据不持有管理器或历史内容。
class UpdateTicket final
{
public:
    UpdateTicket() = default;

private:
    friend class detail::RequestTable;
    std::weak_ptr<detail::RecordGate> Gate;
    std::uint64_t Attempt{};
};

// 仅在组发布成功后才能取得强持有。撤销或提交前不暴露候选记录。
template <class T>
class GroupHold final
{
public:
    GroupHold() = default;
    GroupHold(GroupHold&&) noexcept = default;
    GroupHold& operator=(GroupHold&&) noexcept = default;
    GroupHold(const GroupHold&) = delete;
    GroupHold& operator=(const GroupHold&) = delete;
    ~GroupHold() = default;

    [[nodiscard]] AssetHandle<T> Take() noexcept
    {
        return Pending ? AssetHandle<T>(std::move(*Pending)) : AssetHandle<T>{};
    }

private:
    friend class GroupReservations;
    std::shared_ptr<detail::External> Pending;
};

class GroupReservations final
{
public:
    GroupReservations() = default;

    template <class T>
    [[nodiscard]] GroupHold<T> Reserve() const
    {
        GroupHold<T> hold;
        if (Candidate != nullptr && Candidate->Get<T>() != nullptr)
        {
            hold.Pending = Holds->emplace_back(std::make_shared<detail::External>());
        }
        return hold;
    }

private:
    friend class detail::UpdateGroup;
    GroupReservations(const PreparedPayload* candidate, std::vector<std::shared_ptr<detail::External>>& holds)
        : Candidate(candidate)
        , Holds(&holds)
    {
    }
    const PreparedPayload* Candidate{};
    std::vector<std::shared_ptr<detail::External>>* Holds{};
};

// 全组成员仅在 PrepareGroup 调用内可借用。未重装、未驻留或删除时 Candidate 为空，
// 通过提案的 FindProduct 区分删除。ContentChanged 包括具体依赖绑定变化。
struct GroupItem
{
    ProductId Id;
    const PreparedPayload* Candidate{};
    bool ContentChanged{};
    GroupReservations Reservations;
};

// 每组独占一份结果。宿主在锁外校验，随后恰好 Commit 或 Abort 一次。
// Commit 仅交换已准备对象，禁止访问管理器。旧保护保留至提交屏障外析构。
class GroupChange
{
public:
    GroupChange() = default;
    virtual ~GroupChange() = default;
    GroupChange(const GroupChange&) = delete;
    GroupChange& operator=(const GroupChange&) = delete;
    GroupChange(GroupChange&&) = delete;
    GroupChange& operator=(GroupChange&&) = delete;
    [[nodiscard]] virtual Status Validate() const noexcept = 0;
    virtual void Commit() noexcept = 0;
    virtual void Abort() noexcept = 0;
};

// 常驻宿主聚合各场景，来源迁移也会交给宿主准备。成功返回非空结果，失败自行清理。
class GroupParticipant
{
public:
    GroupParticipant() = default;
    virtual ~GroupParticipant() = default;
    GroupParticipant(const GroupParticipant&) = delete;
    GroupParticipant& operator=(const GroupParticipant&) = delete;
    GroupParticipant(GroupParticipant&&) = delete;
    GroupParticipant& operator=(GroupParticipant&&) = delete;
    // 只针对发生变化的父项。显式消费的冷目标或变更目标与父项共同准备，不建立 Hard 持有。
    [[nodiscard]] virtual bool NeedsSoftTarget(const ProductInfo& /*parent*/,
                                               const AssetDependency& /*edge*/) const noexcept
    {
        return false;
    }
    [[nodiscard]] virtual Result<std::unique_ptr<GroupChange>>
    PrepareGroup(UpdateReason reason, const AssetSource& source, std::span<const GroupItem> items) noexcept = 0;
};

// 常驻宿主使用方。Prepare 只能临时借用候选，失败自行清理。
// 每次成功准备恰有一次 Commit 或 Abort。Commit 仅切换已准备的宿主状态，
// 不访问管理器。Notify 在整组可见后执行，失败由订阅方报告，不回滚。
class UpdateParticipant
{
public:
    UpdateParticipant() = default;
    virtual ~UpdateParticipant() = default;
    UpdateParticipant(const UpdateParticipant&) = delete;
    UpdateParticipant& operator=(const UpdateParticipant&) = delete;
    UpdateParticipant(UpdateParticipant&&) = delete;
    UpdateParticipant& operator=(UpdateParticipant&&) = delete;
    [[nodiscard]] virtual Status Prepare(UpdateReason reason, const PreparedPayload& candidate) noexcept = 0;
    virtual void Commit() noexcept = 0;
    virtual void Abort() noexcept = 0;
    [[nodiscard]] virtual Status Notify() noexcept = 0;
    virtual void OnNotifyFailure(Error /*failure*/) noexcept {}

private:
    friend class detail::RequestTable;
    // 每个实例只能保存一份准备结果，多个宿主线程也须互斥登记。
    std::atomic_flag Registered;
};
} // namespace pg::asset
