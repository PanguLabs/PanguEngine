#include "RequestQueue.h"

#include <Error.h>
#include <PortableAssetPath.h>
#include <Result.h>
#include <WindowRequests.h>
#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::app::detail
{
struct RequestResult
{
    explicit RequestResult(std::uint64_t id)
        : Id(id)
    {
    }

    void Complete(RequestState state, std::string diagnostic)
    {
        const std::scoped_lock lock(Mutex);
        State = state;
        Diagnostic = std::move(diagnostic);
    }

    std::uint64_t Id;
    std::mutex Mutex;
    RequestState State{RequestState::kPending};
    std::string Diagnostic;
};

namespace
{
struct QueuedRequest
{
    PendingCommand Pending;
    std::shared_ptr<RequestResult> Ticket;
    std::uint64_t FocusPeriod{};
    bool Taken{};
    bool Dispatched{};
};

} // namespace

struct RequestQueueState
{
    // 调用方持有 Mutex，终止当前代次的待执行和在途请求。
    void EndSession()
    {
        Policy.Active = false;
        for (const auto& [id, record] : Records)
        {
            record.Ticket->Complete(RequestState::kCanceled, "Game session has ended");
        }
        Records.clear();
        Wake.notify_all();
    }

    std::mutex Mutex;
    std::condition_variable Wake;
    std::map<std::uint64_t, QueuedRequest> Records;
    WindowPolicy Policy;
    std::uint64_t NextSession{1};
    std::uint64_t NextId{1};
    std::uint64_t FocusPeriod{};
    bool Pie{};
};
} // namespace pg::app::detail

namespace pg::app
{
namespace
{
struct Decision
{
    RequestState State{RequestState::kPending};
    std::string_view Reason;
};

bool AcquiresPointer(const WindowCommand& command)
{
    if (const auto* capture = std::get_if<SetMouseCapture>(&command))
    {
        return capture->Enabled;
    }
    const auto* relative = std::get_if<SetRelativeMouse>(&command);
    return relative != nullptr && relative->Enabled;
}

bool ModePending(const detail::RequestQueueState& queue)
{
    return queue.Policy.Switching ||
           std::ranges::any_of(queue.Records, [](const auto& entry)
                               { return std::holds_alternative<SetDisplayMode>(entry.second.Pending.Command); });
}

void RevokeAcquisitions(detail::RequestQueueState& queue)
{
    ++queue.FocusPeriod;
    std::erase_if(queue.Records,
                  [](const auto& entry)
                  {
                      const auto& record = entry.second;
                      if (!record.Dispatched || !AcquiresPointer(record.Pending.Command))
                      {
                          return false;
                      }
                      record.Ticket->Complete(RequestState::kCanceled, "Pointer authorization revoked");
                      return true;
                  });
}

Decision CheckPolicy(const detail::RequestQueueState& queue, const WindowCommand& command)
{
    const auto& policy = queue.Policy;
    if (!policy.Active)
    {
        return {.State = RequestState::kCanceled, .Reason = "Game session is inactive"};
    }
    if (std::holds_alternative<ExitGame>(command))
    {
        return {};
    }
    const bool title = std::holds_alternative<SetTitle>(command);
    const bool size = std::holds_alternative<SetContentSize>(command);
    const bool mode = std::holds_alternative<SetDisplayMode>(command);
    if (queue.Pie && (title || size || mode))
    {
        return {.State = RequestState::kRejected, .Reason = "PIE cannot change the editor window"};
    }
    if (size && (!policy.Windowed || ModePending(queue)))
    {
        return {.State = RequestState::kRejected, .Reason = "Window size requires confirmed windowed mode"};
    }
    if (AcquiresPointer(command) && !policy.Focused)
    {
        return {.State = RequestState::kRejected, .Reason = "Game does not own pointer focus"};
    }
    if ((title && !policy.SupportsTitle) || (size && (!policy.SupportsSize || !policy.Resizable)) ||
        (mode && !policy.SupportsMode) ||
        (std::holds_alternative<SetMouseCapture>(command) && !policy.SupportsCapture) ||
        (std::holds_alternative<SetRelativeMouse>(command) && !policy.SupportsRelativeMouse))
    {
        return {.State = RequestState::kUnsupported, .Reason = "Window does not support the requested operation"};
    }
    return {};
}

Decision CheckSubmission(const detail::RequestQueueState& queue, const WindowCommand& command)
{
    if (const auto* title = std::get_if<SetTitle>(&command);
        title != nullptr && (title->Title.contains('\0') || !asset::detail::IsValidUtf8(title->Title)))
    {
        return {.State = RequestState::kRejected, .Reason = "Window title must be UTF-8 without embedded NUL"};
    }
    if (const auto* size = std::get_if<SetContentSize>(&command);
        size != nullptr && (size->Width == 0 || size->Height == 0))
    {
        return {.State = RequestState::kRejected, .Reason = "Window content size must be positive"};
    }
    return CheckPolicy(queue, command);
}

Decision Recheck(const detail::RequestQueueState& queue, const detail::QueuedRequest& request)
{
    const auto& [id, command, original] = request.Pending;
    if (!queue.Policy.Active || original.SessionGeneration != queue.Policy.SessionGeneration)
    {
        return {.State = RequestState::kCanceled, .Reason = "Game session has changed"};
    }
    if (!std::holds_alternative<ExitGame>(command) && original.SurfaceGeneration != queue.Policy.SurfaceGeneration)
    {
        return {.State = RequestState::kCanceled, .Reason = "Window surface has changed"};
    }
    if (AcquiresPointer(command) &&
        (original.FocusGeneration != queue.Policy.FocusGeneration || request.FocusPeriod != queue.FocusPeriod))
    {
        return {.State = RequestState::kRejected, .Reason = "Pointer focus has changed"};
    }
    return CheckPolicy(queue, command);
}
} // namespace

WindowRequest::WindowRequest(std::shared_ptr<detail::RequestResult> result)
    : Result(std::move(result))
{
}

std::uint64_t WindowRequest::Id() const noexcept { return Result ? Result->Id : 0; }

RequestState WindowRequest::State() const noexcept
{
    if (!Result)
    {
        return RequestState::kCanceled;
    }
    const std::scoped_lock lock(Result->Mutex);
    return Result->State;
}

std::string WindowRequest::Diagnostic() const
{
    if (!Result)
    {
        return "Empty window request";
    }
    const std::scoped_lock lock(Result->Mutex);
    return Result->Diagnostic;
}

WindowRequests::WindowRequests(std::shared_ptr<detail::RequestQueueState> queue, std::uint64_t session)
    : Queue(std::move(queue))
    , Session(session)
{
}

Result<WindowRequest> WindowRequests::Submit(WindowCommand command) const
{
    if (!Queue)
    {
        return std::unexpected(Error{kWindowSubmitDomain, std::to_underlying(WindowSubmitError::kUnbound)});
    }
    const std::scoped_lock lock(Queue->Mutex);
    if (Queue->NextId == 0)
    {
        return std::unexpected(Error{kWindowSubmitDomain, std::to_underlying(WindowSubmitError::kIdExhausted)});
    }
    auto ticket = std::make_shared<detail::RequestResult>(Queue->NextId++);
    const Decision check = Queue->Policy.Active && Session == Queue->Policy.SessionGeneration
                               ? CheckSubmission(*Queue, command)
                               : Decision{.State = RequestState::kCanceled, .Reason = "Game session has ended"};
    if (check.State != RequestState::kPending)
    {
        ticket->Complete(check.State, std::string(check.Reason));
        return WindowRequest(std::move(ticket));
    }
    if (!std::holds_alternative<ExitGame>(command))
    {
        std::erase_if(Queue->Records,
                      [&](const auto& entry)
                      {
                          const auto& old = entry.second;
                          if (old.Taken || old.Pending.Command.index() != command.index())
                          {
                              return false;
                          }
                          auto previous = Recheck(*Queue, old);
                          if (previous.State == RequestState::kPending)
                          {
                              previous = {.State = RequestState::kCanceled, .Reason = "Superseded by a newer setting"};
                          }
                          old.Ticket->Complete(previous.State, std::string(previous.Reason));
                          return true;
                      });
    }
    auto policy = Queue->Policy;
    policy.PointerEpoch = Queue->FocusPeriod;
    policy.Switching = ModePending(*Queue);
    detail::PendingCommand pending{.Id = ticket->Id, .Command = std::move(command), .Policy = policy};
    Queue->Records.emplace(
        ticket->Id,
        detail::QueuedRequest{.Pending = std::move(pending), .Ticket = ticket, .FocusPeriod = Queue->FocusPeriod});
    Queue->Wake.notify_one();
    return WindowRequest(std::move(ticket));
}

namespace detail
{
RequestQueue::RequestQueue()
    : Queue(std::make_shared<RequestQueueState>())
{
}
RequestQueue::~RequestQueue() { End(); }

WindowRequests RequestQueue::Begin(bool pie)
{
    const std::scoped_lock lock(Queue->Mutex);
    Queue->EndSession();
    if (Queue->NextSession == 0)
    {
        return {};
    }
    Queue->Pie = pie;
    Queue->Policy = WindowPolicy{.Active = true, .SessionGeneration = Queue->NextSession++};
    return {Queue, Queue->Policy.SessionGeneration};
}

void RequestQueue::Update(const WindowPolicy& policy)
{
    const std::scoped_lock lock(Queue->Mutex);
    const auto current = Queue->Policy.SessionGeneration;
    if (policy.SessionGeneration != 0 && policy.SessionGeneration != current)
    {
        if (policy.SessionGeneration > current)
        {
            Queue->EndSession();
            Queue->NextSession = std::max(Queue->NextSession, policy.SessionGeneration);
        }
        return;
    }
    if (!policy.Active || !Queue->Policy.Active)
    {
        Queue->EndSession();
        return;
    }
    if ((Queue->Policy.Focused && !policy.Focused) || Queue->Policy.FocusGeneration != policy.FocusGeneration)
    {
        RevokeAcquisitions(*Queue);
    }
    if (Queue->Policy.SurfaceGeneration != policy.SurfaceGeneration)
    {
        std::erase_if(Queue->Records,
                      [](const auto& entry)
                      {
                          const auto& record = entry.second;
                          if (std::holds_alternative<ExitGame>(record.Pending.Command))
                          {
                              return false;
                          }
                          record.Ticket->Complete(RequestState::kCanceled, "Window surface has changed");
                          return true;
                      });
    }
    Queue->Policy = policy;
    Queue->Policy.SessionGeneration = current;
}

std::vector<PendingCommand> RequestQueue::TakeReady()
{
    const std::scoped_lock lock(Queue->Mutex);
    std::vector<PendingCommand> ready;
    bool modeInFlight = std::ranges::any_of(
        Queue->Records, [](const auto& entry)
        { return entry.second.Taken && std::holds_alternative<SetDisplayMode>(entry.second.Pending.Command); });
    for (auto it = Queue->Records.begin(); it != Queue->Records.end();)
    {
        auto& request = it->second;
        if (!request.Taken)
        {
            const auto check = Recheck(*Queue, request);
            if (check.State != RequestState::kPending)
            {
                request.Ticket->Complete(check.State, std::string(check.Reason));
                it = Queue->Records.erase(it);
                continue;
            }
            if (std::holds_alternative<SetDisplayMode>(request.Pending.Command))
            {
                if (modeInFlight)
                {
                    ++it;
                    continue;
                }
                modeInFlight = true;
            }
            ready.push_back(request.Pending);
            request.Taken = true;
        }
        ++it;
    }
    return ready;
}

bool RequestQueue::CanExecute(const PendingCommand& pending)
{
    const std::scoped_lock lock(Queue->Mutex);
    const auto it = Queue->Records.find(pending.Id);
    if (it == Queue->Records.end() || !it->second.Taken)
    {
        return false;
    }
    const auto check = Recheck(*Queue, it->second);
    if (check.State == RequestState::kPending)
    {
        it->second.Dispatched = true;
        return true;
    }
    it->second.Ticket->Complete(check.State, std::string(check.Reason));
    Queue->Records.erase(it);
    return false;
}

WindowPolicy RequestQueue::CurrentPolicy() const
{
    const std::scoped_lock lock(Queue->Mutex);
    auto policy = Queue->Policy;
    policy.PointerEpoch = Queue->FocusPeriod;
    return policy;
}

bool RequestQueue::IsPending(std::uint64_t id) const
{
    const std::scoped_lock lock(Queue->Mutex);
    return Queue->Records.contains(id);
}

void RequestQueue::RevokePointer()
{
    const std::scoped_lock lock(Queue->Mutex);
    RevokeAcquisitions(*Queue);
}

void RequestQueue::Finish(std::uint64_t id, RequestState state, std::string diagnostic)
{
    const std::scoped_lock lock(Queue->Mutex);
    const auto it = Queue->Records.find(id);
    if (it != Queue->Records.end() && state != RequestState::kPending)
    {
        it->second.Ticket->Complete(state, std::move(diagnostic));
        Queue->Records.erase(it);
    }
}

void RequestQueue::End()
{
    const std::scoped_lock lock(Queue->Mutex);
    Queue->EndSession();
}

void RequestQueue::WaitForWork()
{
    std::unique_lock lock(Queue->Mutex);
    const auto session = Queue->Policy.SessionGeneration;
    Queue->Wake.wait(lock,
                     [&]
                     {
                         return !Queue->Policy.Active || Queue->Policy.SessionGeneration != session ||
                                std::ranges::any_of(Queue->Records,
                                                    [](const auto& entry) { return !entry.second.Taken; });
                     });
}
} // namespace detail
} // namespace pg::app
