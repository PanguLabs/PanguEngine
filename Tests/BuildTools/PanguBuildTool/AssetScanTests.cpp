#include "AssetFileSystem.h"
#include "AssetWorkspace.h"
#include <AssetIdentity.h>
#include <AssetScan.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <gtest/gtest.h>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pg::asset_tools::test
{
namespace
{
using AssetScan = AssetWorkspace;

[[nodiscard]] auto FindFile(const ScanResult& result, std::string_view key)
{
    return std::ranges::find(result.Files, key, &FileRecord::Key);
}

[[nodiscard]] bool HasIssue(const ScanResult& result, AssetIssueCategory category, std::string_view key)
{
    return std::ranges::any_of(result.Issues, [category, key](const AssetIssue& issue)
                               { return issue.Category == category && issue.Key == key; });
}

[[nodiscard]] std::vector<std::string> SourceKeys(const ScanResult& result)
{
    std::vector<std::string> keys;
    for (const auto& file : result.Files)
    {
        if (file.Role == FileRole::kNativeSource || file.Role == FileRole::kExternalSource)
        {
            keys.push_back(file.Key);
        }
    }
    return keys;
}

void ScanUnchanged(const fs::path& workspace, std::span<const AssetMount> mounts, ScanResult& result)
{
    AssetTree before;
    AssetTree after;
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(workspace, before));
    result = ScanAssets(mounts);
    ASSERT_NO_FATAL_FAILURE(CaptureAssetTree(workspace, after));
    EXPECT_EQ(before, after);
    EXPECT_TRUE(result.Complete);
}

TEST_F(AssetScan, MountAndPair)
{
    const auto& workspace = WorkspaceRoot();
    const auto game = workspace / "Game";
    const std::array mounts{
        AssetMount{.VirtualPrefix = "/Plugins/weather", .PhysicalRoot = workspace / "Weather", .Owner = "weather"},
        AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = game, .Owner = "game", .ReadOnly = false},
        AssetMount{.VirtualPrefix = "/Engine", .PhysicalRoot = workspace / "Engine", .Owner = "engine"},
    };
    constexpr std::size_t kImageSize = 128UZ * 1024UZ;
    std::string image(kImageSize, '\0');
    for (const auto& mount : mounts)
    {
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(mount.PhysicalRoot / "Brick.PNG", image));
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(mount.PhysicalRoot / "Brick.PNG.meta", "metadata"));
    }
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Extra.png.meta", "orphan"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Fields.schema.json", "{}"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Buffer.bin", "buffer"));
    std::error_code error;
    fs::create_hard_link(game / "Buffer.bin", game / "BufferCopy.bin", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_hard_link(game / "Brick.PNG", game / "Notes.txt", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Notes;.txt", "unreferenced"));

    ScanResult result;
    ASSERT_NO_FATAL_FAILURE(ScanUnchanged(workspace, mounts, result));
    EXPECT_EQ(SourceKeys(result),
              (std::vector<std::string>{"/Engine/brick.png", "/Game/brick.png", "/Plugins/weather/brick.png"}));
    const auto brick = FindFile(result, "/Game/brick.png");
    ASSERT_NE(brick, result.Files.end());
    EXPECT_EQ(brick->OriginalPath, "Brick.PNG");
    EXPECT_EQ(brick->Length, kImageSize);
    EXPECT_EQ(brick->PairedKey, "/Game/brick.png.meta");
    const auto sidecar = FindFile(result, "/Game/brick.png.meta");
    ASSERT_NE(sidecar, result.Files.end());
    EXPECT_EQ(sidecar->Role, FileRole::kSidecar);
    EXPECT_EQ(sidecar->PairedKey, brick->Key);
    const auto schema = FindFile(result, "/Game/fields.schema.json");
    ASSERT_NE(schema, result.Files.end());
    EXPECT_EQ(schema->Role, FileRole::kAuxiliary);
    EXPECT_EQ(FindFile(result, "/Game/buffer.bin"), result.Files.end());
    EXPECT_EQ(FindFile(result, "/Game/notes.txt"), result.Files.end());
    const auto buffer = ReadAssetInput(mounts.at(1), "Buffer.bin");
    ASSERT_TRUE(buffer);
    EXPECT_EQ(*buffer, "buffer");
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kOrphanSidecar, "/Game/extra.png.meta"));
    const auto originalDigest = brick->Digest;
    const auto contents = ReadAssetInput(*brick);
    ASSERT_TRUE(contents);
    EXPECT_EQ(*contents, image);

    image.back() = '!';
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "Brick.PNG", image));
    const auto changed = ReadAssetInput(*brick);
    ASSERT_FALSE(changed);
    EXPECT_EQ(changed.error().Category, AssetIssueCategory::kInputChanged);
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(game / "New.scene", "scene"));
    fs::create_directory(game / "Moved", error);
    ASSERT_FALSE(error) << error.message();
    fs::rename(game / "Brick.PNG", game / "Moved" / "Brick.PNG", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::remove(game / "Extra.png.meta", error));
    ASSERT_FALSE(error) << error.message();

    ASSERT_NO_FATAL_FAILURE(ScanUnchanged(workspace, mounts, result));
    EXPECT_EQ(SourceKeys(result), (std::vector<std::string>{"/Engine/brick.png", "/Game/moved/brick.png",
                                                            "/Game/new.scene", "/Plugins/weather/brick.png"}));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kMissingSidecar, "/Game/moved/brick.png"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kOrphanSidecar, "/Game/brick.png.meta"));
    EXPECT_FALSE(HasIssue(result, AssetIssueCategory::kOrphanSidecar, "/Game/extra.png.meta"));
    const auto moved = FindFile(result, "/Game/moved/brick.png");
    ASSERT_NE(moved, result.Files.end());
    EXPECT_EQ(moved->OriginalPath, fs::path("Moved") / "Brick.PNG");
    EXPECT_NE(moved->Digest, originalDigest);
    EXPECT_TRUE(moved->PairedKey.empty());

    fs::rename(game / "Brick.PNG.meta", game / "Moved" / "Brick.PNG.meta", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_TRUE(fs::remove(game / "New.scene", error));
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(ScanUnchanged(workspace, mounts, result));
    const auto paired = FindFile(result, "/Game/moved/brick.png");
    ASSERT_NE(paired, result.Files.end());
    EXPECT_EQ(paired->PairedKey, "/Game/moved/brick.png.meta");
    EXPECT_TRUE(result.Issues.empty());
}

TEST_F(AssetScan, AliasAndEscape)
{
    const auto root = WorkspaceRoot() / "Sources";
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Upper.png", "first"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Outside.png", "outside"));

    std::error_code error;
    fs::create_hard_link(root / "Upper.png", root / "Linked.png", error);
    ASSERT_FALSE(error) << error.message();
    const fs::path composed = u8"caf\u00e9.png";
    const fs::path decomposed = u8"cafe\u0301.png";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / composed, "accent"));
    const bool unicodeDistinct = !fs::exists(root / decomposed, error);
    ASSERT_FALSE(error) << error.message();
    if (unicodeDistinct)
    {
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / decomposed, "decomposed"));
    }
    const bool caseDistinct = !fs::exists(root / "upper.png", error);
    ASSERT_FALSE(error) << error.message();
    if (caseDistinct)
    {
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "upper.png", "lower"));
    }

    const auto result = ScanAssets(mounts);
    EXPECT_FALSE(result.Complete);
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kPhysicalAlias, "/Game/upper.png"));
    EXPECT_EQ(FindFile(result, "/Game/linked.png"), result.Files.end());
    if (unicodeDistinct)
    {
        EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kPathCollision, "/Game/cafe\xcc\x81.png"));
    }
    if (caseDistinct)
    {
        EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kPathCollision, "/Game/upper.png"));
    }
    const auto lexical = ReadAssetInput(mounts.front(), "../Outside.png");
    ASSERT_FALSE(lexical);
    EXPECT_EQ(lexical.error().Category, AssetIssueCategory::kOutsideRoot);
    EXPECT_EQ(lexical.error().Location, "../Outside.png");
}

#ifdef __linux__
TEST_F(AssetScan, ClassifiesNativeNamesBeforeUtf8Validation)
{
    const auto root = WorkspaceRoot() / "Sources";
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Room.scene", "scene"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Notes-\xff.txt", "unreferenced"));

    const auto ignored = ScanAssets(mounts);
    EXPECT_TRUE(ignored.Complete);
    EXPECT_TRUE(ignored.Issues.empty());
    EXPECT_EQ(SourceKeys(ignored), (std::vector<std::string>{"/Game/room.scene"}));

    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Brick-\xff.PnG", "asset"));
    const auto invalid = ScanAssets(mounts);
    EXPECT_FALSE(invalid.Complete);
    ASSERT_EQ(invalid.Issues.size(), 1U);
    EXPECT_TRUE(HasIssue(invalid, AssetIssueCategory::kInvalidPath, "/Game"));
    EXPECT_EQ(SourceKeys(invalid), (std::vector<std::string>{"/Game/room.scene"}));
}
#endif

TEST_F(AssetScan, LinkBoundaries)
{
    const auto root = WorkspaceRoot() / "Sources";
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Deep" / "Local.png", "inside"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Outside.png", "outside"));
    std::error_code error;
    fs::create_symlink("../Outside.png", root / "Escape.png", error);
    constexpr int kWindowsPrivilegeNotHeld = 1314;
    if (error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
        error.value() == kWindowsPrivilegeNotHeld)
    {
        GTEST_SKIP() << error.message();
    }
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Missing.png", root / "Dangling.png", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink("..", root / "Deep" / "Loop", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Deep/Local.png", root / "Link.png", error);
    ASSERT_FALSE(error) << error.message();
    const fs::path composed = u8"br\u00fbl\u00e9.png";
    const fs::path decomposed = u8"bru\u0302le\u0301.png";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / composed, "readable"));
    const bool unicodeDistinct = !fs::exists(root / decomposed, error);
    ASSERT_FALSE(error) << error.message();
    if (unicodeDistinct)
    {
        fs::create_symlink("Missing.png", root / decomposed, error);
        ASSERT_FALSE(error) << error.message();
    }
#ifndef _WIN32
    fs::create_symlink("Deep/Local.png/../Local.png", root / "FileParent.png", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Deep/Local.png/.", root / "FileDot.png", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_symlink("Deep/Local.png/", root / "FileSlash.png", error);
    ASSERT_FALSE(error) << error.message();
#endif

    const auto result = ScanAssets(mounts);
    EXPECT_FALSE(result.Complete);
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kOutsideRoot, "/Game/escape.png"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kUnreadable, "/Game/dangling.png"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kDirectoryCycle, "/Game/deep/loop"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kPhysicalAlias, "/Game/link.png"));
    if (unicodeDistinct)
    {
        constexpr std::string_view kConflict = "/Game/bru\xcc\x82le\xcc\x81.png";
        EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kPathCollision, kConflict));
        EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kUnreadable, kConflict));
        EXPECT_EQ(FindFile(result, kConflict), result.Files.end());
    }
#ifndef _WIN32
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kUnreadable, "/Game/fileparent.png"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kUnreadable, "/Game/filedot.png"));
    EXPECT_TRUE(HasIssue(result, AssetIssueCategory::kUnreadable, "/Game/fileslash.png"));
#endif
    EXPECT_EQ(FindFile(result, "/Game/escape.png"), result.Files.end());
    const auto escaped = ReadAssetInput(mounts.front(), "Escape.png");
    ASSERT_FALSE(escaped);
    EXPECT_EQ(escaped.error().Category, AssetIssueCategory::kOutsideRoot);
}

TEST_F(AssetScan, RejectsReboundMount)
{
    const auto root = WorkspaceRoot() / "Sources";
    const std::array mounts{AssetMount{.VirtualPrefix = "/Game", .PhysicalRoot = root, .Owner = "game"}};
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Room.scene", "original"));
    const auto scanned = ScanAssets(mounts);
    ASSERT_TRUE(scanned.Complete);
    ASSERT_EQ(scanned.Files.size(), 1U);

    std::error_code error;
    fs::rename(root, WorkspaceRoot() / "Original", error);
    ASSERT_FALSE(error) << error.message();
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Room.scene", "original"));
    const auto rebound = ReadAssetInput(scanned.Files.front());
    ASSERT_FALSE(rebound);
    EXPECT_EQ(rebound.error().Category, AssetIssueCategory::kInputChanged);
}

TEST_F(AssetScan, KeepsOpenedDirectoryDuringLookup)
{
    const auto root = WorkspaceRoot() / "Sources";
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Active" / "Room.scene", "inside"));
    ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(WorkspaceRoot() / "Outside" / "Room.scene", "outside"));
    std::error_code error;
    const auto canonical = fs::canonical(root, error);
    ASSERT_FALSE(error) << error.message();
    const auto opened = detail::OpenRoot(canonical);
    ASSERT_TRUE(opened);
    const auto active = detail::ResolveEntry(*opened, *opened, canonical, "Active", "/Game/active", "Active", false);
    ASSERT_TRUE(active);
    ASSERT_TRUE(active->Folder);

    fs::rename(root / "Active", root / "Renamed", error);
    ASSERT_FALSE(error) << error.message();
    fs::create_directory_symlink("../Outside", root / "Active", error);
    if (error)
    {
        constexpr int kWindowsPrivilegeNotHeld = 1314;
        ASSERT_TRUE(error == std::errc::operation_not_permitted || error == std::errc::permission_denied ||
                    error.value() == kWindowsPrivilegeNotHeld);
        ASSERT_NO_FATAL_FAILURE(WriteAssetFixture(root / "Active" / "Room.scene", "replacement"));
    }
    else
    {
        const auto redirected = detail::ResolveEntry(*opened, *opened, canonical, "Active/Room.scene",
                                                     "/Game/active/room.scene", "Active/Room.scene", true);
        ASSERT_FALSE(redirected);
        EXPECT_EQ(redirected.error().Category, AssetIssueCategory::kOutsideRoot);
    }
    const auto listing = detail::ListDirectory(*active->Folder);
    ASSERT_FALSE(listing.Error) << listing.Error.message();
    ASSERT_EQ(listing.Entries.size(), 1U);
    EXPECT_EQ(listing.Entries.front().Name, "Room.scene");
    const auto resolved = detail::ResolveEntry(*opened, active->Folder, canonical, "Room.scene",
                                               "/Game/active/room.scene", "Active/Room.scene", true);
    ASSERT_TRUE(resolved);
    ASSERT_EQ(resolved->Kind, detail::EntryKind::kFile);
    std::array<char, 16> buffer{};
    const auto bytes = resolved->File.Read(buffer);
    ASSERT_TRUE(bytes);
    EXPECT_EQ(std::string_view(buffer.data(), *bytes), "inside");
}
} // namespace
} // namespace pg::asset_tools::test
