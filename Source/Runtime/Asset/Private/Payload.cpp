#include "Payload.h"
#include "AssetSourceAccess.h"
#include "RecordTable.h"
#include <AssetError.h>
#include <AssetHandle.h>
#include <AssetLoader.h>
#include <Result.h>
#include <cstdint>
#include <expected>
#include <limits>
#include <mutex>
#include <set>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace pg::asset::detail
{
// 按具体版本遍历，旧版本留下的强边不一定仍在当前目录中。
bool HardDependencies::Reaches(const Record& target) const
{
    std::vector<const HardDependencies*> pending{this};
    std::set<const PayloadVersion*> seen;
    while (!pending.empty())
    {
        const auto* next = pending.back();
        pending.pop_back();
        for (const auto& child : next->Pins)
        {
            if (child->Owner == &target)
            {
                return true;
            }
            if (seen.insert(child.get()).second)
            {
                pending.push_back(&child->Children);
            }
        }
    }
    return false;
}

PayloadVersion::PayloadVersion(Record& record, HardDependencies children, PreparedPayload value)
    : Owner(&record)
    , Id(record.Key.Id)
    , Kind(record.Kind)
    , Provider(value.Provider())
    , Children(std::move(children))
    , Value(std::move(value))
{
}

Status HardDependencies::BindLocked(PayloadVersion& version)
{
    auto& count = version.Owner->Counts.Dependencies;
    if (count == std::numeric_limits<std::uint64_t>::max() ||
        version.Parents == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    ++count;
    ++version.Parents;
    Pins.emplace_back(&version);
    Views.push_back({.Id = version.Owner->Key.Id, .Payload = version.Value});
    return {};
}

void HardDependencies::KeepIdentities()
{
    if (Pins.empty())
    {
        return;
    }
    const std::scoped_lock lock(Pins.front()->Owner->Table->Gate->Mutex);
    for (auto& pin : Pins)
    {
        --pin->Parents;
        Identities.emplace_back(pin.release()->Owner);
    }
    Pins.clear();
    Views.clear();
}

void ReleaseIdentity::operator()(Record* record) const noexcept
{
    const std::scoped_lock lock(record->Table->Gate->Mutex);
    --record->Counts.Dependencies;
}

Result<std::uint64_t> RevisionOf(const Record* record)
{
    if (record == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    auto& gate = *record->Table->Gate;
    const std::scoped_lock lock(gate.Mutex);
    if (gate.Publishing)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (gate.Table == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    return record->Counts.Revision;
}

const PreparedPayload& ValueOf(const PayloadVersion& version) noexcept { return version.Value; }

Result<Borrowed> PinCurrent(const Record* record, std::string_view kind, const std::type_info& type)
{
    if (record == nullptr)
    {
        return std::unexpected(MakeAssetError(AssetError::kInvalidHandle));
    }
    auto& table = *record->Table;
    const std::scoped_lock lock(table.Gate->Mutex);
    if (table.Gate->Publishing)
    {
        return std::unexpected(MakeAssetError(AssetError::kBusy));
    }
    if (table.Gate->Table == nullptr || table.Gate->Closing || table.Blocked.contains(record->Key.Id))
    {
        return std::unexpected(MakeAssetError(AssetError::kClosed));
    }
    if (!record->Current || record->Kind != kind || *record->Current->Value.Type() != type)
    {
        return std::unexpected(MakeAssetError(AssetError::kTypeMismatch));
    }
    auto& current = *record->Current;
    if (current.Borrows == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    const auto& source = table.SourceFor(record->Key.Id);
    auto& origin = table.Origins.try_emplace(AssetSourceAccess::Batch(source).Value, source).first->second;
    if (origin.Borrows == std::numeric_limits<std::uint64_t>::max())
    {
        return std::unexpected(MakeAssetError(AssetError::kCapacityExhausted));
    }
    ++origin.Borrows;
    ++current.Borrows;
    return Borrowed(&current, ReleaseBorrow{.Origin = &origin});
}

void ReleaseBorrow::operator()(PayloadVersion* version) const noexcept
{
    const std::scoped_lock lock(version->Owner->Table->Gate->Mutex);
    --version->Borrows;
    --Origin->Borrows;
}

void ReleaseDependency::operator()(PayloadVersion* version) const noexcept
{
    const std::scoped_lock lock(version->Owner->Table->Gate->Mutex);
    --version->Parents;
    --version->Owner->Counts.Dependencies;
}
} // namespace pg::asset::detail
