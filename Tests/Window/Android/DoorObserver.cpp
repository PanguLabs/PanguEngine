#include "MobileObservation.h"

#include <Actions.h>
#include <InputContext.h>
#include <InputMapping.h>
#include <RendererTypes.h>
#include <SceneContentTypes.h>
#include <SceneGraph.h>
#include <SceneTransform.h>
#include <World.h>
#include <WorldInput.h>
#include <android/log.h>
#include <unistd.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace pg::app::detail
{
namespace
{
constexpr std::size_t kTranslationX = 12;
constexpr input::MappingId kMapping{.Bytes = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x30, 0}};
using project::OriginGame::kInteract;

class DoorObserver final : public MobileObservation
{
public:
    void Start(const void* activity, std::uint64_t session) noexcept
    {
        Activity = activity;
        Session = session;
        Record("start");
    }

    void Record(std::string_view event) noexcept override
    {
        __android_log_write(
            ANDROID_LOG_INFO, "PanguDoor",
            std::format("session={} pid={} activity={} {}", Session, getpid(), Activity, event).c_str());
    }

    void Loaded(ecs::World& world, std::span<const scene::InstanceBinding> published) noexcept override
    {
        if (published.empty())
        {
            return;
        }
        const auto& graph = world.Scenes();
        const scene::ObjectKey door{.Placements = {}, .Node = {.Low = 0x1003}};
        const auto entity = graph.Find(published.front().Instance, door);
        if (!entity)
        {
            return;
        }
        const auto pose = graph.WorldTransform(*entity);
        if (!pose)
        {
            return;
        }
        Door = *entity;
        Record(std::format("loaded world={} x={}", static_cast<const void*>(&world), pose->Elements.at(kTranslationX)));
        // StepView 只在 OnUpdate 有效，提交后的门变换由 Advanced 读取。
        // NOLINTBEGIN(misc-include-cleaner) flecs 通过 World.h 导出。
        System = world.Native().system().kind(flecs::OnUpdate).run([this, &world](flecs::iter&) { ReadStep(world); });
        // NOLINTEND(misc-include-cleaner)
    }

    void Advanced(ecs::World& world, double deltaSeconds) noexcept override
    {
        if (!Door)
        {
            return;
        }
        const auto pose = world.Scenes().WorldTransform(*Door);
        if (!pose || !Sampled)
        {
            Record("invalid-step");
            return;
        }
        Record(std::format(
            "step step={} t={} delta={} presses={} held={:d} cancel={} x={} world={} active={:d} inputs={} context={}",
            ++Step, Time, deltaSeconds, Presses, Held, Cancellation, pose->Elements.at(kTranslationX),
            static_cast<const void*>(&world), Active, Inputs, ContextId));
        Sampled = false;
    }

    void Stopping() noexcept override
    {
        if (Door)
        {
            System.destruct();
            Door.reset();
            Record("stopping");
        }
    }

    void Context(const void* system, std::uint64_t id) noexcept override
    {
        Inputs = system;
        ContextId = id;
    }

    void Tick(std::int64_t nanoseconds, bool reset) noexcept override
    {
        Time = nanoseconds;
        if (reset)
        {
            Record(std::format("clock t={}", Time));
        }
    }

    void Presented(std::uint64_t nativeGeneration, renderer::SurfaceId surface) noexcept override
    {
        if (surface != Attached)
        {
            Attached = surface;
            ++Attachment;
        }
        Record(std::format("present generation={} attachment={}", nativeGeneration, Attachment));
    }

private:
    void ReadStep(ecs::World& world) noexcept
    {
        const auto step = ReadSimulationInput(world);
        if (!step || !step->Actions || Sampled)
        {
            Record("invalid-step");
            return;
        }
        Sampled = true;
        Presses = step->Actions->PressCount(kInteract);
        Held = step->Actions->Held(kInteract);
        Active = step->Actions->IsMappingActive(kMapping);
        Cancellation = -1;
        for (const auto& change : step->Actions->Changes())
        {
            if (change.Key == kInteract.Key && change.Kind == input::ChangeKind::kCanceled && change.Reason)
            {
                Cancellation = std::to_underlying(*change.Reason);
            }
        }
    }

    // NOLINTNEXTLINE(misc-include-cleaner) flecs 通过 World.h 导出。
    flecs::system System;
    std::optional<scene::EntityRef> Door;
    renderer::SurfaceId Attached;
    const void* Activity{};
    const void* Inputs{};
    std::uint64_t ContextId{};
    std::uint64_t Session{};
    std::uint64_t Attachment{};
    std::size_t Step{};
    std::size_t Presses{};
    std::int64_t Time{};
    int Cancellation{-1};
    bool Sampled{};
    bool Held{};
    bool Active{};
};
} // namespace

MobileObservation& StartDoorObservation(const void* activity) noexcept
{
    static std::atomic<std::uint64_t> session{};
    thread_local DoorObserver observer;
    observer = DoorObserver{};
    observer.Start(activity, session.fetch_add(1, std::memory_order_relaxed) + 1);
    return observer;
}
} // namespace pg::app::detail
