#pragma once

#include <PanguRendererExport.h>
#include <Result.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
// 只保活存储。读取视图和设备对象均由后端的强类型接口提供。
using InputPin = std::shared_ptr<const void>;

struct UploadKey
{
    std::uint64_t DeviceGeneration{};
    std::uint64_t Serial{};
    auto operator<=>(const UploadKey&) const noexcept = default;
};

struct QueueUse
{
    std::uint64_t DeviceGeneration{};
    std::uint32_t Queue{};
    std::uint64_t Value{};
};

struct AllocationKey
{
    std::uint64_t DeviceGeneration{};
    std::uint64_t Serial{};
    auto operator<=>(const AllocationKey&) const noexcept = default;
};

// Worker 仅捕获这个入口和完整键，迟到通知不依赖会话或设备寿命。
class PG_RENDERER_API TransferNotifications final
{
public:
    void ReadEnded(UploadKey key) noexcept;
    void Complete(QueueUse use) noexcept;

private:
    friend class SceneTransfers;
    std::mutex Mutex;
    std::vector<UploadKey> Reads;
    std::vector<QueueUse> Completions;
};

// 除通知投递外，所有操作都由会话线程串行执行。
class PG_RENDERER_API SceneTransfers final
{
public:
    SceneTransfers() = default;
    SceneTransfers(const SceneTransfers&) = delete;
    SceneTransfers& operator=(const SceneTransfers&) = delete;
    SceneTransfers(SceneTransfers&&) = delete;
    SceneTransfers& operator=(SceneTransfers&&) = delete;
    ~SceneTransfers() = default;

    [[nodiscard]] Status Open(std::uint64_t deviceGeneration) noexcept;
    [[nodiscard]] std::uint64_t Generation() const noexcept { return DeviceGeneration; }
    [[nodiscard]] std::shared_ptr<TransferNotifications> Notifications() const noexcept { return Inbox; }
    [[nodiscard]] Result<UploadKey> Begin(InputPin input) noexcept;
    void ReadEnded(UploadKey key) noexcept { Inbox->ReadEnded(key); }

    // send 失败只表示未交付。交付后即使上传失败，读取方也须自行回报结束。
    template <typename Send>
    [[nodiscard]] Status Enqueue(InputPin input, Send send) noexcept
    {
        const auto key = Begin(std::move(input));
        if (!key)
        {
            return std::unexpected(key.error());
        }
        const auto sent = send(*key);
        if (!sent)
        {
            ReadEnded(*key);
        }
        return sent;
    }

    [[nodiscard]] Result<AllocationKey> Track(InputPin allocation) noexcept;
    void Retire(AllocationKey key) noexcept;
    [[nodiscard]] Status Retire(InputPin allocation, std::span<const QueueUse> uses) noexcept;
    void Complete(QueueUse use) noexcept { Inbox->Complete(use); }
    void Collect() noexcept;
    // 受控重开允许旧 CPU 读取继续持有输入，最终关闭须排空全部代次。
    [[nodiscard]] Status DrainDevice(bool deviceLost, bool drainInputs) noexcept;
    [[nodiscard]] Status Drain() noexcept;

private:
    friend class FrameCommands;
    using Values = std::map<std::uint32_t, std::uint64_t>;
    struct Allocation
    {
        InputPin Storage;
        Values LastUse;
        std::size_t Recordings{};
        bool Retired{};
    };
    std::shared_ptr<TransferNotifications> Inbox = std::make_shared<TransferNotifications>();
    std::map<UploadKey, InputPin> Inputs;
    std::map<AllocationKey, Allocation> Allocations;
    Values Completed;
    std::uint64_t DeviceGeneration{};
    std::uint64_t UploadSerial{};
    std::uint64_t AllocationSerial{};
    bool Draining{};
};

// 一份命令只借用本次录制时的物理分配。实际提交逐队列登记，任意提前返回都解除录制保护。
class PG_RENDERER_API FrameCommands final
{
public:
    explicit FrameCommands(SceneTransfers& transfers) noexcept
        : Transfers(transfers)
    {
    }
    FrameCommands(const FrameCommands&) = delete;
    FrameCommands& operator=(const FrameCommands&) = delete;
    FrameCommands(FrameCommands&&) = delete;
    FrameCommands& operator=(FrameCommands&&) = delete;
    ~FrameCommands() noexcept;

    [[nodiscard]] Status Record(AllocationKey key) noexcept;
    void Submitted(QueueUse use) noexcept;
    [[nodiscard]] bool HasUnsubmittedWork() const noexcept { return !Recorded.empty() && !WasSubmitted; }

private:
    SceneTransfers& Transfers;
    std::vector<SceneTransfers::Allocation*> Recorded;
    bool WasSubmitted{};
};
} // namespace pg::renderer::detail
