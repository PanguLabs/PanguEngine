#pragma once

#include <PanguModuleExport.h>

#include <ModuleError.h>
#include <ModuleIdentity.h>
#include <Result.h>

#include <atomic>
#include <cstdint>
#include <exception>
#include <expected>
#include <memory>
#include <utility>

namespace pg::module
{
template <class T>
class ScopeAccess;
template <class T>
class ScopeBorrow;
class ScopeBuildContext;

namespace detail
{
class ScopeResourceAccess;
class ScopeGate final
{
public:
    [[nodiscard]] bool TryEnter() noexcept
    {
        auto current = State.load(std::memory_order_acquire);
        while ((current & kClosed) == 0 && current != kCountMask)
        {
            if (State.compare_exchange_weak(current, current + 1, std::memory_order_acquire, std::memory_order_relaxed))
            {
                return true;
            }
        }
        return false;
    }
    void Leave() noexcept
    {
        const auto previous = State.fetch_sub(1, std::memory_order_release);
        if ((previous & kCountMask) == 0)
        {
            std::terminate();
        }
    }
    void Open() noexcept
    {
        auto expected = kClosed;
        if (!State.compare_exchange_strong(expected, 0, std::memory_order_release, std::memory_order_relaxed))
        {
            std::terminate();
        }
    }
    void Close() noexcept { State.fetch_or(kClosed, std::memory_order_acq_rel); }
    [[nodiscard]] bool IsOpen() const noexcept { return (State.load(std::memory_order_acquire) & kClosed) == 0; }
    [[nodiscard]] std::uint64_t Count() const noexcept { return State.load(std::memory_order_acquire) & kCountMask; }

private:
    static constexpr std::uint64_t kClosed = std::uint64_t{1} << 63U;
    static constexpr std::uint64_t kCountMask = kClosed - 1;
    std::atomic<std::uint64_t> State{kClosed};
};

struct ScopeObjectControl
{
    ModuleId Owner;
    std::shared_ptr<ScopeGate> Module;
    std::shared_ptr<ScopeGate> Scope;
    ScopeGate Gate;
    void* Object{};
};

// 分配及 shared_ptr 最终释放入口均由常驻 Runtime 提供，不依赖业务 DLL。
[[nodiscard]] PG_MODULE_API std::shared_ptr<ScopeGate> MakeScopeGate() noexcept;
[[nodiscard]] PG_MODULE_API std::shared_ptr<ScopeObjectControl>
MakeScopeObjectControl(std::shared_ptr<ScopeGate> module, std::shared_ptr<ScopeGate> scope, void* object) noexcept;
} // namespace detail

// 查询当前接纳状态，查询结果不会阻止 Scope 关闭或延长对象与 Module 的寿命。
class ScopeAdmission final
{
public:
    ScopeAdmission() = default;
    [[nodiscard]] bool IsAccepting() const noexcept
    {
        return Control && Control->Module && Control->Module->IsOpen() && Control->Scope && Control->Scope->IsOpen() &&
               Control->Gate.IsOpen();
    }

private:
    template <class T>
    friend class ScopeAccess;
    explicit ScopeAdmission(std::shared_ptr<const detail::ScopeObjectControl> control) noexcept
        : Control(std::move(control))
    {
    }
    std::shared_ptr<const detail::ScopeObjectControl> Control;
};

// Owns only access protection, not the object. Release is safe on another thread.
template <class T>
class ScopeBorrow final
{
public:
    ScopeBorrow() = default;
    ~ScopeBorrow() { Release(); }
    ScopeBorrow(const ScopeBorrow&) = delete;
    ScopeBorrow& operator=(const ScopeBorrow&) = delete;
    ScopeBorrow(ScopeBorrow&& other) noexcept
        : Control(std::move(other.Control))
        , Object(std::exchange(other.Object, nullptr))
    {
    }
    ScopeBorrow& operator=(ScopeBorrow&& other) noexcept
    {
        if (this != &other)
        {
            Release();
            Control = std::move(other.Control);
            Object = std::exchange(other.Object, nullptr);
        }
        return *this;
    }
    [[nodiscard]] explicit operator bool() const noexcept { return Object != nullptr; }
    [[nodiscard]] ModuleId Owner() const noexcept { return Control ? Control->Owner : ModuleId{}; }
    [[nodiscard]] T* Get() const noexcept { return Object; }
    [[nodiscard]] T* operator->() const noexcept { return Object; }
    [[nodiscard]] T& operator*() const noexcept { return *Object; }
    void Release() noexcept
    {
        if (Control)
        {
            Control->Gate.Leave();
            Control->Scope->Leave();
            Control->Module->Leave();
            Control.reset();
            Object = nullptr;
        }
    }

private:
    friend class ScopeAccess<T>;
    ScopeBorrow(std::shared_ptr<detail::ScopeObjectControl> control, T* object) noexcept
        : Control(std::move(control))
        , Object(object)
    {
    }
    std::shared_ptr<detail::ScopeObjectControl> Control;
    T* Object{};
};

// Copyable token; never keeps T alive by itself. Only TryBorrow grants access.
template <class T>
class ScopeAccess final
{
public:
    ScopeAccess() = default;
    [[nodiscard]] ScopeAdmission Admission() const noexcept { return ScopeAdmission(Control); }
    [[nodiscard]] pg::Result<ScopeBorrow<T>> TryBorrow() const noexcept
    {
        const auto denied = [] { return std::unexpected(MakeModuleError(ModuleError::kNotReady)); };
        if (!Control || !Control->Module || !Control->Scope || !Control->Module->TryEnter())
        {
            return denied();
        }
        if (!Control->Scope->TryEnter())
        {
            Control->Module->Leave();
            return denied();
        }
        if (!Control->Gate.TryEnter())
        {
            Control->Scope->Leave();
            Control->Module->Leave();
            return denied();
        }
        return ScopeBorrow<T>{Control, static_cast<T*>(Control->Object)};
    }

private:
    friend class ScopeBuildContext;
    friend class detail::ScopeResourceAccess;
    explicit ScopeAccess(std::shared_ptr<detail::ScopeObjectControl> control) noexcept
        : Control(std::move(control))
    {
    }
    std::shared_ptr<detail::ScopeObjectControl> Control;
};
} // namespace pg::module
