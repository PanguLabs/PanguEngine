#pragma once

#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include <WindowTypes.h>
#endif
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>

namespace pg::project
{
#ifdef PG_PROJECT_DESKTOP_SETTINGS
struct GameArguments
{
    std::filesystem::path Project;
    std::filesystem::path Scene;
    std::optional<std::uint32_t> Width;
    std::optional<std::uint32_t> Height;
    std::optional<window::Mode> Display;
};
#endif

enum class DesktopEditorMode : std::uint8_t
{
    kActivate,
    kPlay,
    kEdit,
};

struct DesktopEditorArguments
{
    DesktopEditorMode Mode{};
    std::filesystem::path Manifest;
    std::optional<std::filesystem::path> Scene;
};

using DesktopEditorArgument = std::basic_string_view<std::filesystem::path::value_type>;

[[nodiscard]] inline std::optional<DesktopEditorArguments>
ParseDesktopEditorArguments(std::span<const DesktopEditorArgument> args)
{
    constexpr auto kOptionPrefix = std::to_array<DesktopEditorArgument::value_type>({'-', '-', 0});
    DesktopEditorArguments result;
    while (!args.empty())
    {
        const std::filesystem::path flag{args.front()};
        args = args.subspan(1);
        const bool hasValue = !args.empty() && !args.front().empty();
        if (flag == "--project" && result.Manifest.empty() && hasValue)
        {
            result.Manifest = args.front();
            args = args.subspan(1);
            continue;
        }
        if (result.Mode != DesktopEditorMode::kActivate || (flag != "--edit-scene" && flag != "--play-scene"))
        {
            return std::nullopt;
        }
        const bool edit = flag == "--edit-scene";
        if (!edit && !hasValue)
        {
            return std::nullopt;
        }
        result.Mode = edit ? DesktopEditorMode::kEdit : DesktopEditorMode::kPlay;
        // 仅可选的编辑路径需让后续开关继续由参数循环识别。
        if (hasValue && (!edit || !args.front().starts_with(kOptionPrefix.data())))
        {
            result.Scene.emplace(args.front());
            args = args.subspan(1);
        }
    }
    if (result.Mode != DesktopEditorMode::kActivate && result.Manifest.empty())
    {
        return std::nullopt;
    }
    return result;
}
} // namespace pg::project
