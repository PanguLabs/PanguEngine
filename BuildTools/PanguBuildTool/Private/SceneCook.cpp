#include "SceneCook.h"

#include "PathEncoding.h"
#include "PrefabComposition.h"
#include "ProjectManifest.h"
#include "SceneDocumentCodec.h"
#include "SceneIssueFormat.h"
#include "SceneRecipeCodec.h"

#include <PanguPlatform.h>
#include <SceneBuiltinSchema.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <chrono>
#include <cstddef>
#if !PG_PLATFORM_WINDOWS
#include <cstdio>
#endif
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using plugin::PathToUtf8;
using namespace pg::scene;

[[nodiscard]] std::unexpected<std::string> Failure(const fs::path& path, std::string_view reason)
{
    return std::unexpected(PathToUtf8(path, true) + ": " + std::string(reason));
}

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

class SceneFiles final : public ContentSource
{
public:
    SceneFiles(fs::path root, const std::vector<project::SceneAssetEntry>& entries)
        : Root(std::move(root))
    {
        for (const auto& entry : entries)
        {
            Entries.emplace(entry.Id, &entry);
        }
    }

    [[nodiscard]] fs::path Path(std::string_view key) const { return Root / std::u8string(key.begin(), key.end()); }

    [[nodiscard]] std::string_view Key(AssetId id) const
    {
        const auto found = Entries.find(id);
        return found == Entries.end() ? std::string_view{} : std::string_view{found->second->Key};
    }

    std::expected<SceneDocument, ContentIssue> Read(AssetId id) override
    {
        ContentIssue issue{};
        issue.SourceAsset = id;
        const auto found = Entries.find(id);
        if (found == Entries.end())
        {
            issue.Reason = ContentIssueReason::kMissingAsset;
            return std::unexpected(std::move(issue));
        }
        const auto& entry = *found->second;
        auto bytes = ReadInput(Path(entry.Key));
        if (!bytes)
        {
            issue.Reason = ContentIssueReason::kMissingAsset;
            issue.Path = std::move(bytes).error();
            return std::unexpected(std::move(issue));
        }
        auto document = scene::detail::DecodeSceneDocument(*bytes);
        if (document && document->Kind != entry.Kind)
        {
            issue.Reason = ContentIssueReason::kInvalidKind;
            issue.Document = id;
            issue.Path = "/kind";
            return std::unexpected(std::move(issue));
        }
        return document;
    }

    [[nodiscard]] std::expected<std::string, std::string> ReadInput(const fs::path& path)
    {
        std::error_code error;
        const auto contentRoot = fs::canonical(Root, error);
        if (error)
        {
            return Failure(Root, "could not resolve Assets");
        }
        const auto physical = fs::canonical(path, error);
        const auto relative = physical.lexically_relative(contentRoot);
        if (error || relative.empty() || relative == "." || *relative.begin() == "..")
        {
            return Failure(path, "could not resolve input inside Assets");
        }
        auto bytes = ReadBoundedFile(physical, kMaxSceneSourceBytes);
        if (bytes)
        {
            // 保留逻辑路径，并记录链接实际读取的目标。
            Dependencies.insert(path);
            Dependencies.insert(physical);
        }
        return bytes;
    }

    [[nodiscard]] const std::set<fs::path>& Inputs() const noexcept { return Dependencies; }

private:
    fs::path Root;
    std::map<AssetId, const project::SceneAssetEntry*> Entries;
    std::set<fs::path> Dependencies;
};

[[nodiscard]] std::string DescribeIssue(const ContentIssue& issue, const SceneFiles& files)
{
    return scene::detail::FormatIssue(issue, files.Key(issue.Document), files.Key(issue.SourceAsset));
}

[[nodiscard]] std::expected<FieldSchema, std::string> ReadSchema(SceneFiles& files,
                                                                 const std::optional<std::string>& key)
{
    if (!key)
    {
        return BuiltinSceneSchema();
    }
    const auto path = files.Path(*key);
    const auto bytes = files.ReadInput(path);
    if (!bytes)
    {
        return std::unexpected(bytes.error());
    }
    auto schema = scene::detail::DecodeSceneSchema(*bytes);
    if (!schema)
    {
        return Failure(path, DescribeIssue(schema.error(), files));
    }
    return std::move(*schema);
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

class TemporarySceneFile final
{
public:
    explicit TemporarySceneFile(fs::path path)
        : Destination(std::move(path))
    {
    }
    TemporarySceneFile(const TemporarySceneFile&) = delete;
    TemporarySceneFile(TemporarySceneFile&&) = delete;
    TemporarySceneFile& operator=(const TemporarySceneFile&) = delete;
    TemporarySceneFile& operator=(TemporarySceneFile&&) = delete;
    ~TemporarySceneFile()
    {
        if (!Temporary.empty())
        {
            std::error_code error;
            fs::remove(Temporary, error);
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
        constexpr unsigned kAttempts = 16;
        for (unsigned attempt = 0; attempt < kAttempts; ++attempt)
        {
            auto candidate = Destination;
            candidate += "." + std::to_string(stamp) + "." + std::to_string(attempt) + ".tmp";
#if PG_PLATFORM_WINDOWS
            // NOLINTNEXTLINE(bugprone-signed-bitwise) -- MSVC 标准库的 openmode 使用有符号位掩码。
            std::ofstream stream(candidate, std::ios::binary | std::ios::noreplace);
            if (!stream)
            {
                continue;
            }
            Temporary = std::move(candidate);
            stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            stream.close();
            const bool success = static_cast<bool>(stream);
#else
            // Apple 系统 libc++ 可能缺少 fstream::noreplace，C11 x 模式同样独占创建。
            auto* const stream = std::fopen(candidate.c_str(), "wbx");
            if (stream == nullptr)
            {
                continue;
            }
            Temporary = std::move(candidate);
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

[[nodiscard]] bool SameFile(const fs::path& left, const fs::path& right)
{
    std::error_code error;
    return left == right || fs::equivalent(left, right, error);
}
} // namespace

std::expected<void, std::string> CookScene(const SceneCookRequest& request)
{
    const auto manifest = project::ReadSceneAssetManifest(request.Project);
    if (!manifest)
    {
        return std::unexpected(manifest.error());
    }
    const auto main = std::ranges::find(manifest->Assets, request.Scene, &project::SceneAssetEntry::Key);
    if (main == manifest->Assets.end() || main->Kind != DocumentKind::kScene)
    {
        return Failure(manifest->Path, "scene must be declared in assets.scenes: " + request.Scene);
    }
    SceneFiles files(manifest->Path.parent_path() / "Assets", manifest->Assets);
    const auto schema = ReadSchema(files, manifest->Schema);
    if (!schema)
    {
        return std::unexpected(schema.error());
    }
    const auto composed = scene::detail::ComposePrefab(main->Id, files, *schema);
    if (!composed.Issues.empty())
    {
        std::string diagnostics;
        for (const auto& issue : composed.Issues)
        {
            if (!diagnostics.empty())
            {
                diagnostics += '\n';
            }
            diagnostics += DescribeIssue(issue, files);
        }
        return std::unexpected(std::move(diagnostics));
    }
    const auto encoded = scene::detail::EncodeSceneRecipe(composed.Recipe);
    if (!encoded)
    {
        return Failure(files.Path(main->Key), DescribeIssue(encoded.error(), files));
    }
    const auto output = AbsoluteOutput(request.Output);
    const auto depfile = AbsoluteOutput(request.Depfile);
    if (!output || !depfile)
    {
        return std::unexpected(output ? depfile.error() : output.error());
    }
    const auto matchesOutput = [&](const fs::path& input)
    { return SameFile(input, *output) || SameFile(input, *depfile); };
    if (SameFile(*output, *depfile) || matchesOutput(manifest->Path) ||
        std::ranges::any_of(files.Inputs(), matchesOutput))
    {
        return std::unexpected("Recipe and depfile must be distinct from each other and the scene inputs");
    }
    const auto dependencyTarget = request.DependencyTarget.empty() ? output : AbsoluteOutput(request.DependencyTarget);
    if (!dependencyTarget)
    {
        return std::unexpected(dependencyTarget.error());
    }
    const auto dependencies = BuildDepfile(*dependencyTarget, manifest->Path, files.Inputs(), request.PublishedRecipe);
    if (!dependencies)
    {
        return std::unexpected(dependencies.error());
    }
    TemporarySceneFile recipe(*output);
    TemporarySceneFile dependencyFile(*depfile);
    if (auto write = recipe.Write(*encoded); !write)
    {
        return write;
    }
    if (auto write = dependencyFile.Write(*dependencies); !write)
    {
        return write;
    }
    // 先发布已准备好的依赖，Recipe 替换是本次 Cook 成功的最后一步。
    if (auto published = dependencyFile.Publish(); !published)
    {
        return published;
    }
    return recipe.Publish();
}

bool HasValidSceneRecipe(const fs::path& candidate)
{
    const auto bytes = ReadBoundedFile(candidate, kMaxSceneRecipeBytes);
    return bytes && scene::detail::DecodeSceneRecipe(*bytes).has_value();
}
} // namespace pg::build
