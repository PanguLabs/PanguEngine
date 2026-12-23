#include "EditorInput.h"
#include "EditorPlatform.h"
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fontconfig/fontconfig.h>
#include <imgui.h>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>

namespace pg::editor
{
namespace
{
namespace fs = std::filesystem;

[[nodiscard]] fs::path EnvironmentPath(const char* name)
{
    // 编辑器只在主线程启动时读取路径，进程环境在运行期间保持稳定。
    // NOLINTNEXTLINE(concurrency-mt-unsafe)
    const auto* value = std::getenv(name);
    return value == nullptr ? fs::path{} : fs::path{value};
}

[[nodiscard]] fs::path ConfigDirectory()
{
    auto config = EnvironmentPath("XDG_CONFIG_HOME");
    if (config.is_absolute())
    {
        return config;
    }
    const auto home = EnvironmentPath("HOME");
    return home.is_absolute() ? home / ".config" : fs::path{};
}

[[nodiscard]] std::string_view FontString(const FcPattern* pattern, const char* property)
{
    FcChar8* value{};
    if (FcPatternGetString(pattern, property, 0, &value) != FcResultMatch)
    {
        return {};
    }
    // Fontconfig 的 UTF-8 字符串以 FcChar8* 表示。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    return reinterpret_cast<const char*>(value);
}
} // namespace

std::string EditorLayoutPath()
{
    auto path = EnvironmentPath("PANGU_EDITOR_LAYOUT_PATH");
    if (path.empty())
    {
        const auto config = ConfigDirectory();
        if (config.empty())
        {
            return {};
        }
        path = config / "PanguEngine" / "SceneEditor.ini";
    }
    const auto directory = path.has_parent_path() ? path.parent_path() : fs::path{"."};
    std::error_code error;
    fs::create_directories(directory, error);
    if (error || access(directory.c_str(), W_OK | X_OK) != 0)
    {
        return {};
    }
    const auto current = fs::path{path.string() + ".v2.ini"};
    if (fs::exists(current, error) && (!fs::is_regular_file(current, error) || access(current.c_str(), W_OK) != 0))
    {
        return {};
    }
    return error ? std::string{} : path.string();
}

std::string MergePlatformFont(ImFontAtlas& fonts)
{
    constexpr auto kMissing = "未找到中文字体，部分汉字将显示为缺字";
    constexpr auto kLanguage = std::to_array<FcChar8>({'z', 'h', '-', 'c', 'n', 0});
    constexpr auto kFamily = std::to_array<FcChar8>({'s', 'a', 'n', 's', '-', 's', 'e', 'r', 'i', 'f', 0});
    const std::unique_ptr<FcConfig, decltype(&FcConfigDestroy)> config(FcInitLoadConfigAndFonts(), FcConfigDestroy);
    const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> query(FcPatternCreate(), FcPatternDestroy);
    const auto* required = FcLangGetCharSet(kLanguage.data());
    if (!config || !query || required == nullptr ||
        FcPatternAddString(query.get(), FC_LANG, kLanguage.data()) == FcFalse ||
        FcPatternAddString(query.get(), FC_FAMILY, kFamily.data()) == FcFalse ||
        FcPatternAddCharSet(query.get(), FC_CHARSET, required) == FcFalse ||
        FcConfigSubstitute(config.get(), query.get(), FcMatchPattern) == FcFalse)
    {
        return kMissing;
    }
    FcDefaultSubstitute(query.get());
    FcResult result{};
    const std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)> candidates(
        FcFontSort(config.get(), query.get(), FcFalse, nullptr, &result), FcFontSetDestroy);
    if (!candidates || candidates->nfont <= 0)
    {
        return kMissing;
    }
    for (auto* candidate : std::span(candidates->fonts, static_cast<std::size_t>(candidates->nfont)))
    {
        FcCharSet* covered{};
        int index{};
        const auto format = FontString(candidate, FC_FONTFORMAT);
        const auto file = FontString(candidate, FC_FILE);
        if ((format != "TrueType" && format != "CFF") || file.empty() ||
            FcPatternGetCharSet(candidate, FC_CHARSET, 0, &covered) != FcResultMatch ||
            FcCharSetIsSubset(required, covered) == FcFalse ||
            FcPatternGetInteger(candidate, FC_INDEX, 0, &index) != FcResultMatch || index < 0)
        {
            continue;
        }
        ImFontConfig font;
        font.MergeMode = true;
        font.Flags = ImFontFlags_NoLoadError;
        // Fontconfig 的高 16 位表示可变字体实例，ImGui 只接受集合内的 face 编号。
        font.FontNo = static_cast<unsigned>(index) & 0xffffU;
        const std::string filename(file);
        if (fonts.AddFontFromFileTTF(filename.c_str(), 16.F, &font) != nullptr)
        {
            return "中文字体 " + filename;
        }
    }
    return kMissing;
}
} // namespace pg::editor
