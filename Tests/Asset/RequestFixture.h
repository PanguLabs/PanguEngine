#pragma once
#include "Fixtures/LoaderProvider.h"
#include "RecordFixture.h"
#include <AssetHandle.h>
#include <AssetLoadHandle.h>
#include <AssetManager.h>
#include <Deployment/Entry.h>
#include <ScopeTestSupport.h>
#include <chrono>
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <memory>
#include <string_view>
#include <thread>
#include <utility>

namespace pg::asset
{
template <>
struct AssetType<test::Sample>
{
    static constexpr std::string_view kKind = "Sample";
};
namespace test
{
struct RequestFixture : RecordFixture
{
    std::unique_ptr<AssetManager> Manager;
    ClientId Client;
    void StartRequests(const std::function<void(deployment::DeploymentView&)>& adjust = {},
                       std::uint64_t resident = 1024)
    {
        ASSERT_NO_FATAL_FAILURE(Start(false, false, adjust));
        pg::test::Observer().Reset();
        auto manager = AssetManager::Create({
            .Source = *Source,
            .Domain = 17,
            .Limits = {.Resident = resident, .Soft = {}},
            .Loaders = Loaders,
            .Scheduler = *Tasks,
            .Types = {AssetTypeRegistration::For<Sample>()},
        });
        ASSERT_TRUE(manager);
        Manager = std::move(*manager);
        auto opened = Manager->OpenClient();
        ASSERT_TRUE(opened);
        Client = *opened;
    }
    template <class Predicate>
    bool Until(Predicate done)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds{5};
        while (!done())
        {
            if (!Manager->Pump(16) || std::chrono::steady_clock::now() >= end)
            {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    }
    bool Wait(const AssetLoadHandle& request)
    {
        return Until([&] { return request.IsComplete(); });
    }
};
} // namespace test
} // namespace pg::asset
