#include "SceneTransfers.h"

#include <Check.h>
#include <Error.h>
#include <RendererTypes.h>
#include <Result.h>

#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <mutex>
#include <span>
#include <utility>
#include <vector>

namespace pg::renderer::detail
{
namespace
{
[[nodiscard]] std::unexpected<Error> InvalidState() noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kScene, RendererError::kInvalidState));
}

[[nodiscard]] Status Pending() noexcept
{
    return std::unexpected(MakeRendererError(RendererStage::kDrain, RendererError::kSurfaceRetirementPending));
}
} // namespace

void TransferNotifications::ReadEnded(UploadKey key) noexcept
{
    const std::scoped_lock lock(Mutex);
    Reads.push_back(key);
}

void TransferNotifications::Complete(QueueUse use) noexcept
{
    const std::scoped_lock lock(Mutex);
    Completions.push_back(use);
}

Status SceneTransfers::Open(std::uint64_t deviceGeneration) noexcept
{
    if (deviceGeneration <= DeviceGeneration || !Allocations.empty())
    {
        return InvalidState();
    }
    DeviceGeneration = deviceGeneration;
    UploadSerial = 0;
    AllocationSerial = 0;
    Draining = false;
    Completed.clear();
    return {};
}

Result<UploadKey> SceneTransfers::Begin(InputPin input) noexcept
{
    if (DeviceGeneration == 0 || Draining || input.use_count() == 0 ||
        UploadSerial == std::numeric_limits<std::uint64_t>::max())
    {
        return InvalidState();
    }
    const UploadKey key{.DeviceGeneration = DeviceGeneration, .Serial = ++UploadSerial};
    Inputs.emplace(key, std::move(input));
    return key;
}

Result<AllocationKey> SceneTransfers::Track(InputPin allocation) noexcept
{
    if (DeviceGeneration == 0 || Draining || allocation.use_count() == 0 ||
        AllocationSerial == std::numeric_limits<std::uint64_t>::max())
    {
        return InvalidState();
    }
    const AllocationKey key{.DeviceGeneration = DeviceGeneration, .Serial = ++AllocationSerial};
    Allocations.emplace(key, Allocation{.Storage = std::move(allocation), .LastUse = {}});
    return key;
}

void SceneTransfers::Retire(AllocationKey key) noexcept
{
    if (const auto found = Allocations.find(key); found != Allocations.end())
    {
        found->second.Retired = true;
    }
}

Status SceneTransfers::Retire(InputPin allocation, std::span<const QueueUse> uses) noexcept
{
    if (std::ranges::any_of(uses, [this](QueueUse use)
                            { return use.DeviceGeneration != DeviceGeneration || use.Value == 0; }))
    {
        return InvalidState();
    }
    const auto key = Track(std::move(allocation));
    if (!key)
    {
        return std::unexpected(key.error());
    }
    auto& entry = Allocations.at(*key);
    for (const auto use : uses)
    {
        auto& value = entry.LastUse[use.Queue];
        value = std::max(value, use.Value);
    }
    entry.Retired = true;
    return {};
}

void SceneTransfers::Collect() noexcept
{
    std::vector<UploadKey> reads;
    std::vector<QueueUse> completions;
    {
        const std::scoped_lock lock(Inbox->Mutex);
        reads.swap(Inbox->Reads);
        completions.swap(Inbox->Completions);
    }
    // 锁外解除最后一份持有，避免析构或驱动回调重入通知锁。
    for (const auto key : reads)
    {
        Inputs.erase(key);
    }
    for (const auto use : completions)
    {
        if (use.DeviceGeneration == DeviceGeneration)
        {
            auto& value = Completed[use.Queue];
            value = std::max(value, use.Value);
        }
    }
    const auto complete = [this](const auto& use)
    {
        const auto found = Completed.find(use.first);
        return found != Completed.end() && found->second >= use.second;
    };
    std::erase_if(Allocations,
                  [&](const auto& item)
                  {
                      const auto& entry = item.second;
                      return entry.Retired && entry.Recordings == 0 && std::ranges::all_of(entry.LastUse, complete);
                  });
}

Status SceneTransfers::DrainDevice(bool deviceLost, bool drainInputs) noexcept
{
    Draining = true;
    for (auto& [key, entry] : Allocations)
    {
        entry.Retired = true;
        if (deviceLost)
        {
            // 故障设备已失效，走后端销毁路径，不修改任何队列完成值。
            entry.LastUse.clear();
        }
    }
    Collect();
    return Allocations.empty() && (!drainInputs || Inputs.empty()) ? Status{} : Pending();
}

Status SceneTransfers::Drain() noexcept { return DrainDevice(false, true); }

Status FrameCommands::Record(AllocationKey key) noexcept
{
    const auto found = Transfers.Allocations.find(key);
    if (WasSubmitted || found == Transfers.Allocations.end() || found->second.Retired)
    {
        return std::unexpected(MakeRendererError(RendererStage::kSubmit, RendererError::kInvalidReference));
    }
    auto& entry = found->second;
    if (!std::ranges::contains(Recorded, &entry))
    {
        ++entry.Recordings;
        Recorded.push_back(&entry);
    }
    return {};
}

void FrameCommands::Submitted(QueueUse use) noexcept
{
    PG_CHECK(use.DeviceGeneration == Transfers.Generation() && use.Value != 0, "Invalid queue submission");
    WasSubmitted = true;
    for (auto* entry : Recorded)
    {
        auto& value = entry->LastUse[use.Queue];
        value = std::max(value, use.Value);
    }
}

FrameCommands::~FrameCommands() noexcept
{
    for (auto* entry : Recorded)
    {
        --entry->Recordings;
    }
}
} // namespace pg::renderer::detail
