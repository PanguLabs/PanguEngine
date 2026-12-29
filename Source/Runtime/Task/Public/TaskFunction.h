#pragma once

#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace pg::task::detail
{
#if defined(__cpp_lib_move_only_function) && __cpp_lib_move_only_function >= 202110L
template <class Signature>
using TaskFunction = std::move_only_function<Signature>;
#else
// 部分平台的 libc++ 未提供 move_only_function。仅支持 Task 使用的 noexcept 签名。
template <class Signature>
class TaskFunction;

template <class R, class... Args>
class TaskFunction<R(Args...) noexcept> final
{
public:
    TaskFunction() = default;
    // 与标准回调相同，空指针可直接初始化或清空聚合中的回调字段。
    // NOLINTNEXTLINE(cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
    TaskFunction(std::nullptr_t) noexcept {}
    template <class F>
        requires(!std::same_as<std::remove_cvref_t<F>, TaskFunction> &&
                 std::is_nothrow_invocable_r_v<R, std::decay_t<F>&, Args...> &&
                 std::constructible_from<std::decay_t<F>, F>)
    // 保持与 move_only_function 一致的赋值和指定初始化语义，转换已限定为匹配的 noexcept 工作体。
    // NOLINTNEXTLINE(cppcoreguidelines-explicit-constructor,misc-explicit-constructor)
    TaskFunction(F&& callable)
    {
        if constexpr (std::is_pointer_v<std::remove_cvref_t<F>> || std::is_member_pointer_v<std::remove_cvref_t<F>>)
        {
            if (callable == nullptr)
            {
                return;
            }
        }
        Target = std::make_unique<Model<std::decay_t<F>>>(std::forward<F>(callable));
    }

    [[nodiscard]] explicit operator bool() const noexcept { return Target != nullptr; }
    R operator()(Args... args) noexcept { return Target->Invoke(std::forward<Args>(args)...); }

private:
    struct Callable
    {
        Callable() = default;
        virtual ~Callable() = default;
        Callable(const Callable&) = delete;
        Callable& operator=(const Callable&) = delete;
        Callable(Callable&&) = delete;
        Callable& operator=(Callable&&) = delete;
        virtual R Invoke(Args... args) noexcept = 0;
    };
    template <class F>
    struct Model final : Callable
    {
        template <class U>
            requires(!std::same_as<std::remove_cvref_t<U>, Model> && std::constructible_from<F, U>)
        explicit Model(U&& function)
            : Function(std::forward<U>(function))
        {
        }
        R Invoke(Args... args) noexcept override
        {
            if constexpr (std::is_void_v<R>)
            {
                std::invoke(Function, std::forward<Args>(args)...);
            }
            else
            {
                return std::invoke(Function, std::forward<Args>(args)...);
            }
        }
        F Function;
    };

    std::unique_ptr<Callable> Target;
};
#endif
} // namespace pg::task::detail
