#pragma once

#include "AssetFixture.h"

#include <AssetError.h>
#include <AssetIdentityTypes.h>
#include <AssetSource.h>
#include <Deployment/AssetSourceAdapter.h>
#include <Deployment/Catalog.h>
#include <Deployment/CatalogSet.h>
#include <Deployment/Entry.h>
#include <Deployment/FileSource.h>
#include <Result.h>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace pg::asset::test
{
inline constexpr ChunkId kIndex{.Owner = Package{}, .Kind = ChunkKind::kInputIndex};

// 只替换外部包成员读取。先记录到达顺序，再等待许可，允许新尝试超越旧尝试。
struct ControlledSource
{
    struct Read
    {
        std::uint64_t Batch{};
        std::string Name;
        std::uint64_t Limit;
        std::thread::id Thread;
        std::optional<deployment::Checked<Bytes>> Reply;
    };
    struct Backend
    {
        std::mutex Mutex;
        std::condition_variable Changed;
        std::vector<Read> Reads;
        // 需要同步重读时按批次提供真实包成员，其余场景仍由 Release 控制时序。
        std::uint64_t Batch{};
        std::optional<deployment::Source> Package;

        [[nodiscard]] deployment::Checked<Bytes> Receive(std::string_view name, std::uint64_t limit)
        {
            std::unique_lock lock(Mutex);
            const auto index = Reads.size();
            Reads.push_back({
                .Batch = Batch,
                .Name = std::string{name},
                .Limit = limit,
                .Thread = std::this_thread::get_id(),
                .Reply = {},
            });
            Changed.notify_all();
            if (Package)
            {
                return Package->Read(name, limit);
            }
            Changed.wait_for(lock, std::chrono::seconds{10}, [&] { return Reads.at(index).Reply.has_value(); });
            auto& reply = Reads.at(index).Reply;
            if (!reply)
            {
                return std::unexpected(deployment::DeploymentError{
                    .Code = deployment::DeploymentErrorCode::kPath,
                    .Field = "timeout",
                    .Member = std::string{name},
                });
            }
            return std::move(*reply);
        }
    };
    std::shared_ptr<Backend> State = std::make_shared<Backend>();

    [[nodiscard]] Result<AssetSource> Open(std::string_view expected = "index",
                                           std::optional<std::uint64_t> length = {}) const
    {
        auto opened = Bundle{}.Open();
        if (!opened)
        {
            return std::unexpected(MakeAssetError(AssetError::kInvalidSource));
        }
        auto& member =
            opened->Index.Blocks.at({.Owner = deployment::Package{}, .Kind = deployment::BlockKind::kInputIndex})
                .Member;
        member.Size = length.value_or(expected.size());
        member.Sha256 = Digest(expected);
        opened->Source = deployment::Source{[state = State](std::string_view name, std::uint64_t limit)
                                            { return state->Receive(name, limit); }};
        return deployment::MakeAssetSource(std::make_shared<deployment::DeploymentView>(std::move(*opened)));
    }

    [[nodiscard]] bool Arrived(std::size_t count) const
    {
        std::unique_lock lock(State->Mutex);
        return State->Changed.wait_for(lock, std::chrono::seconds{5}, [&] { return State->Reads.size() >= count; });
    }
    [[nodiscard]] std::size_t PhysicalReads() const
    {
        const std::scoped_lock lock(State->Mutex);
        return State->Reads.size();
    }
    [[nodiscard]] Read At(std::size_t index) const
    {
        const std::scoped_lock lock(State->Mutex);
        return State->Reads.at(index);
    }
    void Release(std::size_t index, deployment::Checked<Bytes> bytes) const
    {
        const std::scoped_lock lock(State->Mutex);
        State->Reads.at(index).Reply.emplace(std::move(bytes));
        State->Changed.notify_all();
    }
};
} // namespace pg::asset::test
