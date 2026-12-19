#pragma once

#include <InputSystem.h>
#include <ModuleUse.h>

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace pg::input::detail
{
struct SessionData
{
    explicit SessionData(InputSystem& system)
        : System(system)
    {
    }
    ~SessionData()
    {
        while (!Owners.empty())
        {
            Owners.pop_back();
        }
    }
    SessionData(const SessionData&) = delete;
    SessionData& operator=(const SessionData&) = delete;
    SessionData(SessionData&&) = delete;
    SessionData& operator=(SessionData&&) = delete;

    InputSystem& System;
    ContextId Id{};
    std::vector<module::ModuleUse> Owners;
};

struct ControlSample
{
    BindingControl Control;
    Axis2 Value;
};
struct PhysicalSource
{
    DeviceId Device{};
    BindingControl Control;
    auto operator<=>(const PhysicalSource&) const = default;
};
struct BindingSource
{
    MappingId Mapping;
    std::size_t BindingIndex{};
    DeviceId Device{};
    auto operator<=>(const BindingSource&) const = default;
};
struct DeltaSum
{
    double X{};
    double Y{};
    [[nodiscard]] Axis2 ToAxis2() const noexcept
    {
        constexpr double kMax = std::numeric_limits<float>::max();
        const auto x = static_cast<float>(std::clamp(X, -kMax, kMax));
        const auto y = static_cast<float>(std::clamp(Y, -kMax, kMax));
        return {.X = x, .Y = y};
    }
};
struct ActionState
{
    ValueKind Type{};
    Behavior Mode{};
    std::map<BindingSource, Axis2> Contributions;
    Axis2 Value;
    DeltaSum PendingDelta;
};
struct ActiveMapping
{
    MappingId Id;
    std::int32_t Priority{};
    std::uint64_t Order{};
    bool operator==(const ActiveMapping&) const = default;
};

struct BindingSlot
{
    MappingId Mapping;
    std::size_t Index{};
    bool operator==(const BindingSlot&) const = default;
};
using BindingRoutes = std::map<BindingControl, std::vector<BindingSlot>>;
struct PhysicalControlState
{
    Axis2 Value;
    std::optional<ContextId> Receiver;
    // 连接快照中的按住状态没有配对的原始按下，真实释放按当时的焦点路由。
    bool HeldOnConnect{};
};
using PhysicalState = std::map<PhysicalSource, PhysicalControlState>;

struct EventBatch
{
    EventBatch();
    std::vector<Event> Raw;
    std::vector<Change> Changes;
};
struct StepAction
{
    ChangeValue Value;
    std::vector<Change> Changes;
};
struct StepSnapshot
{
    std::span<const ActiveMapping> Active;
    EventBatch Events;
    std::map<std::string_view, StepAction, std::less<>> Actions;
};
struct ContactId
{
    DeviceId Device{};
    std::uint64_t Contact{};
    auto operator<=>(const ContactId&) const = default;
};
struct PositionedChange
{
    std::size_t Position{};
    Change Entry;
};
struct PendingTouch
{
    std::size_t FirstChange{};
    std::map<std::string_view, Axis2, std::less<>> ValuesWithoutTouch;
    std::vector<BindingSource> Sources;
    std::vector<PositionedChange> ChangesWithoutTouch;
};
struct ContextState
{
    // 成员逆序析构，延迟关闭的会话最后释放所有者。
    std::unique_ptr<SessionData> ClosingSession;
    std::map<MappingId, MappingContext> Mappings;
    std::vector<ActiveMapping> Active;
    std::vector<std::vector<ActiveMapping>> PendingMappings;
    BindingRoutes Routes;
    std::set<BindingSource> AwaitNeutral;
    std::map<std::string, ActionState, std::less<>> Actions;
    EventBatch Pending;
    StepSnapshot Snapshot;
    std::set<ContactId> Contacts;
    std::optional<ContactId> Primary;
    std::optional<PendingTouch> UndeliveredTouch;
    bool Borrowed{};
    bool Suspended{};
};

[[nodiscard]] std::optional<ControlSample> ReadControl(const EventPayload& payload);
[[nodiscard]] Axis2 ApplyDeadZone(const Binding& binding, Axis2 value);
void Evaluate(ContextState& context, DeviceId device, const ControlSample& sample, bool neutralOnly = false);
[[nodiscard]] Axis2 Aggregate(const ActionState& action, std::span<const BindingSource> excluded = {});
[[nodiscard]] ChangeValue TypedValue(ValueKind type, Axis2 value);
void PublishState(ContextState& context, std::string_view key, ActionState& action,
                  std::optional<CancelReason> reason = {}, std::optional<CancelReason> reasonWithoutTouch = {});
void GateControl(ContextState& context, const PhysicalSource& source, Axis2 value);
void SortActive(std::vector<ActiveMapping>& active);
[[nodiscard]] BindingRoutes BuildRoutes(const ContextState& context, std::span<const ActiveMapping> active);
void PublishMappings(ContextState& context, const PhysicalState& physical);
} // namespace pg::input::detail

namespace pg::input
{
struct InputSystem::Impl
{
    std::map<ContextId, detail::ContextState> Contexts;
    detail::PhysicalState Physical;
    std::optional<ContextId> Focus;
    std::set<DeviceId> Disconnected;
    ContextId NextContext{1};
    std::uint64_t NextSequence{1};
    std::string Diagnostic;

    [[nodiscard]] std::unexpected<Error> Fail(std::string message);
    void EraseContext(ContextId id);
    void ClearDevice(DeviceId device);
    [[nodiscard]] Status ConnectDevice(DeviceId device, const DeviceSample& snapshot);
    void RefreshGates(detail::ContextState& context) const;
    void RouteControl(const Event& event, const detail::ControlSample& sample, std::optional<ContextId>& receiver);
    void RouteTouch(DeviceId device, const TouchEvent& touch, std::optional<ContextId>& receiver);
};
} // namespace pg::input
