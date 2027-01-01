#pragma once
#include <AssetBudget.h>
#include <cstdint>
#include <vector>
namespace pg::asset::detail
{
class RecordTable;
struct Record;

// 仅在 RecordGate 锁内使用。模拟解除 Idle 父持有，不改变任一真实计数。
class Residency final
{
public:
    explicit Residency(const RecordTable& table, bool inspect = false);
    [[nodiscard]] Record* Candidate(const BudgetLimits& limits) const;

private:
    friend class RecordTable;
    friend class RequestTable;
    AssetStats Stats;
    std::vector<Record*> Roots;
    [[nodiscard]] static std::uint64_t Reclaimable(const std::vector<Record*>& roots);
};
} // namespace pg::asset::detail
