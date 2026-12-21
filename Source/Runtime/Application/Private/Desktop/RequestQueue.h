#pragma once

#include <WindowRequests.h>
#include <vector>

namespace pg::app::detail
{
struct WindowPolicy
{
    bool Active{};
    bool Focused{};
    bool Windowed{true};
    bool Switching{};
    bool Resizable{true};
    bool SupportsTitle{true};
    bool SupportsSize{true};
    bool SupportsMode{true};
    bool SupportsCapture{true};
    bool SupportsRelativeMouse{true};
    // 零引用当前会话。发布更高代次结束当前会话，下一次 Begin 签发新端点。
    std::uint64_t SessionGeneration{};
    std::uint64_t SurfaceGeneration{};
    std::uint64_t FocusGeneration{};
    std::uint64_t PointerEpoch{}; // 队列维护，同帧失焦再获焦也使旧授权失效。
};

struct PendingCommand
{
    std::uint64_t Id{};
    WindowCommand Command;
    WindowPolicy Policy;
};

class PG_APPLICATION_API RequestQueue final
{
public:
    RequestQueue();
    ~RequestQueue();
    RequestQueue(const RequestQueue&) = delete;
    RequestQueue& operator=(const RequestQueue&) = delete;
    RequestQueue(RequestQueue&&) = delete;
    RequestQueue& operator=(RequestQueue&&) = delete;

    [[nodiscard]] WindowRequests Begin(bool pie);
    void Update(const WindowPolicy& policy);
    [[nodiscard]] WindowPolicy CurrentPolicy() const;
    [[nodiscard]] bool IsPending(std::uint64_t id) const;
    void RevokePointer();
    [[nodiscard]] std::vector<PendingCommand> TakeReady();
    // 在每次原生调用前复核；返回后队列锁已释放。
    [[nodiscard]] bool CanExecute(const PendingCommand& pending);
    void Finish(std::uint64_t id, RequestState state, std::string diagnostic);
    void End();
    void WaitForWork();

private:
    std::shared_ptr<RequestQueueState> Queue;
};
} // namespace pg::app::detail
