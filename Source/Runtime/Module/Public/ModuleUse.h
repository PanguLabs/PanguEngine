#pragma once

#include <ModuleIdentity.h>
#include <PanguModuleExport.h>

namespace pg::module
{
namespace detail
{
struct ModuleRecord;
}

// 在会话使用期间阻止单模块卸载接纳。释放只递减计数，可在其他线程完成。
class PG_MODULE_API ModuleUse final
{
public:
    ModuleUse() noexcept = default;
    ~ModuleUse() noexcept;
    ModuleUse(const ModuleUse&) = delete;
    ModuleUse& operator=(const ModuleUse&) = delete;
    ModuleUse(ModuleUse&& other) noexcept;
    ModuleUse& operator=(ModuleUse&& other) noexcept;
    [[nodiscard]] explicit operator bool() const noexcept { return Record != nullptr; }
    [[nodiscard]] ModuleId Owner() const noexcept;
    void Release() noexcept;

private:
    friend class ModuleManager;
    explicit ModuleUse(detail::ModuleRecord& record) noexcept;
    detail::ModuleRecord* Record{};
};
} // namespace pg::module
