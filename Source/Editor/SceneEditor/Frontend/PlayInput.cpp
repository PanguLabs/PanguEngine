#include "PlayInput.h"
#include "DesktopInput.h"
#include "PlaySnapshot.h"
#include <AssetIdentity.h>
#include <AssetIdentityTypes.h>
#include <Error.h>
#include <HostOperation.h>
#include <MappingIdentity.h>
#include <ModuleError.h>
#include <Result.h>
#include <SceneEditor.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <expected>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
namespace pg::editor
{
pg::Status PlayInput::BindDriver(app::detail::WindowDriver& driver)
{
    if (State.Game)
    {
        return std::unexpected(module::MakeModuleError(module::ModuleError::kBusy));
    }
    const auto editor = Desktop.OpenEditor(driver.Current().Id);
    if (!editor)
    {
        return std::unexpected(editor.error());
    }
    State.Desktop = &Desktop;
    State.Editor = *editor;
    Driver = &driver;
    return Desktop.Focus(*editor);
}
pg::Status PlayInput::Start(ScenePlaySession& session, scene::SceneReport& report, EditorPlay::Clock::time_point now)
{
    report = {};
    Message.clear();
    const auto policy = std::exchange(NextPolicy, PlayPolicy::kStrict);
    const auto fail = [&](Error error, std::string_view stage) -> pg::Status
    {
        report.Failure = error;
        if (Message.empty())
        {
            Message = std::format("{} (domain {}, code {})", stage, error.Domain().Value(), error.Code());
        }
        return std::unexpected(error);
    };
    if (State.Game || State.Mode() != EditorPlay::State::kEditing || State.ConfirmingClose() || State.Closing() ||
        session.HasPlay())
    {
        return fail(module::MakeModuleError(module::ModuleError::kBusy), "Play unavailable");
    }
    if (Driver == nullptr)
    {
        return fail(module::MakeModuleError(module::ModuleError::kInvalidState), "Window driver unavailable");
    }
    const auto* index = session.AuthorIndex();
    if (index == nullptr || Project.AssetAccess == nullptr)
    {
        return fail(module::MakeModuleError(module::ModuleError::kInvalidState), "Missing editor asset host or index");
    }
    auto snapshot = PreparePlay(*session.Workspace(), session.Root(), *index, *Project.AssetAccess, policy, Message);
    if (!snapshot)
    {
        return fail(snapshot.error(), "Prepare Play");
    }
    auto& game = State.Game.emplace();
    if (auto status = game.Start(Host, Desktop.System(), snapshot->Input, true); !status)
    {
        // 会话校验以映射 ID 定位未声明动作，编辑器同时显示对应的源文件。
        Message = Desktop.System().LastDiagnostic();
        for (const auto& asset : snapshot->Manifest.Mappings)
        {
            if (Message.starts_with(input::content::FormatMappingId(asset.Id)))
            {
                Message = asset.Path + ": " + Message;
                break;
            }
        }
        State.Game.reset();
        return fail(status.error(), "Open input session");
    }
    if (auto status = State.Start(session, report, now, *snapshot); !status)
    {
        game.BeginStop();
        if (!session.HasPlay())
        {
            State.EndInput();
        }
        return fail(status.error(), "Start play world");
    }
    auto status = Desktop.Attach(game, *Driver);
    if (status)
    {
        status = Desktop.Focus(game.Context());
    }
    if (!status)
    {
        RequestStop();
        engine::HostOperationReport cleanup;
        if (auto stopped = FinishStop(session, cleanup); !stopped)
        {
            report.CleanupFailure = stopped.error();
        }
        return fail(status.error(), "Attach play input");
    }
    for (const auto& id : snapshot->Missing)
    {
        Message += std::format("Missing optional texture {}:{} (base color fallback)\n",
                               asset_tools::FormatAssetId(id.Asset), id.SubId);
    }
    Pending = std::move(*snapshot);
    return {};
}

pg::Status PlayInput::ConfirmStartup(const ScenePlaySession& session, bool ready,
                                     std::span<const asset::ProductId> replaced)
{
    const auto pending = std::exchange(Pending, std::nullopt);
    const auto* index = session.AuthorIndex();
    if (!pending || index == nullptr || Project.AssetAccess == nullptr)
    {
        RequestStop();
        return std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    }
    if (ready && replaced.empty())
    {
        return {};
    }
    auto accepted = ConfirmPlayFallbacks(*session.Workspace(), session.Root(), *index, *Project.AssetAccess, *pending,
                                         replaced, Message);
    if (!accepted)
    {
        RequestStop();
    }
    return accepted;
}
} // namespace pg::editor
