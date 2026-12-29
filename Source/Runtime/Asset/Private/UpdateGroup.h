#pragma once
#include "RecordTable.h"
#include "Retirement.h"
#include <AssetUpdate.h>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>

namespace pg::asset::detail
{
using Participants = std::map<ProductId, std::vector<std::weak_ptr<UpdateParticipant>>>;

class UpdateGroup final
{
public:
    UpdateGroup() = default;
    ~UpdateGroup();
    UpdateGroup(const UpdateGroup&) = delete;
    UpdateGroup& operator=(const UpdateGroup&) = delete;
    UpdateGroup(UpdateGroup&&) = delete;
    UpdateGroup& operator=(UpdateGroup&&) = delete;
    [[nodiscard]] static std::vector<std::unique_ptr<UpdateGroup>> Partition(const RecordTable& records,
                                                                             const AssetSource& source);
    [[nodiscard]] Status Prepare(LoadGraph& graph, const AssetSource& source, UpdateReason reason,
                                 const Participants& participants);
    [[nodiscard]] Status PublishLocked(LoadGraph& graph, const AssetSource& source);
    void Commit();
    void Notify();
    [[nodiscard]] bool HasChanges() const { return !Changed.empty(); }
    void RejectLocked(RecordTable& records) const;

private:
    struct Candidate
    {
        RecordKey Expected;
        std::uint64_t Revision{};
        std::unique_ptr<Record> NewRecord;
        Reservation Held;
        std::unique_ptr<PayloadVersion> Version;
    };
    [[nodiscard]] Status Assemble(LoadGraph& graph, const AssetSource& source, ProductId id);
    std::set<ProductId> Members;
    std::set<ProductId> Changed;
    std::map<ProductId, Candidate> Items;
    std::vector<ProductId> Order;
    std::shared_ptr<UpdateBudget> Budget = std::make_shared<UpdateBudget>();
    std::vector<std::shared_ptr<UpdateParticipant>> Ready;
    bool Committed{};
};

struct UpdateTransaction
{
    AssetSource Source;
    std::vector<std::unique_ptr<UpdateGroup>> Groups;
    std::optional<Error> Failure;
};
} // namespace pg::asset::detail
