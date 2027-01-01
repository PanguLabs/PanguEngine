#include "Content/InputRecipe.h"
#include "Error.h"
#include "Fixtures/InputProject/Actions.h"
#include "HostOperation.h"
#include "HostStartupConfig.h"
#include "InputAction.h"
#include "InputContext.h"
#include "InputEvent.h"
#include "InputManifest.h"
#include "InputMapping.h"
#include "InputModule.h"
#include "LogTypes.h"
#include "ModuleDescriptor.h"
#include "Result.h"
#include <EngineHost.h>
#include <InputAssets.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace pg::input::test
{
namespace
{
using namespace input_project;
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr MappingId kGame{{1}};
constexpr MappingId kOverlay{{2}};
const fs::path kRoot{PG_INPUT_PARITY_ROOT};
const InputManifest kManifest{
    .Mappings = {{.Id = kOverlay, .Path = "overlay.input"}, {.Id = kGame, .Path = "game.input"}},
    .InitialMappings = {{.Id = kGame, .Priority = 0}},
};
constexpr auto kReadError = Error{ErrorDomainId::Constant<1>(), 1};

std::vector<std::byte> Bytes(std::string_view text)
{
    const auto data = std::as_bytes(std::span(text));
    return {data.begin(), data.end()};
}

[[nodiscard]] Result<MappingBundle> ReadParityMappings(const ReadAsset& read, std::string& diagnostic)
{
    constexpr std::array kSelected{kOverlay, kGame};
    return LoadCookedMappings(kSelected, kManifest.InitialMappings, read, diagnostic);
}

[[nodiscard]] Result<MappingBundle> ReadParityMappings(const ReadAsset& read)
{
    std::string diagnostic;
    return ReadParityMappings(read, diagnostic);
}

ReadAsset FromDirectory(fs::path directory)
{
    return [directory = std::move(directory)](std::string_view name) -> Result<std::vector<std::byte>>
    {
        std::ifstream stream(directory / name, std::ios::binary);
        if (!stream)
        {
            return std::unexpected(kReadError);
        }
        const std::string contents{std::istreambuf_iterator<char>{stream}, {}};
        if (stream.bad())
        {
            return std::unexpected(kReadError);
        }
        return Bytes(contents);
    };
}

void CompareValue(const ChangeValue& a, const ChangeValue& b)
{
    ASSERT_EQ(a.index(), b.index());
    if (const auto* axis = std::get_if<Axis2>(&a))
    {
        const auto value = std::get<Axis2>(b);
        EXPECT_NEAR(axis->X, value.X, 1e-5F);
        EXPECT_NEAR(axis->Y, value.Y, 1e-5F);
    }
    else if (const auto* scalar = std::get_if<float>(&a))
    {
        EXPECT_NEAR(*scalar, std::get<float>(b), 1e-5F);
    }
    else
    {
        EXPECT_EQ(a, b);
    }
}

void CompareEvent(const Event& a, const Event& b)
{
    EXPECT_EQ(a.Timestamp, b.Timestamp);
    EXPECT_EQ(a.Sequence, b.Sequence);
    EXPECT_EQ(a.WindowId, b.WindowId);
    EXPECT_EQ(a.DeviceId, b.DeviceId);
    EXPECT_EQ(a.SynthesizedFromTouch, b.SynthesizedFromTouch);
    ASSERT_EQ(a.Payload.index(), b.Payload.index());
    std::visit(
        [&]<class T>(const T& value)
        {
            const auto& other = std::get<T>(b.Payload);
            if constexpr (std::same_as<T, KeyEvent>)
            {
                EXPECT_EQ(value.Physical, other.Physical);
                EXPECT_EQ(value.Logical, other.Logical);
                EXPECT_EQ(value.Down, other.Down);
                EXPECT_EQ(value.Repeat, other.Repeat);
                EXPECT_EQ(value.ConsumedByIme, other.ConsumedByIme);
            }
            else if constexpr (std::same_as<T, TouchEvent>)
            {
                EXPECT_EQ(value.Contact, other.Contact);
                EXPECT_EQ(value.Phase, other.Phase);
                CompareValue(value.Position, other.Position);
            }
            else if constexpr (std::same_as<T, GamepadStickEvent>)
            {
                EXPECT_EQ(value.Stick, other.Stick);
                CompareValue(value.Value, other.Value);
            }
            else if constexpr (std::same_as<T, GamepadTriggerEvent>)
            {
                EXPECT_EQ(value.Trigger, other.Trigger);
                CompareValue(value.Value, other.Value);
            }
            else if constexpr (std::same_as<T, MouseMotionEvent>)
            {
                CompareValue(value.Delta, other.Delta);
            }
            else if constexpr (std::same_as<T, DeviceConnectedEvent>)
            {
                EXPECT_EQ(value.Sample.Name, other.Sample.Name);
                EXPECT_EQ(value.Sample.Kind, other.Sample.Kind);
                EXPECT_EQ(value.Sample.VendorId, other.Sample.VendorId);
                EXPECT_EQ(value.Sample.ProductId, other.Sample.ProductId);
                EXPECT_TRUE(value.Sample.Controls.empty());
                EXPECT_TRUE(other.Sample.Controls.empty());
            }
            else if constexpr (!std::same_as<T, DeviceDisconnectedEvent>)
            {
                ADD_FAILURE() << "Unexpected event in parity sequence";
            }
        },
        a.Payload);
}

void CompareStep(StepView source, StepView cooked)
{
    EXPECT_EQ(source.PressCount(kInteract), cooked.PressCount(kInteract));
    EXPECT_EQ(source.Held(kInteract), cooked.Held(kInteract));
    EXPECT_EQ(source.Held(kMove), cooked.Held(kMove));
    CompareValue(source.Value(kMove), cooked.Value(kMove));
    CompareValue(source.Value(kLook), cooked.Value(kLook));
    for (const auto id : {kGame, kOverlay})
    {
        EXPECT_EQ(source.IsMappingActive(id), cooked.IsMappingActive(id));
    }
    ASSERT_EQ(source.RawEvents().size(), cooked.RawEvents().size());
    for (std::size_t i = 0; i < source.RawEvents().size(); ++i)
    {
        CompareEvent(source.RawEvents().subspan(i).front(), cooked.RawEvents().subspan(i).front());
    }
    ASSERT_EQ(source.Changes().size(), cooked.Changes().size());
    for (std::size_t i = 0; i < source.Changes().size(); ++i)
    {
        const auto& a = source.Changes().subspan(i).front();
        const auto& b = cooked.Changes().subspan(i).front();
        EXPECT_EQ(a.Key, b.Key);
        EXPECT_EQ(a.Kind, b.Kind);
        EXPECT_EQ(a.Reason, b.Reason);
        CompareValue(a.Value, b.Value);
    }
}

struct InputParity : ::testing::Test
{
    engine::EngineHost Host;

protected:
    void SetUp() override
    {
        const std::array<module::QueryModuleFn, 2> queries{QueryInputModule, QueryGame};
        engine::HostStartupConfig config{};
        config.Logging.Enabled = log::OutputMask::kNone;
        config.Logging.Required = log::OutputMask::kNone;
        config.AdditionalResidentQueries = queries;
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.Start(config, report));
    }
    void TearDown() override
    {
        engine::HostOperationReport report;
        ASSERT_TRUE(Host.BeginShutdown(report));
        ASSERT_TRUE(Host.TryFinishShutdown(report));
    }
};

KeyEvent Key(PhysicalKey physical, bool down) { return {.Physical = physical, .Logical = {}, .Down = down}; }

TEST_F(InputParity, SameSteps)
{
    fs::copy(kRoot / "Assets", "Assets", fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    const auto read = FromDirectory("Assets");
    std::string diagnostic;
    auto sources = LoadSources(kManifest, read, diagnostic);
    auto recipes = ReadParityMappings(FromDirectory(kRoot / "CompiledAssets"));
    ASSERT_TRUE(sources);
    ASSERT_TRUE(recipes);
    InputSystem source;
    InputSystem cooked;
    auto a = OpenSession(Host, source, sources->Mappings, sources->InitialMappings);
    auto b = OpenSession(Host, cooked, recipes->Mappings, recipes->InitialMappings);
    ASSERT_TRUE(a);
    ASSERT_TRUE(b);
    ASSERT_TRUE(source.SetFocus(a->Context()));
    ASSERT_TRUE(cooked.SetFocus(b->Context()));
    int time = 50;
    const auto send = [&](EventPayload payload, DeviceId device = 1)
    {
        Event const event{
            .Timestamp = std::chrono::steady_clock::time_point{std::chrono::milliseconds{time--}},
            .DeviceId = device,
            .WindowId = 4,
            .Payload = std::move(payload),
        };
        ASSERT_TRUE(source.Submit(event, a->Context()));
        ASSERT_TRUE(cooked.Submit(event, b->Context()));
    };
    const auto step = [&](const auto& check)
    {
        auto left = source.BeginStep(a->Context());
        auto right = cooked.BeginStep(b->Context());
        ASSERT_TRUE(left);
        ASSERT_TRUE(right);
        CompareStep(*left, *right);
        check(*left);
        ASSERT_TRUE(source.EndStep(a->Context()));
        ASSERT_TRUE(cooked.EndStep(b->Context()));
    };
    send(DeviceConnectedEvent{.Sample = {.Kind = DeviceKind::kGamepad, .Name = "Pad", .Controls = {}}}, 2);
    for (const auto key : {PhysicalKey::kW, PhysicalKey::kA, PhysicalKey::kS, PhysicalKey::kD})
    {
        send(Key(key, true));
    }
    send(GamepadStickEvent{.Value = {.X = 0.4F, .Y = 0.4F}}, 2);
    send(MouseMotionEvent{.Delta = {.X = 3, .Y = -2}}, 3);
    for (bool const down : {true, false, true, false})
    {
        send(Key(PhysicalKey::kE, down));
    }
    step(
        [](StepView view)
        {
            EXPECT_EQ(view.PressCount(kInteract), 2U);
            EXPECT_FALSE(view.Held(kInteract));
            EXPECT_NEAR(view.Value(kMove).X, 0.0928932F, 1e-5F);
            EXPECT_EQ(view.Value(kLook), (Axis2{3, -2}));
            EXPECT_EQ(view.RawEvents().size(), 11U);
        });
    send(GamepadTriggerEvent{.Trigger = GamepadTrigger::kRightTrigger, .Value = 0.7F}, 2);
    send(DeviceDisconnectedEvent{}, 2);
    send(DeviceConnectedEvent{.Sample = {.Kind = DeviceKind::kGamepad, .Name = "New Pad", .Controls = {}}}, 2);
    send(TouchEvent{.Contact = 7, .Phase = TouchPhase::kStart, .Position = {.X = 2, .Y = 3}}, 4);
    step(
        [](StepView view)
        {
            EXPECT_EQ(view.PressCount(kInteract), 2U);
            EXPECT_TRUE(view.Held(kInteract));
            EXPECT_EQ(view.Value(kLook), Axis2{});
            EXPECT_TRUE(std::ranges::contains(view.Changes(), CancelReason::kDeviceDisconnected, &Change::Reason));
        });
    send(TouchEvent{.Contact = 7, .Phase = TouchPhase::kCancel, .Position = {.X = 2, .Y = 3}}, 4);
    step(
        [](StepView view)
        {
            EXPECT_FALSE(view.Held(kInteract));
            EXPECT_TRUE(std::ranges::contains(view.Changes(), CancelReason::kSystemCanceled, &Change::Reason));
        });
    send(Key(PhysicalKey::kE, true));
    const std::array<MappingRequest, 1> block{ActivateMapping{.Id = kOverlay, .Priority = 5}};
    ASSERT_TRUE(source.QueueMappings(a->Context(), block));
    ASSERT_TRUE(cooked.QueueMappings(b->Context(), block));
    step(
        [](StepView view)
        {
            EXPECT_TRUE(view.Held(kInteract));
            EXPECT_FALSE(view.IsMappingActive(kOverlay));
        });
    step(
        [](StepView view)
        {
            EXPECT_TRUE(view.RawEvents().empty());
            EXPECT_TRUE(view.IsMappingActive(kOverlay));
            EXPECT_TRUE(view.Canceled(kInteract));
            EXPECT_FALSE(view.Held(kInteract));
        });
    const std::array<MappingRequest, 1> unblock{DeactivateMapping{kOverlay}};
    ASSERT_TRUE(source.QueueMappings(a->Context(), unblock));
    ASSERT_TRUE(cooked.QueueMappings(b->Context(), unblock));
    send(Key(PhysicalKey::kE, false));
    step([](StepView view) { EXPECT_TRUE(view.IsMappingActive(kOverlay)); });
    Json changed;
    {
        std::ifstream input("Assets/game.input");
        input >> changed;
    }
    for (auto& binding : changed.at("bindings"))
    {
        if (binding.at("control") == "Keyboard.E")
        {
            binding.at("control") = "Keyboard.B";
        }
    }
    {
        std::ofstream output("Assets/game.input");
        output << changed;
    }
    auto edited = LoadSources(kManifest, read, diagnostic);
    ASSERT_TRUE(edited);
    InputSystem reopened;
    auto fresh = OpenSession(Host, reopened, edited->Mappings, edited->InitialMappings);
    ASSERT_TRUE(fresh);
    ASSERT_TRUE(reopened.SetFocus(fresh->Context()));
    send(Key(PhysicalKey::kE, true));
    step([](StepView view) { EXPECT_EQ(view.PressCount(kInteract), 1U); });
    for (auto const key : {PhysicalKey::kE, PhysicalKey::kB})
    {
        ASSERT_TRUE(reopened.Submit({.Timestamp = {}, .DeviceId = 1, .WindowId = {}, .Payload = Key(key, true)},
                                    fresh->Context()));
        auto view = reopened.BeginStep(fresh->Context());
        ASSERT_TRUE(view);
        EXPECT_EQ(view->PressCount(kInteract), key == PhysicalKey::kB ? 1U : 0U);
        ASSERT_TRUE(reopened.EndStep(fresh->Context()));
    }
}

TEST_F(InputParity, RejectsBrokenDeployment)
{
    const auto disk = FromDirectory(kRoot / "CompiledAssets");
    const std::string indexPath = "Input/Index.json";
    const auto bytes = disk(indexPath);
    ASSERT_TRUE(bytes);
    const auto index = Json::parse(content::AsChars(*bytes));
    const auto path = index.at("entries").at(1).at("path").get<std::string>();
    auto original = disk(path);
    ASSERT_TRUE(original);
    std::size_t sourceReadCount = 0;
    const auto reject =
        [&](Json document, std::optional<std::vector<std::byte>> member = {}, std::string_view reason = "")
    {
        std::string diagnostic;
        const auto result = ReadParityMappings(
            [&](std::string_view name) -> Result<std::vector<std::byte>>
            {
                if (name.ends_with(".input"))
                {
                    ++sourceReadCount;
                }
                if (name == indexPath)
                {
                    return Bytes(document.dump());
                }
                if (name == path && member)
                {
                    return *member;
                }
                return disk(name);
            },
            diagnostic);
        EXPECT_FALSE(result);
        EXPECT_FALSE(diagnostic.empty());
        EXPECT_TRUE(diagnostic.contains(reason)) << diagnostic;
    };
    auto bad = index;
    bad.at("entries").erase(1);
    reject(bad);
    bad = index;
    bad.at("entries").push_back(bad.at("entries").at(1));
    reject(bad);
    bad = index;
    auto extra = bad.at("entries").at(1);
    extra.at("id") = "03000000000000000000000000000000";
    extra.at("path") = "Input/03000000000000000000000000000000.input.recipe";
    bad.at("entries").push_back(extra);
    reject(bad);
    bad = index;
    bad.at("entries").at(1) = extra;
    reject(bad);
    bad = index;
    bad.at("entries").at(1).at("path") = "../outside.input.recipe";
    reject(bad);
    bad = index;
    bad.at("version") = 2;
    reject(bad, {}, "Cook");
    bad = index;
    bad.at("entries").at(1).at("digest") = "1234567890abcdef";
    reject(bad, {}, path);
    bad = index;
    bad.at("initialMappings").at(0).at("priority") = 7;
    reject(bad);
    const auto rejectMember = [&](const Json& member, std::string_view reason)
    {
        const auto encoded = Json::to_cbor(member);
        const auto wire = std::as_bytes(std::span(encoded));
        // 独立按发布格式计算摘要，以便进入摘要通过后的成员校验。
        std::uint64_t digest = 14695981039346656037ULL;
        for (const auto value : encoded)
        {
            digest = (digest ^ value) * 1099511628211ULL;
        }
        auto document = index;
        document.at("entries").at(1).at("digest") = std::format("{:016x}", digest);
        reject(document, std::vector<std::byte>(wire.begin(), wire.end()), reason);
    };
    auto const member = Json::from_cbor(content::AsChars(*original));
    auto altered = member;
    altered.at("id") = index.at("entries").at(0).at("id");
    rejectMember(altered, "identity");
    altered = member;
    altered.at("recipeVersion") = 9;
    rejectMember(altered, "recook");
    altered = member;
    altered.at("bindings") = Json::array({false});
    rejectMember(altered, "bindings");
    for (const auto& missing : {indexPath, path})
    {
        std::string diagnostic;
        const auto result = ReadParityMappings(
            [&](std::string_view name) -> Result<std::vector<std::byte>>
            {
                if (name.ends_with(".input"))
                {
                    ++sourceReadCount;
                }
                return name == missing ? std::unexpected(kReadError) : disk(name);
            },
            diagnostic);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error(), kReadError);
        EXPECT_TRUE(diagnostic.contains(missing));
    }
    auto trailing = *bytes;
    trailing.insert(trailing.end(), {std::byte{}, std::byte{'!'}});
    EXPECT_FALSE(ReadParityMappings(
        [&](std::string_view name) -> Result<std::vector<std::byte>>
        {
            if (name.ends_with(".input"))
                ++sourceReadCount;
            return name == indexPath ? trailing : disk(name);
        }));
    EXPECT_EQ(sourceReadCount, 0U);
}

TEST_F(InputParity, InvalidInactiveActionIdentifiesBinding)
{
    auto bundle = ReadParityMappings(FromDirectory(kRoot / "CompiledAssets"));
    ASSERT_TRUE(bundle);
    auto& inactive = bundle->Mappings.front();
    ASSERT_EQ(inactive.Id, kOverlay);
    inactive.Bindings = bundle->Mappings.back().Bindings;
    inactive.Bindings.front().Action.Key = "game.unknown";
    InputSystem system;
    EXPECT_FALSE(OpenSession(Host, system, bundle->Mappings, bundle->InitialMappings));
    for (const auto* detail : {"02000000000000000000000000000000", "bindings[0]", "game.unknown"})
    {
        EXPECT_TRUE(system.LastDiagnostic().contains(detail));
    }
}

TEST_F(InputParity, EmptyProjectAndPreview)
{
    std::size_t reads = 0;
    const ReadAsset read = [&](std::string_view) -> Result<std::vector<std::byte>>
    {
        ++reads;
        return std::unexpected(kReadError);
    };
    const InputManifest empty;
    std::string diagnostic;
    const auto source = LoadSources(empty, read, diagnostic);
    const auto cooked = LoadCookedMappings({}, {}, read, diagnostic);
    ASSERT_TRUE(source && cooked);
    EXPECT_TRUE(source->Mappings.empty());
    EXPECT_TRUE(cooked->Mappings.empty());
    engine::HostOperationReport report;
    const auto preview = Host.CreateContext(report);
    ASSERT_TRUE(preview);
    const auto world = Host.CreateWorld(*preview, report);
    ASSERT_TRUE(world);
    ASSERT_TRUE(Host.BeginCloseScope(*preview, report));
    ASSERT_TRUE(Host.TryFinishCloseScope(*preview, report));
    EXPECT_EQ(reads, 0U);
}
} // namespace
} // namespace pg::input::test
