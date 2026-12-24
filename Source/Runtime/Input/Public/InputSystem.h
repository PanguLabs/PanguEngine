#pragma once

#include <InputContext.h>
#include <InputMapping.h>
#include <Result.h>

#include <memory>
#include <optional>
#include <string>
#include <variant>

namespace pg::input
{
namespace detail
{
struct SessionAccess;
}

using ActivateMapping = MappingActivation;
struct DeactivateMapping
{
    MappingId Id;
};
struct SetMappingPriority
{
    MappingId Id;
    std::int32_t Priority{};
};
using MappingRequest = std::variant<ActivateMapping, DeactivateMapping, SetMappingPriority>;

// 一个宿主输入会话在同一线程顺序提交事件、推进上下文并查询快照。
class PG_INPUT_API InputSystem final
{
public:
    InputSystem();
    ~InputSystem();
    InputSystem(const InputSystem&) = delete;
    InputSystem& operator=(const InputSystem&) = delete;
    InputSystem(InputSystem&&) = delete;
    InputSystem& operator=(InputSystem&&) = delete;

    [[nodiscard]] Result<ContextId> CreateContext(std::span<const MappingContext> mappings,
                                                  std::span<const MappingActivation> initial);
    [[nodiscard]] Status DestroyContext(ContextId id);
    [[nodiscard]] Status SetFocus(std::optional<ContextId> owner);
    // 原生窗口失焦后可能收不到键鼠释放，并清除所有上下文的原生触点归属。
    // 宿主内部切换上下文仍用 SetFocus。
    [[nodiscard]] Status LoseWindowFocus();
    [[nodiscard]] Status SetSuspended(ContextId id, bool suspended);
    [[nodiscard]] Status LoseCapture(ContextId id);
    // receiver 是宿主按窗口选定的候选者，仅持焦且运行中的上下文接收事件。
    [[nodiscard]] Status Submit(Event event, std::optional<ContextId> receiver);
    // 以已接受的批次为基础校验整批，按提交顺序在该上下文的 EndStep 生效。
    [[nodiscard]] Status QueueMappings(ContextId id, std::span<const MappingRequest> batch);
    [[nodiscard]] Result<StepView> BeginStep(ContextId id);
    [[nodiscard]] Status EndStep(ContextId id);
    [[nodiscard]] const std::string& LastDiagnostic() const noexcept;

private:
    friend class InputSession;
    friend struct detail::SessionAccess;
    struct Impl;
    std::unique_ptr<Impl> State;
};
} // namespace pg::input
