#include "PlayInput.h"
#include "DesktopInput.h"
#include <EditorAssetIndex.h>
#include <Error.h>
#include <InputAssets.h>
#include <MappingIdentity.h>
#include <ModuleError.h>
#include <Result.h>
#include <SceneEditor.h>
#include <SceneGraph.h>
#include <ScenePlaySession.h>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
namespace pg::editor
{
pg::Result<std::vector<std::byte>> ReadPlayAsset(const EditorProject& project, std::string_view name)
{
    namespace fs = std::filesystem;
    const auto invalid = std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidPath));
    const auto root = EditorAssetIndex::ResolveProjectAssets(project.Directory);
    const fs::path relative{std::u8string{name.begin(), name.end()}};
    if (!root || relative.has_root_path() || relative.lexically_normal() != relative || relative.empty() ||
        *relative.begin() == "..")
    {
        return invalid;
    }
    std::error_code error;
    const auto file = fs::canonical(*root / relative, error);
    if (error || file != *root / relative || !fs::is_regular_file(file, error))
    {
        return invalid;
    }
    std::ifstream stream(file, std::ios::binary);
    stream.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(stream.tellg());
    if (size <= 0 || std::cmp_greater(size, std::numeric_limits<std::streamsize>::max()) || !stream.seekg(0))
    {
        return invalid;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- 二进制流通过 char 写入字节存储。
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad())
    {
        return invalid;
    }
    return bytes;
}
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
    const auto bundle = input::LoadSources(Project.Input, Read, Message);
    if (!bundle)
    {
        return fail(bundle.error(), "Load input");
    }
    auto& game = State.Game.emplace();
    if (auto status = game.Start(Host, Desktop.System(), *bundle, true); !status)
    {
        // 会话校验以映射 ID 定位未声明动作，编辑器同时显示对应的源文件。
        Message = Desktop.System().LastDiagnostic();
        for (const auto& asset : Project.Input.Mappings)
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
    if (auto status = State.Start(session, report, now); !status)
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
        return fail(status.error(), "Attach play input");
    }
    return {};
}
} // namespace pg::editor
