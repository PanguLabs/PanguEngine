#pragma once
#include "Actions.h"
#include "OriginGameModule.h"

#include <ApplicationModule.h>
#include <DesktopLaunch.h>
#include <EcsModule.h>
#include <EngineHost.h>
#include <Error.h>
#include <InputAssets.h>
#include <InputEvent.h>
#include <InputModule.h>
#include <InputSession.h>
#include <InputSystem.h>
#include <ModuleDescriptor.h>
#include <ProjectSelection.h>
#include <RendererModule.h>
#include <Result.h>
#include <array>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming) -- 与项目模块命名空间一致。
namespace pg::project::OriginGame::door_fixture
{
constexpr auto kPress = input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = true};
constexpr auto kRelease = input::KeyEvent{.Physical = input::PhysicalKey::kE, .Logical = {}, .Down = false};
constexpr double kStep = 0.25;
constexpr std::array kQueries{
    ecs::QueryEcsModule, renderer::QueryRendererModule, input::QueryInputModule, app::QueryApplicationModule,
    QueryModule,
};

[[nodiscard]] inline std::string ReadBytes(const std::filesystem::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] inline input::ReadAsset ReadInputAssets(std::filesystem::path root)
{
    return [root = std::move(root)](std::string_view member) -> Result<std::vector<std::byte>>
    {
        const auto contents = ReadBytes(root / std::u8string{member.begin(), member.end()});
        if (contents.empty())
        {
            return std::unexpected(Error{ErrorDomainId::Constant<0x70672e646f6f72ULL>(), 1});
        }
        const auto bytes = std::as_bytes(std::span{contents});
        return std::vector<std::byte>{bytes.begin(), bytes.end()};
    };
}

struct DoorInput final
{
    void Open(engine::EngineHost& host, bool compiled = false)
    {
        std::string diagnostic;
        project::ProjectSelection selection;
        ASSERT_TRUE(project::ReadDesktopSettings(ReadBytes(PANGU_DOOR_PROJECT_SETTINGS), selection, diagnostic))
            << diagnostic;
        const auto bundle =
            compiled ? input::LoadRecipes(selection.Input, ReadInputAssets(PANGU_DOOR_COMPILED_ROOT), diagnostic)
                     : input::LoadSources(selection.Input, ReadInputAssets(PANGU_DOOR_TEST_ASSET_ROOT), diagnostic);
        ASSERT_TRUE(bundle) << diagnostic;
        auto session = input::OpenSession(host, System, bundle->Mappings, bundle->InitialMappings);
        ASSERT_TRUE(session) << System.LastDiagnostic();
        Context = session->Context();
        Session.emplace(std::move(*session));
        ASSERT_TRUE(System.SetFocus(Context));
    }
    void Close() { Session.reset(); }
    [[nodiscard]] Status Submit(input::EventPayload payload, input::DeviceId device = 1)
    {
        return System.Submit({.Timestamp = {}, .DeviceId = device, .WindowId = {}, .Payload = std::move(payload)},
                             Context);
    }
    input::InputSystem System;
    input::ContextId Context{};

    std::optional<input::InputSession> Session;
};
} // namespace pg::project::OriginGame::door_fixture
