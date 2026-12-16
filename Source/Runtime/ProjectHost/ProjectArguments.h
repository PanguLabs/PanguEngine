#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>

namespace pg::project
{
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

[[nodiscard]] inline std::optional<DesktopEditorArguments>
ParseDesktopEditorArguments(std::span<const std::wstring_view> args)
{
    DesktopEditorArguments result;
    while (!args.empty())
    {
        const auto flag = args.front();
        args = args.subspan(1);
        const bool hasValue = !args.empty() && !args.front().empty();
        if (flag == L"--project" && result.Manifest.empty() && hasValue)
        {
            result.Manifest = args.front();
            args = args.subspan(1);
            continue;
        }
        if (result.Mode != DesktopEditorMode::kActivate || (flag != L"--edit-scene" && flag != L"--play-scene"))
        {
            return std::nullopt;
        }
        const bool edit = flag == L"--edit-scene";
        if (!edit && !hasValue)
        {
            return std::nullopt;
        }
        result.Mode = edit ? DesktopEditorMode::kEdit : DesktopEditorMode::kPlay;
        // 仅可选的编辑路径需让后续开关继续由参数循环识别。
        if (hasValue && (!edit || !args.front().starts_with(L"--")))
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
