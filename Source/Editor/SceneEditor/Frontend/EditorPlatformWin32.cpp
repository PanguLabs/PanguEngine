#include <windows.h> // IWYU pragma: keep

#include "EditorInput.h"
#include "EditorPlatform.h"
#include <array>
#include <filesystem>
#include <imgui.h>
#include <minwindef.h>
#include <processenv.h>
#include <string>
#include <sysinfoapi.h>
#include <system_error>

namespace pg::editor
{
namespace
{
[[nodiscard]] std::filesystem::path EnvironmentPath(const wchar_t* name)
{
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (size == 0)
    {
        return {};
    }
    std::wstring value(size, L'\0');
    const auto length = GetEnvironmentVariableW(name, value.data(), size);
    if (length == 0 || length >= size)
    {
        return {};
    }
    value.resize(length);
    return std::filesystem::path{value};
}

} // namespace
std::string EditorLayoutPath()
{
    auto path = EnvironmentPath(L"PANGU_EDITOR_LAYOUT_PATH");
    if (path.empty())
    {
        const auto local = EnvironmentPath(L"LOCALAPPDATA");
        if (local.empty())
        {
            return {};
        }
        path = local / "PanguEngine" / "SceneEditor.ini";
    }
    std::error_code error;
    if (path.has_parent_path())
    {
        std::filesystem::create_directories(path.parent_path(), error);
    }
    const auto utf8 = path.u8string();
    return error ? std::string{} : std::string{utf8.begin(), utf8.end()};
}

std::string MergePlatformFont(ImFontAtlas& fonts)
{
    std::array<wchar_t, MAX_PATH> root{};
    const auto length = GetWindowsDirectoryW(root.data(), static_cast<UINT>(root.size()));
    if (length > 0 && length < root.size())
    {
        for (const auto* file : {"msyh.ttc", "simsun.ttc", "simhei.ttf"})
        {
            const auto path = std::filesystem::path(root.data()) / "Fonts" / file;
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error))
            {
                continue;
            }
            ImFontConfig config;
            config.MergeMode = true;
            const auto utf8 = path.u8string();
            const std::string name(utf8.begin(), utf8.end());
            if (fonts.AddFontFromFileTTF(name.c_str(), 16.F, &config) != nullptr)
            {
                return "中文字体 " + name;
            }
        }
    }
    return "未找到中文字体，部分汉字将显示为缺字";
}
} // namespace pg::editor
