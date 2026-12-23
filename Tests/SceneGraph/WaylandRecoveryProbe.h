#pragma once

#include "DesktopDrawable.h"
#include "DesktopEvents.h"
#include "DesktopSurface.h"
#include "RendererShutdown.h"
#include <OverlayDraw.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <ScopeIdentity.h>
#include <Window.h>
#include <WindowTypes.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <print>
#include <string_view>
#include <thread>

namespace pg::test
{
class WaylandRecoveryProbe final
{
public:
    [[nodiscard]] static bool UploadsAtlas(const renderer::OverlayDraw& draw, std::uint64_t device)
    {
        return std::ranges::any_of(draw.AtlasUpdates,
                                   [device](const auto& update)
                                   {
                                       return update.Kind == renderer::OverlayAtlasUpdateKind::kCreate &&
                                              update.Texture.DeviceGeneration == device;
                                   });
    }

    // 主窗口的附件退役后，在同一设备上依次创建、呈现并销毁两个原生窗口。
    static void ReplaceWindows(renderer::RendererSession& session, app::detail::DesktopSurface& surface)
    {
        for (int index = 0; index < 2; ++index)
        {
            app::detail::DesktopEvents events;
            window::Window window;
            if (!window.Open({.Title = "Recovery", .Content = {.Width = 320, .Height = 240}}, window::Role::kEditor,
                             events))
            {
                return;
            }
            const auto id = window.Current().Id;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{5};
            while (window.Current().Framebuffer.Width == 0 || window.Current().Framebuffer.Height == 0)
            {
                if (std::chrono::steady_clock::now() >= deadline || !window.Pump())
                {
                    return;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{5});
            }
            const auto target = app::detail::BorrowDrawable(window);
            if (!target || !surface.Sync(*target, id))
            {
                [[maybe_unused]] const auto closed = app::detail::CloseRendererWithSurface(session);
                return;
            }
            const auto frame = session.Present({.G = 1.0F, .A = 1.0F});
            if (!surface.Retire(id))
            {
                [[maybe_unused]] const auto closed = app::detail::CloseRendererWithSurface(session);
                return;
            }
            if (!frame || *frame != renderer::FrameResult::kPresentRequested || !window.Close())
            {
                return;
            }
            std::println("PG retired native window={} device={}", id, session.OverlayDeviceGeneration());
        }
    }

    // 只在一次成功呈现之后触发。重挂必须先看到旧表面退役，再等待新表面首帧。
    [[nodiscard]] bool OnFrame(renderer::RendererSession& session, renderer::FrameResult frame,
                               renderer::SurfaceId surface, module::ScopeHandle world, bool drawable, bool uploaded)
    {
        if (frame == renderer::FrameResult::kReattach && Pending == "surface")
        {
            Retired = surface == PreviousSurface;
        }
        if (frame != renderer::FrameResult::kPresentRequested)
        {
            return false;
        }
        const auto device = session.OverlayDeviceGeneration();
        if (!Pending.empty())
        {
            const bool valid = drawable && world.IsValid() && world == PreviousWorld && surface.IsValid() &&
                               (Pending == "device" ? uploaded : Retired && surface != PreviousSurface);
            std::println("PG recovery {}-{} device={}->{} valid={}", Pending, Index, PreviousDevice, device, valid);
            Pending = {};
            ++Index;
            return false;
        }
        for (const std::string_view action : {"device", "surface"})
        {
            if (std::filesystem::exists(std::format("{}-{}", action, Index)))
            {
                Pending = action;
                PreviousWorld = world;
                PreviousSurface = surface;
                PreviousDevice = device;
                Retired = false;
                if (action == "device")
                {
                    return true;
                }
                session.RequestDetach(surface);
                break;
            }
        }
        return false;
    }

private:
    bool Retired{};
    int Index{1};
    std::string_view Pending;
    std::uint64_t PreviousDevice{};
    renderer::SurfaceId PreviousSurface;
    module::ScopeHandle PreviousWorld;
};
} // namespace pg::test
