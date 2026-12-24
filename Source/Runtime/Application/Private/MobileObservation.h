#pragma once

#include <PanguApplicationExport.h>
#include <cstdint>
#include <span>
#include <string_view>

namespace pg::ecs
{
class World;
}

namespace pg::scene
{
struct InstanceBinding;
}

namespace pg::renderer
{
class SurfaceId;
}

namespace pg::app::detail
{
// 在 Activity 的原生线程借用，不参与输入、模拟或渲染的决策。
class MobileObservation
{
public:
    virtual ~MobileObservation() = default;
    virtual void Loaded(ecs::World& world, std::span<const scene::InstanceBinding> published) noexcept = 0;
    virtual void Advanced(ecs::World& world, double deltaSeconds) noexcept = 0;
    virtual void Stopping() noexcept = 0;
    virtual void Record(std::string_view event) noexcept = 0;
    virtual void Context(const void* system, std::uint64_t id) noexcept = 0;
    virtual void Tick(std::int64_t nanoseconds, bool reset) noexcept = 0;
    virtual void Presented(std::uint64_t nativeGeneration, renderer::SurfaceId surface) noexcept = 0;

protected:
    MobileObservation() = default;
    MobileObservation(const MobileObservation&) = default;
    MobileObservation& operator=(const MobileObservation&) = default;
    MobileObservation(MobileObservation&&) = default;
    MobileObservation& operator=(MobileObservation&&) = default;
};

PG_APPLICATION_API void BindMobileObservation(MobileObservation* observer) noexcept;
[[nodiscard]] PG_APPLICATION_API MobileObservation* GetMobileObservation() noexcept;

#ifdef PG_ANDROID_DOOR_OBSERVER
[[nodiscard]] MobileObservation& StartDoorObservation(const void* activity) noexcept;
#endif
} // namespace pg::app::detail
