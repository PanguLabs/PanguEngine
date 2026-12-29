#pragma once
#include <AssetLoader.h>
#include <Error.h>
#include <Result.h>
#include <atomic>
#include <cstdint>
#include <memory>

namespace pg::asset
{
namespace detail
{
class RequestTable;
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
