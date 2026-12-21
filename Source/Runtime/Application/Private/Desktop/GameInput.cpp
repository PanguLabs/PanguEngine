#include "GameInput.h"
#include "InputContext.h"
#include "InputSession.h"
#include "InputSystem.h"
#include "Result.h"
#include <InputAssets.h>
#include <ModuleError.h>
#include <expected>
#include <utility>

namespace pg::app::detail
{
GameInput::~GameInput() { BeginStop(); }
Status GameInput::Start(const engine::EngineHost& host, input::InputSystem& system, const input::MappingBundle& bundle,
                        bool pie)
{
    if (Session)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
    }
    auto session = input::OpenSession(host, system, bundle.Mappings, bundle.InitialMappings);
    if (!session)
    {
        return std::unexpected(session.error());
    }
    Endpoint = Commands.Begin(pie);
    Session.emplace(std::move(*session));
    System = &system;
    Stopped = {};
    return {};
}
input::ContextId GameInput::Context() const noexcept { return Session ? Session->Context() : 0; }
WindowRequests GameInput::Requests() const { return Endpoint; }
void GameInput::BeginStop()
{
    if (System == nullptr)
    {
        return;
    }
    Commands.End();
    Endpoint = {};
    // 绑定前失败的会话从未取得焦点，不能清掉其他接收者的焦点。
    if (Detach)
    {
        Stopped = Detach();
    }
    Detach = {};
    System = nullptr;
}
void GameInput::FinishStop()
{
    BeginStop();
    Session.reset();
}
} // namespace pg::app::detail
