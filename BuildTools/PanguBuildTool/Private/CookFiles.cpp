#include "CookFiles.h"
#include "PathEncoding.h"
#include <PanguPlatform.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#if PG_PLATFORM_WINDOWS
#include <Windows.h> // IWYU pragma: keep
#include <fileapi.h>
#include <handleapi.h>
#include <minwinbase.h>
#include <stringapiset.h>
#include <winnls.h>
#else
#include <cstdio>
#endif
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build::cook
{
namespace
{
namespace fs = std::filesystem;
using plugin::PathToUtf8;
[[nodiscard]] std::unexpected<std::string> Failure(const fs::path& path, std::string_view reason)
{
    return std::unexpected(PathToUtf8(path, true) + ": " + std::string(reason));
}

[[nodiscard]] std::expected<std::string, std::string> EscapeDependency(const fs::path& path)
{
    const auto key = PathToUtf8(path, true);
    if (key.find_first_of("\r\n\\") != std::string::npos)
    {
        return Failure(path, "path cannot be represented in a Ninja depfile");
    }
    std::string escaped;
    for (const auto ch : key)
    {
        if (ch == ' ' || ch == '#' || ch == '\t')
        {
            escaped += '\\';
        }
        if (ch == '$')
        {
            escaped += '$';
        }
        escaped += ch;
    }
    return escaped;
}

[[nodiscard]] std::expected<std::string, std::string> BuildDepfile(const fs::path& output, const fs::path& manifest,
                                                                   const std::set<fs::path>& inputs,
                                                                   const fs::path& publishedRecipe)
{
    auto escaped = EscapeDependency(output);
    if (!escaped)
    {
        return escaped;
    }
    auto result = *std::move(escaped) + ":";
    const auto append = [&result](const fs::path& input) -> std::expected<void, std::string>
    {
        const auto entry = EscapeDependency(input);
        if (!entry)
        {
            return std::unexpected(entry.error());
        }
        result += " " + *entry;
        return {};
    };
    if (auto entry = append(manifest); !entry)
    {
        return std::unexpected(std::move(entry).error());
    }
    if (!publishedRecipe.empty())
    {
        if (auto entry = append(publishedRecipe); !entry)
        {
            return std::unexpected(std::move(entry).error());
        }
    }
    for (const auto& input : inputs)
    {
        if (auto entry = append(input); !entry)
        {
            return std::unexpected(std::move(entry).error());
        }
    }
    return result + "\n";
}

[[nodiscard]] fs::path StagingParent(const fs::path& destination)
{
    auto parent = destination.parent_path();
#if PG_PLATFORM_WINDOWS
    // 输出已转为绝对路径。为内部目录使用扩展长度路径，避免临时层级耗尽 MAX_PATH。
    const auto& name = parent.native();
    if (name.starts_with(LR"(\\?\)") || name.starts_with(LR"(\\.\)"))
    {
        return parent;
    }
    if (name.starts_with(LR"(\\)"))
    {
        return LR"(\\?\UNC\)" + name.substr(2);
    }
    return LR"(\\?\)" + name;
#else
    return parent;
#endif
}

class TemporaryFile final
{
public:
    explicit TemporaryFile(fs::path path)
        : Destination(std::move(path))
    {
    }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile(TemporaryFile&&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;
    TemporaryFile& operator=(TemporaryFile&&) = delete;
    ~TemporaryFile()
    {
        std::error_code error;
        if (!Temporary.empty())
        {
            fs::remove(Temporary, error);
        }
        if (!Directory.empty())
        {
            fs::remove(Directory, error);
        }
    }

    [[nodiscard]] std::expected<void, std::string> Write(std::string_view bytes)
    {
        std::error_code error;
        fs::create_directories(Destination.parent_path(), error);
        if (error || fs::is_symlink(Destination, error))
        {
            return Failure(Destination, "invalid output destination");
        }
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto parent = StagingParent(Destination);
        constexpr unsigned kAttempts = 16;
        for (unsigned attempt = 0; attempt < kAttempts; ++attempt)
        {
            auto candidate = parent / (".pangu-cook-" + std::to_string(stamp) + "." + std::to_string(attempt));
            if (!fs::create_directory(candidate, error))
            {
                if (error && error != std::errc::file_exists)
                {
                    return Failure(candidate, error.message());
                }
                continue;
            }
            Directory = std::move(candidate);
            // 保留最终文件名，让所在卷对尚未发布的文件执行真实名称查找。
            Temporary = Directory / Destination.filename();
#if PG_PLATFORM_WINDOWS
            // NOLINTNEXTLINE(bugprone-signed-bitwise) -- MSVC 标准库的 openmode 使用有符号位掩码。
            std::ofstream stream(Temporary, std::ios::binary | std::ios::noreplace);
            if (!stream)
            {
                return Failure(Temporary, "could not create temporary file");
            }
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            stream.close();
            const bool success = static_cast<bool>(stream);
#else
            // Apple 系统 libc++ 可能缺少 fstream::noreplace，C11 x 模式同样独占创建。
            auto* const stream = std::fopen(Temporary.c_str(), "wbx");
            if (stream == nullptr)
            {
                return Failure(Temporary, "could not create temporary file");
            }
            const auto written = std::fwrite(bytes.data(), 1, bytes.size(), stream);
            const int closed = std::fclose(stream);
            const bool success = written == bytes.size() && closed == 0;
#endif
            if (!success)
            {
                return Failure(Temporary, "could not write complete temporary file");
            }
            return {};
        }
        return Failure(Destination, "could not open a temporary file next to the output");
    }

    [[nodiscard]] bool ConflictsWith(const fs::path& other) const
    {
        std::error_code error;
        if (Destination == other || fs::equivalent(Destination, other, error))
        {
            return true;
        }
        const auto name = other.filename();
        if (!fs::equivalent(Destination.parent_path(), other.parent_path(), error) ||
            !fs::equivalent(Temporary, Directory / name, error))
        {
            return false;
        }
#if PG_PLATFORM_WINDOWS
        // NTFS 会按同目录的其他成员分配 8.3 短名，临时目录只能证明长名拼写等价。
        WIN32_FIND_DATAW entry{};
        auto* const handle = FindFirstFileW(Temporary.c_str(), &entry);
        if (handle != INVALID_HANDLE_VALUE)
        {
            FindClose(handle);
            const auto matchesName = [&name](std::span<const wchar_t> spelling)
            {
                constexpr int kIgnoreCase = 1;
                return CompareStringOrdinal(spelling.data(), -1, name.c_str(), -1, kIgnoreCase) == CSTR_EQUAL;
            };
            return matchesName(entry.cFileName) || !matchesName(entry.cAlternateFileName);
        }
#endif
        return true;
    }

    [[nodiscard]] std::expected<void, std::string> Publish()
    {
        std::error_code error;
        fs::rename(Temporary, Destination, error);
        if (error)
        {
            return Failure(Destination, error.message());
        }
        Temporary.clear();
        return {};
    }

private:
    fs::path Destination;
    fs::path Directory;
    fs::path Temporary;
};

[[nodiscard]] std::expected<fs::path, std::string> AbsoluteOutput(const fs::path& path)
{
    if (path.empty() || path.filename().empty())
    {
        return Failure(path, "expected an output file path");
    }
    std::error_code error;
    auto absolute = fs::absolute(path, error).lexically_normal();
    if (error)
    {
        return Failure(path, error.message());
    }
    return absolute;
}

} // namespace

[[nodiscard]] std::expected<std::string, std::string> ReadBoundedFile(const fs::path& path, std::size_t limit)
{
    std::error_code error;
    if (!fs::is_regular_file(path, error))
    {
        return Failure(path, "expected a regular file");
    }
    const auto size = fs::file_size(path, error);
    if (error || size > limit)
    {
        return Failure(path, "could not read file within the content size limit");
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    std::ifstream stream(path, std::ios::binary);
    if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad())
    {
        return Failure(path, "could not read complete file");
    }
    return bytes;
}

std::expected<void, std::string> PublishFile(const fs::path& output, std::string_view bytes,
                                             std::span<const fs::path> inputs)
{
    const auto path = AbsoluteOutput(output);
    if (!path)
    {
        return std::unexpected(path.error());
    }
    TemporaryFile file(*path);
    if (auto write = file.Write(bytes); !write)
    {
        return write;
    }
    if (std::ranges::any_of(inputs, [&](const fs::path& input) { return file.ConflictsWith(input); }))
    {
        return Failure(*path, "output must be distinct from the inputs");
    }
    return file.Publish();
}

std::expected<void, std::string> PublishRecipe(const RecipeOutput& request, const std::set<fs::path>& inputs,
                                               std::string_view encoded, std::span<const fs::path> registeredSources)
{
    const auto output = AbsoluteOutput(request.Output);
    const auto depfile = AbsoluteOutput(request.Depfile);
    if (!output || !depfile)
    {
        return std::unexpected(output ? depfile.error() : output.error());
    }
    const auto dependencyTarget = request.DependencyTarget.empty() ? output : AbsoluteOutput(request.DependencyTarget);
    if (!dependencyTarget)
    {
        return std::unexpected(dependencyTarget.error());
    }
    const auto& registration = request.ManifestDependency.empty() ? request.Manifest : request.ManifestDependency;
    const auto dependencies = BuildDepfile(*dependencyTarget, registration, inputs, request.PublishedRecipe);
    if (!dependencies)
    {
        return std::unexpected(dependencies.error());
    }
    TemporaryFile recipe(*output);
    TemporaryFile dependencyFile(*depfile);
    if (auto write = recipe.Write(encoded); !write)
    {
        return write;
    }
    if (auto write = dependencyFile.Write(*dependencies); !write)
    {
        return write;
    }
    const auto matchesOutput = [&](const fs::path& input)
    { return recipe.ConflictsWith(input) || dependencyFile.ConflictsWith(input); };
    if (dependencyFile.ConflictsWith(*output) || matchesOutput(request.Manifest) || matchesOutput(registration) ||
        std::ranges::any_of(inputs, matchesOutput) || std::ranges::any_of(registeredSources, matchesOutput))
    {
        return std::unexpected("Recipe and depfile must be distinct from each other and the Cook inputs");
    }
    // 先发布已准备好的依赖，Recipe 替换是本次 Cook 成功的最后一步。
    if (auto published = dependencyFile.Publish(); !published)
    {
        return published;
    }
    // 首次发布长名后，目标目录才决定其真实短名。按此时的文件身份阻止覆盖。
    std::error_code error;
    if (fs::exists(*output, error) && fs::equivalent(*output, *depfile, error))
    {
        return std::unexpected("Recipe and published depfile must be distinct");
    }
    if (error)
    {
        return Failure(*output, error.message());
    }
    return recipe.Publish();
}

} // namespace pg::build::cook
