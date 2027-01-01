#pragma once

#include "DesktopInput.h"
#include <AssetPath.h>
#include <EditorAssetAccess.h>
#include <EditorPlay.h>
#include <InputEvent.h>
#include <InputSystem.h>
#include <PanguPlatform.h>
#include <PlayInput.h>
#include <PlaySnapshot.h>
#include <PreviewWorker.h>
#include <RenderScene.h>
#include <ScenePlaySession.h>
#include <ScopeIdentity.h>
#include <World.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <imgui.h>
#include <nlohmann/json.hpp>
#include <print>
#include <string>
#include <utility>
#if PG_PLATFORM_WINDOWS
#include <process.h>
#else
#include <unistd.h>
#endif

namespace pg::editor
{
struct PreviewMonitorTestAccess
{
    [[nodiscard]] static bool Building(const PreviewMonitor& monitor)
    {
        return monitor.Pending && !monitor.Pending->Fingerprint.empty();
    }
};

// 仅隔离生产图编译。输入在 ImGui 的正常事件队列中跨帧消费，不访问工作区的编辑命令。
namespace observation
{
using Json = nlohmann::json;
inline Json& Controls()
{
    static thread_local Json items;
    return items;
}
inline void Item(const std::string& name)
{
    if (ImGui::IsItemVisible())
    {
        const auto low = ImGui::GetItemRectMin();
        const auto high = ImGui::GetItemRectMax();
        Controls().emplace(name, Json{(low.x + high.x) / 2, (low.y + high.y) / 2});
    }
}
struct Probe
{
    std::string Session;
    unsigned Request{};
    unsigned Frame{};
    std::string Batch;
    bool Awaiting{};
    bool Capturing{};
    bool Reopen{};
    bool Closing{};
    std::string Control;
    bool CloseWhileBuilding{};

    explicit Probe(const std::filesystem::path& project)
    {
        std::println("editor project={}", asset_tools::AssetPathUtf8(project));
        std::ifstream session("session");
        session >> Session;
#if PG_PLATFORM_WINDOWS
        const auto pid = _getpid();
#else
        const auto pid = getpid();
#endif
        std::println("editor session={} pid={}", Session, pid);
    }

    void Input()
    {
        Controls() = Json::object();
        if (Awaiting || Session.empty())
        {
            return;
        }
        std::ifstream stream(std::format("{}.command", Request + 1));
        if (!stream)
        {
            return;
        }
        const auto action = Json::parse(stream, nullptr, false);
        if (!action.is_object() || action.value("session", "") != Session)
        {
            return;
        }
        ++Request;
        Awaiting = true;
        Capturing = action.value("capture", false);
        auto& io = ImGui::GetIO();
        if (action.contains("x"))
        {
            io.AddMousePosEvent(action.at("x").get<float>(), action.at("y").get<float>());
        }
        if (action.contains("down"))
        {
            io.AddMouseButtonEvent(0, action.at("down").get<bool>());
        }
        if (action.contains("text"))
        {
            io.AddInputCharactersUTF8(action.at("text").get<std::string>().c_str());
        }
        if (action.contains("select"))
        {
            const auto down = action.at("select").get<bool>();
            io.AddKeyEvent(ImGuiMod_Ctrl, down);
            io.AddKeyEvent(ImGuiKey_A, down);
        }
        Control = action.value("replay", "");
        Reopen = action.value("reopen", false);
        Closing = action.value("close", false);
        CloseWhileBuilding |= action.value("drain", false);
    }

    // 用运行中 PIE 的输入上下文，分别在新建 Play 上重放十二个固定步。
    [[nodiscard]] bool Replay(ScenePlaySession& scene, PlayInput& inputState, app::detail::DesktopInput& desktop)
    {
        const auto control = std::exchange(Control, {});
        const bool pad = control == "FaceSouth";
        if ((!pad && control != "E") || !desktop.Focus(inputState.Context()))
        {
            return false;
        }
        const auto submit = [&](input::EventPayload payload)
        {
            return desktop.System().Submit(
                {.Timestamp = {}, .DeviceId = pad ? 2U : 1U, .WindowId = {}, .Payload = std::move(payload)},
                inputState.Context());
        };
        if (pad && !submit(input::DeviceConnectedEvent{
                       .Sample = {.Kind = input::DeviceKind::kGamepad, .Name = "Pad", .Controls = {}},
                   }))
        {
            return false;
        }
        auto now = EditorPlay::Clock::now();
        inputState.Play().ResetClock();
        if (inputState.Step(scene, now) != false)
        {
            return false;
        }
        const auto door = scene.FindPlay({.Instance = {}, .Object = {.Placements = {}, .Node = {.Low = 0x1003}}});
        const auto world = scene.PlayWorld().TryBorrow();
        if (!world || !door)
        {
            return false;
        }
        for (unsigned index = 0; index < 12; ++index)
        {
            if (index < 8 && index % 3 != 2)
            {
                const bool down = index % 3 == 0;
                const auto submitted =
                    pad ? submit(input::GamepadButtonEvent{.Button = input::GamepadButton::kFaceSouth, .Down = down})
                        : submit(input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = down});
                if (!submitted)
                {
                    return false;
                }
            }
            now += std::chrono::milliseconds(250);
            if (inputState.Step(scene, now) != true)
            {
                return false;
            }
            const auto pose = (*world)->Scenes().WorldTransform(*door);
            if (!pose)
            {
                return false;
            }
            std::println("editor {} x={:.6f}", control, pose->Elements.at(12));
        }
        inputState.Play().ResetClock();
        std::println("editor trajectory {} steps=12", control);
        return desktop.Focus(desktop.EditorContext()).has_value();
    }
    void Published(const PreviewResult& candidate)
    {
        Batch = candidate.Stamp.Batch;
        Json products;
        for (const auto& [id, product] : candidate.Products)
        {
            products.emplace(asset_tools::FormatAssetId(id.Asset), Json{product.ContentHash, product.Rebuilt});
        }
        std::println("publication {}",
                     Json{
                         {"session", Session},
                         {"batch", Batch},
                         {"projectId", asset_tools::FormatAssetId(candidate.ProjectId)},
                         {"manifest", candidate.ManifestHash},
                         {"payload", candidate.Payload.generic_string()},
                         {"products", products},
                     }
                         .dump());
    }
    void MarkFrame() const
    {
        // 呈现成功后才递增 Frame。重试取图时仍须按图中的实际帧匹配该帧的状态。
        auto* list = ImGui::GetForegroundDrawList();
        for (unsigned bit = 0; bit < 32; ++bit)
        {
            const auto x = 4.F + (static_cast<float>(bit) * 6.F);
            const auto y = ImGui::GetIO().DisplaySize.y - 10.F;
            list->AddRectFilled({x, y}, {x + 6.F, y + 6.F},
                                ((Frame + 1U) & (1U << bit)) != 0 ? IM_COL32_WHITE : IM_COL32_BLACK);
        }
    }
    void Presented(EditorAssetAccess& access, module::ScopeHandle preview, module::ScopeHandle pie,
                   const renderer::RenderView& view, std::uint64_t device, bool ready, bool dirty,
                   std::string_view diagnostic, std::string_view key)
    {
        ++Frame;
        if (!Awaiting && !Capturing)
        {
            return;
        }
        Awaiting = false;
        const auto stats = access.Inspect();
        Json products = Json::object();
        for (const auto& [id, product] : access.Published().Products)
        {
            const auto state = access.Check(id, product.InputHash);
            const auto holder = std::ranges::find(stats.Holders, RuntimeProduct(id), &asset::AssetHolders::Id);
            products.emplace(asset_tools::FormatAssetId(id.Asset),
                             Json{
                                 {"batch", state.Batch},
                                 {"hash", state.ContentHash},
                                 {"failed", !state.Failures.empty()},
                                 {"accepted", state.Accepted},
                                 {"kind", state.Kind},
                                 {"revision", holder == stats.Holders.end() ? 0 : holder->Revision},
                             });
        }
        const auto scope = [](module::ScopeHandle value)
        { return std::array<std::uint64_t, 3>{value.Domain, value.Slot, value.Generation}; };
        const auto size = ImGui::GetIO().DisplaySize;
        const Json row{
            {"request", Request},
            {"capture", Capturing},
            {"session", Session},
            {"frame", Frame},
            {"preview", scope(preview)},
            {"pie", scope(pie)},
            {"batch", Batch},
            {"device", device},
            {"ready", ready},
            {"dirty", dirty},
            {"diagnostic", diagnostic},
            {"scene", key},
            {"view", view.WorldToClip.Elements},
            {"controls", Controls()},
            {"size", {size.x, size.y}},
            {"products", products},
        };
        std::println("editor present {}", row.dump(-1, ' ', false, Json::error_handler_t::replace));
        std::fflush(stdout);
    }
};
} // namespace observation
} // namespace pg::editor
