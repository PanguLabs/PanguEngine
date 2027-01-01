#include "../ECS/EcsHostFixture.h"
#include "../SceneGraph/EditorProjectFixture.h"
#include "Clipboard.h"
#include "Dialogs.h"
#include "EditorPlay.h"
#include <EditorAssetIndex.h>
#include <EngineHost.h>
#include <HostOperation.h>
#include <ModuleIdentity.h>
#include <Result.h>
#include <SceneBuiltinSchema.h>
#include <SceneContent.h>
#include <SceneContentTypes.h>
#include <SceneDocumentSession.h>
#include <SceneWorkspace.h>
#include <Window.h>
#include <array>
#include <chrono>
#include <cstddef>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>

namespace pg::window::detail
{
namespace
{
constexpr std::chrono::seconds kBudget{1};

class WaylandClipboard : public testing::Test
{
protected:
    [[nodiscard]] Status StartHost()
    {
        auto ready = ecs::test::StartEcsHost(Host, Report);
        Started = ready.has_value();
        return ready;
    }
    [[nodiscard]] engine::EngineHost& Engine() noexcept { return Host; }

    void TearDown() override
    {
        if (Started)
        {
            EXPECT_TRUE(Host.BeginShutdown(Report));
            EXPECT_TRUE(Host.TryFinishShutdown(Report));
        }
    }

private:
    engine::EngineHost Host;
    engine::HostOperationReport Report;
    bool Started{};
};

TEST_F(WaylandClipboard, Transfer)
{
    std::array<int, 2> descriptors{};
    ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC | O_NONBLOCK), 0);
    ClipboardFd reader{descriptors.front()};
    const auto source = std::make_shared<const std::string>("中文" + std::string(std::size_t{512} * 1024, 'x'));
    ClipboardState clipboard;
    EXPECT_FALSE(clipboard.ReadOwned());
    clipboard.Owned = source;
    EXPECT_EQ(clipboard.ReadOwned(), *source);
    ClipboardWrite writer{
        .Fd = ClipboardFd{descriptors.back()},
        .Text = source,
        .Deadline = ClipboardClock::now() + kBudget,
    };
    EXPECT_FALSE(writer.Poll(ClipboardClock::now()));
    EXPECT_GT(writer.Offset, 0U);
    EXPECT_LT(writer.Offset, source->size());
    std::string received;
    bool sent = false;
    while (!sent)
    {
        std::array<char, 8192> buffer{};
        const auto count = read(reader.Get(), buffer.data(), buffer.size());
        ASSERT_GT(count, 0);
        received.append(buffer.data(), static_cast<std::size_t>(count));
        sent = writer.Poll(ClipboardClock::now());
    }
    writer.Fd = {};
    auto rest = ReceiveClipboard(reader.Get(), ClipboardClock::now() + kBudget);
    ASSERT_TRUE(rest);
    EXPECT_EQ(received + *rest, *source);

    ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC | O_NONBLOCK), 0);
    reader = ClipboardFd{descriptors.front()};
    writer = {.Fd = ClipboardFd{descriptors.back()}, .Text = source, .Deadline = ClipboardClock::now() + kBudget};
    EXPECT_FALSE(ReceiveClipboard(reader.Get(), ClipboardClock::now() + std::chrono::milliseconds{5}));
    reader = {};
    EXPECT_TRUE(writer.Poll(ClipboardClock::now()));

    ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC | O_NONBLOCK), 0);
    reader = ClipboardFd{descriptors.front()};
    {
        const ClipboardFd malformed{descriptors.back()};
        constexpr std::string_view kInvalidUtf8{"\xC0\xAF"};
        ASSERT_EQ(write(malformed.Get(), kInvalidUtf8.data(), kInvalidUtf8.size()), 2);
    }
    EXPECT_FALSE(ReceiveClipboard(reader.Get(), ClipboardClock::now() + kBudget));
}

TEST_F(WaylandClipboard, CloseDialog)
{
    EXPECT_EQ(InterpretDialog(0, ""), DialogChoice::kSave);
    EXPECT_EQ(InterpretDialog(1, ""), DialogChoice::kCancel);
    EXPECT_EQ(InterpretDialog(1, "Discard\n"), DialogChoice::kDiscard);
    EXPECT_FALSE(InterpretDialog(2, ""));
    EXPECT_FALSE(InterpretDialog(0, "unexpected output"));
    EXPECT_FALSE(RunDialog("/nonexistent/pangu-zenity", "Save changes?", true));
}

TEST_F(WaylandClipboard, ActiveTransferCanOutliveInitialDeadline)
{
    std::array<int, 2> descriptors{};
    ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC | O_NONBLOCK), 0);
    const ClipboardFd reader{descriptors.front()};
    const auto payload = std::make_shared<const std::string>(std::size_t{1024} * 1024, 'x');
    auto now = ClipboardClock::time_point{};
    ClipboardWrite writer{.Fd = ClipboardFd{descriptors.back()}, .Text = payload, .Deadline = now + kBudget};
    std::string received;
    std::array<char, 4096> buffer{};
    while (!writer.Poll(now))
    {
        const auto count = read(reader.Get(), buffer.data(), buffer.size());
        ASSERT_GT(count, 0);
        received.append(buffer.data(), static_cast<std::size_t>(count));
        now += std::chrono::milliseconds{33};
    }
    writer.Fd = {};
    const auto tail = ReceiveClipboard(reader.Get(), ClipboardClock::now() + kBudget);
    ASSERT_TRUE(tail);
    EXPECT_EQ(received + *tail, *payload);
    EXPECT_GT(now, ClipboardClock::time_point{} + kBudget);
}

TEST_F(WaylandClipboard, StalledTransferExpiresAfterMakingProgress)
{
    std::array<int, 2> descriptors{};
    ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC | O_NONBLOCK), 0);
    const ClipboardFd reader{descriptors.front()};
    const auto payload = std::make_shared<const std::string>(std::size_t{1024} * 1024, 'x');
    const auto start = ClipboardClock::time_point{};
    ClipboardWrite writer{.Fd = ClipboardFd{descriptors.back()}, .Text = payload, .Deadline = start + kBudget};
    ASSERT_FALSE(writer.Poll(start));
    ASSERT_GT(writer.Offset, 0U);
    ASSERT_LT(writer.Offset, payload->size());
    EXPECT_TRUE(writer.Poll(start + std::chrono::seconds{6}));
}

TEST_F(WaylandClipboard, StalledTransfersReleaseSlotsForNextPaste)
{
    ClipboardState clipboard;
    clipboard.Owned = std::make_shared<const std::string>(std::size_t{1024} * 1024, 'x');
    const auto start = ClipboardClock::time_point{};
    constexpr std::size_t kSlots = 16;
    std::array<ClipboardFd, kSlots> readers;
    for (auto& reader : readers)
    {
        std::array<int, 2> descriptors{};
        ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC), 0);
        reader = ClipboardFd{descriptors.front()};
        clipboard.QueueWrite(ClipboardFd{descriptors.back()}, start);
    }
    clipboard.Poll(start);
    ASSERT_EQ(clipboard.Writes.size(), readers.size());
    for (const auto& transfer : clipboard.Writes)
    {
        EXPECT_GT(transfer.Offset, 0U);
        EXPECT_LT(transfer.Offset, clipboard.Owned->size());
    }

    const auto afterIdle = start + std::chrono::seconds{6};
    clipboard.Owned = std::make_shared<const std::string>("新的粘贴");
    std::array<int, 2> descriptors{};
    ASSERT_EQ(pipe2(descriptors.data(), O_CLOEXEC), 0);
    const ClipboardFd reader{descriptors.front()};
    clipboard.QueueWrite(ClipboardFd{descriptors.back()}, afterIdle);
    ASSERT_EQ(clipboard.Writes.size(), 1U);
    clipboard.Poll(afterIdle);
    EXPECT_TRUE(clipboard.Writes.empty());
    EXPECT_EQ(ReceiveClipboard(reader.Get(), ClipboardClock::now() + kBudget), *clipboard.Owned);
}

TEST_F(WaylandClipboard, NativeClosePreservesDocumentOnFailure)
{
    ASSERT_TRUE(StartHost());
    namespace fs = std::filesystem;
    constexpr scene::AssetId kScene{.Low = 1};
    const auto stamp = ClipboardClock::now().time_since_epoch().count();
    const auto root = fs::absolute("WaylandClose-" + std::to_string(stamp));
    ASSERT_TRUE(fs::create_directories(root / "Assets"));
    const auto bytes = scene::EncodeDocument({
        .Asset = kScene,
        .Kind = scene::DocumentKind::kScene,
        .Nodes = {{.Id = {.Low = 1}, .Name = "Root", .Parent = {}, .Components = {}}},
        .Placements = {},
        .Overrides = {},
    });
    ASSERT_TRUE(bytes);
    {
        std::ofstream source(root / "Assets/test.scene");
        source << *bytes;
        ASSERT_TRUE(source);
    }
    editor::EditorAssetIndex assets;
    ASSERT_NO_FATAL_FAILURE(editor::test::PrepareEditorProject(assets, root));
    editor::SceneDocumentSession document(Engine(), assets, root, scene::BuiltinSceneSchema(), module::ModuleId{});
    ASSERT_EQ(document.OpenScene("/Game/test.scene", editor::DirtyChoice::kAsk).State,
              editor::EditorOpenState::kOpened);
    auto* workspace = document.Workspace();
    ASSERT_NE(workspace, nullptr);
    const auto edit = [workspace, kScene](scene::NodeId id)
    {
        const editor::RestoreNode node{.Node = {.Id = id, .Name = "Unsaved", .Parent = {}, .Components = {}}};
        return workspace->Apply({.Document = kScene, .Operations = {{.Document = kScene, .Change = node}}});
    };
    ASSERT_TRUE(edit({.Low = 2}));
    editor::EditorPlay play;
    play.RequestClose(document);
    ASSERT_TRUE(play.ConfirmingClose());
    ASSERT_TRUE(play.ResolveNativeClose(document, RunDialog("/nonexistent/pangu-zenity", "Save changes?", true)));
    EXPECT_FALSE(play.Closing());
    EXPECT_TRUE(workspace->IsDirty(kScene));
    play.RequestClose(document);
    ASSERT_TRUE(play.ResolveNativeClose(document, InterpretDialog(1, "")));
    EXPECT_FALSE(play.Closing());
    EXPECT_TRUE(workspace->IsDirty(kScene));

    play.RequestClose(document);
    fs::rename(root / "Assets", root / "Offline");
    const auto failed = play.ResolveNativeClose(document, InterpretDialog(0, ""));
    fs::rename(root / "Offline", root / "Assets");
    EXPECT_FALSE(failed);
    EXPECT_FALSE(play.Closing());
    EXPECT_EQ(document.Workspace(), workspace);
    EXPECT_TRUE(workspace->IsDirty(kScene));
    EXPECT_TRUE(workspace->CanUndo());

    play.RequestClose(document);
    ASSERT_TRUE(play.ResolveNativeClose(document, InterpretDialog(0, "")));
    EXPECT_TRUE(play.Closing());
    EXPECT_FALSE(workspace->IsDirty(kScene));

    ASSERT_TRUE(edit({.Low = 3}));
    editor::EditorPlay discard;
    discard.RequestClose(document);
    ASSERT_TRUE(discard.ResolveNativeClose(document, InterpretDialog(1, "Discard\n")));
    EXPECT_TRUE(discard.Closing());
    EXPECT_TRUE(workspace->IsDirty(kScene));
    EXPECT_TRUE(document.Close());
}
} // namespace
} // namespace pg::window::detail
