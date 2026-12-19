#pragma once

#include <InputSystem.h>

namespace pg::engine
{
class EngineHost;
}

namespace pg::input
{
namespace detail
{
struct SessionData;
struct SessionAccess;
} // namespace detail

// 宿主和系统须活过会话以及最后一次 EndStep。移动后的会话返回上下文编号 0。
class PG_INPUT_API InputSession final
{
public:
    ~InputSession();
    InputSession(const InputSession&) = delete;
    InputSession& operator=(const InputSession&) = delete;
    InputSession(InputSession&&) noexcept;
    InputSession& operator=(InputSession&& other) noexcept;

    [[nodiscard]] ContextId Context() const noexcept;

private:
    friend struct detail::SessionAccess;
    explicit InputSession(std::unique_ptr<detail::SessionData> data) noexcept;
    void Close() noexcept;
    std::unique_ptr<detail::SessionData> Data;
};

[[nodiscard]] PG_INPUT_API Result<InputSession> OpenSession(const engine::EngineHost& host, InputSystem& system,
                                                            std::span<const MappingContext> mappings,
                                                            std::span<const MappingActivation> initial);
} // namespace pg::input
