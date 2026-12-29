#pragma once
#include <AssetHandle.h>
#include <cstdint>
#include <vector>

namespace pg::asset::detail
{
class RecordTable;
// 每组只抵扣本组内、随本次提交确定可释放的版本。所有查询均在 RecordGate 下执行。
struct UpdateBudget
{
    std::vector<RecordKey> Replacing;
    std::uint64_t Prepared{};
    [[nodiscard]] std::uint64_t ReclaimableLocked(const RecordTable& records) const;
};
} // namespace pg::asset::detail
