#include "ProjectManifest.h"
#include "AssetCaseFolding.h"
#include "AssetUnicodeNormalization.h"
#include "PathEncoding.h"
#include "PluginJson.h"
#include "PluginManifest.h"
#include "SceneContentIdentity.h"

// toml++ 通过公开的聚合头提供解析接口，include-cleaner 无法识别该边界。
#include <toml++/toml.h> // IWYU pragma: keep

#include <PortableAssetPath.h>
#include <SceneContentTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pg::build::project
{
namespace
{
namespace fs = std::filesystem;
using asset::detail::FoldName;
using asset::detail::IsPortableAssetComponent;
using asset::detail::IsReservedDeviceName;
using asset::detail::IsValidUtf8;
using plugin::AppendQuoted;
using plugin::PathToUtf8;

struct PluginRequest
{
    std::string Id;
    std::vector<std::string> Modules;
};

struct ProjectManifest
{
    fs::path Path;
    std::string Name;
    std::string Game;
    std::optional<std::string> Editor;
    std::vector<PluginRequest> GamePlugins;
    std::vector<PluginRequest> EditorPlugins;
    std::vector<std::string> Meshes;
    std::vector<std::string> BaseColorTextures;
    std::vector<SceneAssetEntry> SceneAssets;
    std::optional<std::string> SceneSchema;
};

[[nodiscard]] std::unexpected<std::string> Failure(const fs::path& path, std::string_view reason)
{
    return std::unexpected(PathToUtf8(path, true) + ": " + std::string(reason));
}

[[nodiscard]] bool IsSafeName(std::string_view value)
{
    return !value.empty() &&
           value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") ==
               std::string_view::npos &&
           !IsReservedDeviceName(value);
}

[[nodiscard]] bool IsModuleNamespace(std::string_view value)
{
    // Module Query 使用清单名作为 C++23 命名空间，项目显示名不受此约束。
    constexpr auto kKeywords = std::to_array<std::string_view>({
        "alignas",     "alignof",   "and",        "and_eq",    "asm",      "auto",         "bitand",
        "bitor",       "bool",      "break",      "case",      "catch",    "char",         "char8_t",
        "char16_t",    "char32_t",  "class",      "compl",     "concept",  "const",        "consteval",
        "constexpr",   "constinit", "const_cast", "continue",  "co_await", "co_return",    "co_yield",
        "decltype",    "default",   "delete",     "do",        "double",   "dynamic_cast", "else",
        "enum",        "explicit",  "export",     "extern",    "false",    "float",        "for",
        "friend",      "goto",      "if",         "inline",    "int",      "long",         "mutable",
        "namespace",   "new",       "noexcept",   "not",       "not_eq",   "nullptr",      "operator",
        "or",          "or_eq",     "private",    "protected", "public",   "register",     "reinterpret_cast",
        "requires",    "return",    "short",      "signed",    "sizeof",   "static",       "static_assert",
        "static_cast", "struct",    "switch",     "template",  "this",     "thread_local", "throw",
        "true",        "try",       "typedef",    "typeid",    "typename", "union",        "unsigned",
        "using",       "virtual",   "void",       "volatile",  "wchar_t",  "while",        "xor",
        "xor_eq",
    });
    const bool startsWithDigit = value.find_first_of("0123456789") == 0;
    const bool reservedPrefix = value.starts_with('_') && value.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == 1;
    return IsSafeName(value) && !startsWithDigit && !reservedPrefix && !value.contains('-') && !value.contains("__") &&
           !std::ranges::contains(kKeywords, value);
}

// NOLINTNEXTLINE(misc-include-cleaner)
[[nodiscard]] auto Field(const toml::table* table, std::string_view key)
{
    // NOLINTNEXTLINE(misc-include-cleaner)
    return toml::node_view{table == nullptr ? nullptr : table->get(key)};
}

[[nodiscard]] std::expected<std::vector<PluginRequest>, std::string>
ParsePluginRequests(toml::node_view<const toml::node> node, // NOLINT(misc-include-cleaner)
                    std::string_view field, const fs::path& path)
{
    std::vector<PluginRequest> requests;
    if (!node)
    {
        return requests;
    }
    const auto* entries = node.as_array();
    if (entries == nullptr)
    {
        return Failure(path, std::string(field) + " must be an array");
    }
    for (const auto& entry : *entries)
    {
        const auto* request = entry.as_table();
        auto id = Field(request, "id").value<std::string>();
        const auto* modules = Field(request, "modules").as_array();
        if (!id || !plugin::IsValidPluginId(*id) || modules == nullptr)
        {
            return Failure(path, std::string(field) + " requires a plugin id and a modules array");
        }
        PluginRequest parsed{.Id = *std::move(id), .Modules = {}};
        for (const auto& module : *modules)
        {
            auto name = module.value<std::string>();
            if (!name || !IsSafeName(*name))
            {
                return Failure(path, std::string(field) + " modules must contain safe module names");
            }
            parsed.Modules.push_back(*std::move(name));
        }
        requests.push_back(std::move(parsed));
    }
    return requests;
}

[[nodiscard]] unsigned int CombiningClass(char32_t codepoint)
{
    const auto range = std::ranges::lower_bound(kAssetCombiningClasses, codepoint, {}, &AssetCombiningClass::Last);
    return range != kAssetCombiningClasses.end() && range->First <= codepoint ? range->Class : 0;
}

void AppendCanonicalCharacter(std::u32string& output, char32_t codepoint)
{
    const auto combiningClass = CombiningClass(codepoint);
    auto position = output.end();
    while (combiningClass != 0 && position != output.begin() && CombiningClass(*(position - 1)) > combiningClass)
    {
        --position;
    }
    output.insert(position, codepoint);
}

void AppendDecomposed(std::u32string& output, char32_t codepoint)
{
    constexpr char32_t kHangulBase = 0xAC00;
    constexpr char32_t kLeadingBase = 0x1100;
    constexpr char32_t kVowelBase = 0x1161;
    constexpr char32_t kTrailingBase = 0x11A7;
    constexpr char32_t kVowelCount = 21;
    constexpr char32_t kTrailingCount = 28;
    constexpr char32_t kLeadingStride = kVowelCount * kTrailingCount;
    constexpr char32_t kSyllableCount = 19 * kLeadingStride;
    if (codepoint >= kHangulBase && codepoint < kHangulBase + kSyllableCount)
    {
        const auto index = codepoint - kHangulBase;
        output.push_back(kLeadingBase + (index / kLeadingStride));
        output.push_back(kVowelBase + ((index / kTrailingCount) % kVowelCount));
        if (const auto trailing = index % kTrailingCount; trailing != 0)
        {
            output.push_back(kTrailingBase + trailing);
        }
        return;
    }
    const auto mapping = std::ranges::lower_bound(kAssetDecompositions, codepoint, {}, &AssetDecomposition::Codepoint);
    if (mapping != kAssetDecompositions.end() && mapping->Codepoint == codepoint)
    {
        for (const auto character : mapping->Mapping)
        {
            AppendCanonicalCharacter(output, character);
        }
        return;
    }
    AppendCanonicalCharacter(output, codepoint);
}

[[nodiscard]] std::u32string DecomposeAssetName(std::u32string_view name)
{
    std::u32string decomposed;
    decomposed.reserve(name.size());
    for (const auto codepoint : name)
    {
        AppendDecomposed(decomposed, codepoint);
    }
    return decomposed;
}

[[nodiscard]] std::u32string FoldAssetCase(std::u32string key)
{
    for (auto& codepoint : key)
    {
        const auto range = std::ranges::lower_bound(kAssetCaseFoldRanges, codepoint, {}, &AssetCaseFoldRange::Last);
        if (range != kAssetCaseFoldRanges.end() && range->First <= codepoint &&
            (codepoint - range->First) % range->Stride == 0)
        {
            codepoint = static_cast<char32_t>(static_cast<std::int32_t>(codepoint) + range->Delta);
        }
    }
    return key;
}

[[nodiscard]] std::u32string FoldAssetOutput(const fs::path& output)
{
    // 部署键需要兼顾大小写和规范等价，JSON 仍保留原始拼写。
    return DecomposeAssetName(FoldAssetCase(DecomposeAssetName(output.generic_u32string())));
}

struct DosName
{
    std::u32string_view Stem;
    std::u32string_view Extension;
};

[[nodiscard]] DosName SplitDosName(std::u32string_view component)
{
    const auto leading = component.find_first_not_of(U'.');
    const auto dot = component.find_last_of(U'.');
    if (dot == std::u32string_view::npos || dot < leading)
    {
        return {.Stem = component, .Extension = {}};
    }
    return {.Stem = component.substr(0, dot), .Extension = component.substr(dot + 1)};
}

[[nodiscard]] bool IsDosDigit(char32_t codepoint) { return codepoint >= U'0' && codepoint <= U'9'; }

[[nodiscard]] std::u32string DosNamePart(std::u32string_view component)
{
    std::u32string result;
    for (const auto codepoint : component)
    {
        if (codepoint != U' ' && codepoint != U'.')
        {
            result.push_back(std::u32string_view(U":;,+=[]").contains(codepoint) ? U'_' : codepoint);
        }
    }
    return result;
}

[[nodiscard]] bool CouldBeShortAlias(std::u32string_view name, std::u32string_view sibling)
{
    constexpr std::size_t kStemLength = 8;
    constexpr std::size_t kExtensionLength = 3;
    constexpr std::size_t kHashLength = 4;
    constexpr std::size_t kHashPrefixLength = 2;
    const auto alias = SplitDosName(name);
    const auto tilde = alias.Stem.find_last_of(U'~');
    if (alias.Stem.size() > kStemLength || alias.Extension.size() > kExtensionLength ||
        tilde == std::u32string_view::npos || tilde == 0)
    {
        return false;
    }
    const auto ordinal = alias.Stem.substr(tilde + 1);
    if (ordinal.empty() || ordinal.front() == U'0' || !std::ranges::all_of(ordinal, IsDosDigit))
    {
        return false;
    }
    const auto longName = SplitDosName(sibling);
    const auto stem = DosNamePart(longName.Stem);
    const auto extension = DosNamePart(longName.Extension);
    if ((longName.Stem == stem && longName.Extension == extension && stem.size() <= kStemLength &&
         extension.size() <= kExtensionLength) ||
        alias.Extension != std::u32string_view(extension).substr(0, kExtensionLength))
    {
        return false;
    }
    // 未知部署卷的短名分配顺序时，检查普通前缀与碰撞后带校验值的前缀。
    const auto prefix = alias.Stem.substr(0, tilde);
    if (prefix == std::u32string_view(stem).substr(0, kStemLength - 1 - ordinal.size()))
    {
        return true;
    }
    const auto hashedPrefix = std::u32string_view(stem).substr(0, kHashPrefixLength);
    return prefix.starts_with(hashedPrefix) && prefix.size() == hashedPrefix.size() + kHashLength &&
           std::ranges::all_of(prefix.substr(hashedPrefix.size()), [](char32_t codepoint)
                               { return IsDosDigit(codepoint) || (codepoint >= U'a' && codepoint <= U'f'); });
}

struct AssetOutputs
{
    std::set<std::u32string> Files;
    std::set<std::u32string> Directories;
    std::map<std::u32string, std::set<std::u32string>> Children;

    [[nodiscard]] bool Add(const fs::path& output)
    {
        const auto key = FoldAssetOutput(output);
        if (Files.contains(key) || Directories.contains(key))
        {
            return false;
        }
        for (auto parent = output.parent_path(); !parent.empty(); parent = parent.parent_path())
        {
            if (Files.contains(FoldAssetOutput(parent)))
            {
                return false;
            }
        }
        for (auto path = output; !path.empty(); path = path.parent_path())
        {
            // 保留短名候选的原始字符边界，规范分解可能把单个 OEM 字符拆成多个码点。
            auto component = FoldAssetCase(path.filename().generic_u32string());
            auto& siblings = Children[FoldAssetOutput(path.parent_path())];
            if (!siblings.contains(component) &&
                std::ranges::any_of(
                    siblings, [&component](const auto& sibling)
                    { return CouldBeShortAlias(component, sibling) || CouldBeShortAlias(sibling, component); }))
            {
                return false;
            }
            siblings.insert(std::move(component));
        }
        Files.insert(key);
        for (auto parent = output.parent_path(); !parent.empty(); parent = parent.parent_path())
        {
            Directories.insert(FoldAssetOutput(parent));
        }
        return true;
    }
};

[[nodiscard]] std::unexpected<std::string> AssetFailure(const fs::path& manifest, std::string_view field,
                                                        const toml::node& input, std::string_view reason)
{
    std::ostringstream value;
    value << toml::toml_formatter{input};
    return Failure(manifest, std::string(field) + ": " + value.str() + " " + std::string(reason));
}

struct AssetField
{
    std::string_view Name;
    std::string_view InputExtension;
    std::string_view OutputExtension;
};

[[nodiscard]] std::expected<fs::path, std::string> ParseAssetKey(const toml::node& entry, AssetField field,
                                                                 const fs::path& manifest)
{
    const auto input = entry.value<std::string>();
    if (!input)
    {
        return AssetFailure(manifest, field.Name, entry, "must be a string");
    }
    auto key = asset::NormalizeAssetPath(*input, field.InputExtension);
    if (key)
    {
        return std::move(*key);
    }
    switch (key.error())
    {
    case asset::AssetPathError::kCMakeList:
        return Failure(manifest, std::string(field.Name) + ": " + *input +
                                     " cannot be an independent CMake build output: semicolons and unequal "
                                     "square bracket counts in path components cannot round-trip in file lists");
    case asset::AssetPathError::kExtension:
        return Failure(manifest, std::string(field.Name) + ": " + *input + " must have extension " +
                                     std::string(field.InputExtension));
    case asset::AssetPathError::kNotPortable:
        break;
    }
    return Failure(manifest, std::string(field.Name) + ": " + *input + " must be a portable path relative to Assets");
}

[[nodiscard]] std::expected<void, std::string> CheckAssetSource(const fs::path& key, const fs::path& manifest,
                                                                AssetField field, const toml::node& entry,
                                                                bool requireFile)
{
    const auto assetRoot = manifest.parent_path() / "Assets";
    std::error_code error;
    const auto canonicalRoot = fs::weakly_canonical(assetRoot, error);
    if (error)
    {
        return AssetFailure(manifest, field.Name, entry, error.message());
    }
    if (!requireFile)
    {
        const auto projectRoot = fs::canonical(manifest.parent_path(), error);
        const auto contentRoot = canonicalRoot.lexically_relative(projectRoot);
        if (error || contentRoot.empty() || contentRoot == "." || *contentRoot.begin() == "..")
        {
            return AssetFailure(manifest, field.Name, entry, "Assets must resolve inside the project root");
        }
    }
    const auto canonicalPath = fs::weakly_canonical(assetRoot / key, error);
    if (error)
    {
        return AssetFailure(manifest, field.Name, entry, error.message());
    }
    const auto containedPath = canonicalPath.lexically_relative(canonicalRoot);
    if (containedPath.empty() || containedPath == "." || *containedPath.begin() == "..")
    {
        return AssetFailure(manifest, field.Name, entry, "must resolve inside Assets");
    }
    if (requireFile && !fs::is_regular_file(canonicalPath, error))
    {
        return AssetFailure(manifest, field.Name, entry, "must resolve to a regular file");
    }
    return {};
}

[[nodiscard]] std::expected<void, std::string> ClaimAssetPath(const fs::path& path, const fs::path& manifest,
                                                              AssetField field, const toml::node& entry,
                                                              AssetOutputs& outputs,
                                                              AssetDirectorySpellings& directories)
{
    if (const auto checked = directories.AddParents(path); !checked)
    {
        return Failure(manifest, std::string(field.Name) + ": " + entry.value<std::string>().value_or(std::string{}) +
                                     " " + checked.error());
    }
    if (!std::ranges::all_of(path, IsPortableAssetComponent) || !outputs.Add(path))
    {
        return Failure(manifest, std::string(field.Name) + ": " + entry.value<std::string>().value_or(std::string{}) +
                                     " produces an invalid or conflicting output path");
    }
    return {};
}

[[nodiscard]] std::expected<std::vector<std::string>, std::string>
ParseAssetPaths(toml::node_view<const toml::node> node, AssetField field, const fs::path& manifest,
                AssetOutputs& outputs)
{
    std::vector<std::string> assets;
    if (!node)
    {
        return assets;
    }
    const auto* array = node.as_array();
    if (array == nullptr)
    {
        return AssetFailure(manifest, field.Name, *node.node(), "must be an array of strings");
    }
    // 一个挂载根内的每级目录都要能在大小写敏感和不敏感的目标卷保留同一拼写。
    AssetDirectorySpellings directories;
    assets.reserve(array->size());
    for (const auto& entry : *array)
    {
        const auto key = ParseAssetKey(entry, field, manifest);
        if (!key)
        {
            return std::unexpected(key.error());
        }
        auto output = *key;
        output.replace_extension(field.OutputExtension);
        if (const auto claimed = ClaimAssetPath(output, manifest, field, entry, outputs, directories); !claimed)
        {
            return std::unexpected(claimed.error());
        }
        if (const auto source = CheckAssetSource(*key, manifest, field, entry, true); !source)
        {
            return std::unexpected(source.error());
        }
        assets.push_back(PathToUtf8(*key, true));
    }
    return assets;
}

struct SceneAssetClaims
{
    std::set<scene::AssetId> Ids;
    AssetOutputs Sources;
    AssetOutputs Outputs;
    AssetDirectorySpellings SourceDirectories;
    AssetDirectorySpellings OutputDirectories;
};

[[nodiscard]] std::expected<std::string, std::string>
ReadSceneAssetKey(const toml::node& path, AssetField field, const fs::path& manifest, SceneAssetClaims& claims)
{
    const auto key = ParseAssetKey(path, field, manifest);
    if (!key)
    {
        return std::unexpected(key.error());
    }
    if (auto claimed = ClaimAssetPath(*key, manifest, field, path, claims.Sources, claims.SourceDirectories); !claimed)
    {
        return std::unexpected(std::move(claimed).error());
    }
    // 清单阶段验证路径归属。Cook 只打开请求根和组合实际读取的依赖。
    if (auto source = CheckAssetSource(*key, manifest, field, path, false); !source)
    {
        return std::unexpected(std::move(source).error());
    }
    return PathToUtf8(*key, true);
}

[[nodiscard]] std::expected<void, std::string> ParseSceneAssets(toml::node_view<const toml::node> node,
                                                                scene::DocumentKind kind, const fs::path& manifest,
                                                                SceneAssetClaims& claims,
                                                                std::vector<SceneAssetEntry>& assets)
{
    if (!node)
    {
        return {};
    }
    const bool isScene = kind == scene::DocumentKind::kScene;
    const AssetField field{
        .Name = isScene ? "assets.scenes" : "assets.prefabs",
        .InputExtension = isScene ? ".scene.json" : ".prefab.json",
        .OutputExtension = ".recipe",
    };
    const auto* array = node.as_array();
    if (array == nullptr)
    {
        return AssetFailure(manifest, field.Name, *node.node(), "must be an array of {id, path} tables");
    }
    for (const auto& entry : *array)
    {
        const auto* table = entry.as_table();
        const auto idText = Field(table, "id").value<std::string>();
        const auto path = Field(table, "path");
        scene::AssetId id;
        if (table == nullptr || table->size() != 2 || !idText || !scene::detail::ParseSceneId(*idText, id) ||
            !claims.Ids.insert(id).second || !path)
        {
            return AssetFailure(manifest, field.Name, entry, "must declare a unique nonzero 32-digit hex id and path");
        }
        auto key = ReadSceneAssetKey(*path.node(), field, manifest, claims);
        if (!key)
        {
            return std::unexpected(std::move(key).error());
        }
        std::string member;
        if (isScene)
        {
            const auto relative = key->starts_with("Scenes/") ? *key : "Scenes/" + *key;
            auto output = fs::path{std::u8string(relative.begin(), relative.end())};
            output.replace_extension(field.OutputExtension);
            if (auto claimed =
                    ClaimAssetPath(output, manifest, field, *path.node(), claims.Outputs, claims.OutputDirectories);
                !claimed)
            {
                return std::unexpected(std::move(claimed).error());
            }
            member = PathToUtf8(output, true);
        }
        assets.push_back({.Id = id, .Kind = kind, .Key = *std::move(key), .Member = std::move(member)});
    }
    return {};
}

[[nodiscard]] std::expected<ProjectManifest, std::string> ParseManifest(const fs::path& path)
{
    // POSIX 路径可含任意非空字节，必须先验证写入 JSON 的根路径。
    if (!IsValidUtf8(PathToUtf8(path, true)))
    {
        return Failure(path, "Project manifest path is not valid UTF-8");
    }
    std::error_code error;
    if (!fs::is_regular_file(path, error))
    {
        return Failure(path, error ? error.message() : "Project manifest must be a regular file");
    }
    // NOLINTNEXTLINE(misc-include-cleaner)
    const auto parsed = toml::parse_file(path.u8string());
    if (!parsed)
    {
        return Failure(path, parsed.error().description());
    }
    const auto& root = parsed.table();
    const auto project = Field(&root, "project");
    auto name = Field(project.as_table(), "name").value<std::string>();
    if (!name || !IsSafeName(*name))
    {
        return Failure(path, "[project].name must be a safe build name and path component");
    }
    const auto modules = Field(&root, "modules");
    auto game = Field(modules.as_table(), "game").value<std::string>();
    if (!game || !IsModuleNamespace(*game))
    {
        return Failure(path, "[modules].game must be a safe path component and non-reserved C++ namespace identifier");
    }
    const auto editorNode = Field(modules.as_table(), "editor");
    auto editor = editorNode.value<std::string>();
    if (editorNode && (!editor || !IsModuleNamespace(*editor)))
    {
        return Failure(path,
                       "[modules].editor must be a safe path component and non-reserved C++ namespace identifier");
    }
    for (const auto* module : {&*game, editor ? &*editor : nullptr})
    {
        if (module == nullptr)
        {
            continue;
        }
        const auto moduleDir = path.parent_path() / "Source" / *module;
        if (!fs::is_directory(moduleDir, error))
        {
            return Failure(path, "Missing module directory " + PathToUtf8(moduleDir, true) +
                                     (error ? ": " + error.message() : ""));
        }
    }
    const auto plugins = Field(&root, "plugins");
    if (plugins && !plugins.is_table())
    {
        return Failure(path, "[plugins] must be a table");
    }
    auto gamePlugins = ParsePluginRequests(Field(plugins.as_table(), "game"), "plugins.game", path);
    if (!gamePlugins)
    {
        return std::unexpected(std::move(gamePlugins).error());
    }
    auto editorPlugins = ParsePluginRequests(Field(plugins.as_table(), "editor"), "plugins.editor", path);
    if (!editorPlugins)
    {
        return std::unexpected(std::move(editorPlugins).error());
    }
    const auto assets = Field(&root, "assets");
    if (assets && !assets.is_table())
    {
        return AssetFailure(path, "assets", *assets.node(), "must be a table");
    }
    AssetOutputs outputs;
    constexpr AssetField kMesh{.Name = "assets.meshes", .InputExtension = ".gltf", .OutputExtension = ".bin"};
    auto meshes = ParseAssetPaths(Field(assets.as_table(), "meshes"), kMesh, path, outputs);
    if (!meshes)
    {
        return std::unexpected(std::move(meshes).error());
    }
    constexpr AssetField kTexture{
        .Name = "assets.baseColorTextures",
        .InputExtension = ".png",
        .OutputExtension = ".tex",
    };
    auto textures = ParseAssetPaths(Field(assets.as_table(), "baseColorTextures"), kTexture, path, outputs);
    if (!textures)
    {
        return std::unexpected(std::move(textures).error());
    }
    SceneAssetClaims sceneClaims;
    std::vector<SceneAssetEntry> sceneAssets;
    for (const auto& [key, kind] :
         {std::pair{"scenes", scene::DocumentKind::kScene}, std::pair{"prefabs", scene::DocumentKind::kPrefab}})
    {
        if (auto read = ParseSceneAssets(Field(assets.as_table(), key), kind, path, sceneClaims, sceneAssets); !read)
        {
            return std::unexpected(std::move(read).error());
        }
    }
    std::optional<std::string> sceneSchema;
    if (const auto schema = Field(assets.as_table(), "sceneSchema"))
    {
        const AssetField field{.Name = "assets.sceneSchema", .InputExtension = ".json", .OutputExtension = {}};
        auto key = ReadSceneAssetKey(*schema.node(), field, path, sceneClaims);
        if (!key)
        {
            return std::unexpected(std::move(key).error());
        }
        sceneSchema = *std::move(key);
    }
    return ProjectManifest{
        .Path = path,
        .Name = *std::move(name),
        .Game = *std::move(game),
        .Editor = std::move(editor),
        .GamePlugins = *std::move(gamePlugins),
        .EditorPlugins = *std::move(editorPlugins),
        .Meshes = *std::move(meshes),
        .BaseColorTextures = *std::move(textures),
        .SceneAssets = std::move(sceneAssets),
        .SceneSchema = std::move(sceneSchema),
    };
}

[[nodiscard]] std::expected<std::vector<fs::path>, std::string> FindManifestPaths(const fs::path& engineRoot)
{
    std::error_code error;
    const auto engine = fs::absolute(engineRoot, error).lexically_normal();
    if (error || !fs::is_directory(engine, error))
    {
        return Failure(engineRoot, error ? error.message() : "Engine root must be a directory");
    }
    const auto projects = engine / "Projects";
    if (!fs::exists(projects, error))
    {
        if (error)
        {
            return Failure(projects, error.message());
        }
        return std::vector<fs::path>{};
    }
    std::vector<fs::path> paths;
    const fs::directory_iterator end;
    for (auto child = fs::directory_iterator(projects, error); !error && child != end; child.increment(error))
    {
        if (!child->is_directory(error))
        {
            continue;
        }
        const auto path = child->path() / "Project.toml";
        if (fs::exists(path, error))
        {
            paths.push_back(path);
        }
        if (error)
        {
            return Failure(path, error.message());
        }
    }
    if (error)
    {
        return Failure(projects, error.message());
    }
    std::ranges::sort(paths);
    return paths;
}

[[nodiscard]] std::expected<void, std::string> CheckDuplicates(std::span<const ProjectManifest> projects)
{
    std::map<std::string, fs::path> names;
    std::map<std::string, fs::path> modules;
    for (const auto& project : projects)
    {
        const auto [previous, inserted] = names.try_emplace(FoldName(project.Name), project.Path);
        if (!inserted)
        {
            return Failure(project.Path, "Duplicate project name " + project.Name + " also declared in " +
                                             PathToUtf8(previous->second, true));
        }
        for (const auto* module : {&project.Game, project.Editor ? &*project.Editor : nullptr})
        {
            if (module == nullptr)
            {
                continue;
            }
            const auto [owner, added] = modules.try_emplace(FoldName(*module), project.Path);
            if (!added)
            {
                return Failure(project.Path, "Duplicate module name " + *module + " also declared in " +
                                                 PathToUtf8(owner->second, true));
            }
        }
    }
    return {};
}

void AppendStrings(std::string& output, std::span<const std::string> values)
{
    output += '[';
    for (const auto& value : values)
    {
        if (output.back() != '[')
        {
            output += ',';
        }
        AppendQuoted(output, value);
    }
    output += ']';
}

void AppendRequests(std::string& output, std::span<const PluginRequest> requests)
{
    output += '[';
    for (const auto& request : requests)
    {
        if (output.back() != '[')
        {
            output += ',';
        }
        output += R"({"id":)";
        AppendQuoted(output, request.Id);
        output += R"(,"modules":)";
        AppendStrings(output, request.Modules);
        output += '}';
    }
    output += ']';
}

void AppendSceneAssets(std::string& output, std::span<const SceneAssetEntry> assets, scene::DocumentKind kind)
{
    output += '[';
    for (const auto& asset : assets)
    {
        if (asset.Kind != kind)
        {
            continue;
        }
        if (output.back() != '[')
        {
            output += ',';
        }
        output += R"({"id":)";
        AppendQuoted(output, scene::detail::WriteId(asset.Id));
        output += R"(,"path":)";
        AppendQuoted(output, asset.Key);
        if (!asset.Member.empty())
        {
            output += R"(,"member":)";
            AppendQuoted(output, asset.Member);
        }
        output += '}';
    }
    output += ']';
}

[[nodiscard]] std::string ToJson(std::span<const ProjectManifest> projects)
{
    std::string output{"["};
    for (const auto& project : projects)
    {
        if (output.back() != '[')
        {
            output += ',';
        }
        output += R"({"root":)";
        AppendQuoted(output, PathToUtf8(project.Path.parent_path(), true));
        output += R"(,"manifest":)";
        AppendQuoted(output, PathToUtf8(project.Path, true));
        output += R"(,"name":)";
        AppendQuoted(output, project.Name);
        output += R"(,"game":)";
        AppendQuoted(output, project.Game);
        output += R"(,"editor":)";
        if (project.Editor)
        {
            AppendQuoted(output, *project.Editor);
        }
        else
        {
            output += "null";
        }
        output += R"(,"plugins":{"game":)";
        AppendRequests(output, project.GamePlugins);
        output += R"(,"editor":)";
        AppendRequests(output, project.EditorPlugins);
        output += R"(},"assets":{"meshes":)";
        AppendStrings(output, project.Meshes);
        output += R"(,"baseColorTextures":)";
        AppendStrings(output, project.BaseColorTextures);
        if (!project.SceneAssets.empty())
        {
            output += R"(,"scenes":)";
            AppendSceneAssets(output, project.SceneAssets, scene::DocumentKind::kScene);
            output += R"(,"prefabs":)";
            AppendSceneAssets(output, project.SceneAssets, scene::DocumentKind::kPrefab);
        }
        if (project.SceneSchema)
        {
            output += R"(,"sceneSchema":)";
            AppendQuoted(output, *project.SceneSchema);
        }
        output += "}}";
    }
    return output + ']';
}
} // namespace

std::expected<void, std::string> AssetDirectorySpellings::AddParents(const fs::path& output)
{
    fs::path directory;
    for (const auto& component : output.parent_path())
    {
        directory /= component;
        const auto spelling = PathToUtf8(directory, true);
        const auto [prior, added] = Spellings.try_emplace(FoldAssetOutput(directory), spelling);
        if (!added && prior->second != spelling)
        {
            return std::unexpected("produces a conflicting directory spelling: " + prior->second + " / " + spelling);
        }
    }
    return {};
}

std::expected<SceneAssetManifest, std::string> ReadSceneAssetManifest(const fs::path& manifest)
{
    std::error_code error;
    auto path = fs::absolute(manifest, error).lexically_normal();
    if (error)
    {
        return Failure(manifest, error.message());
    }
    auto project = ParseManifest(path);
    if (!project)
    {
        return std::unexpected(std::move(project).error());
    }
    return SceneAssetManifest{
        .Path = std::move(path),
        .Assets = std::move(project->SceneAssets),
        .Schema = std::move(project->SceneSchema),
    };
}

std::expected<std::string, std::string> DiscoverProjectsJson(const fs::path& engineRoot,
                                                             const std::optional<fs::path>& projectSelection)
{
    std::vector<ProjectManifest> projects;
    if (projectSelection)
    {
        std::error_code error;
        auto path = fs::absolute(*projectSelection, error).lexically_normal();
        if (error)
        {
            return Failure(*projectSelection, error.message());
        }
        if (fs::is_directory(path, error))
        {
            path /= "Project.toml";
        }
        auto project = ParseManifest(path);
        if (!project)
        {
            return std::unexpected(std::move(project).error());
        }
        projects.push_back(*std::move(project));
    }
    else
    {
        const auto paths = FindManifestPaths(engineRoot);
        if (!paths)
        {
            return std::unexpected(paths.error());
        }
        projects.reserve(paths->size());
        for (const auto& path : *paths)
        {
            auto project = ParseManifest(path);
            if (!project)
            {
                return std::unexpected(std::move(project).error());
            }
            projects.push_back(*std::move(project));
        }
    }
    if (const auto checked = CheckDuplicates(projects); !checked)
    {
        return std::unexpected(checked.error());
    }
    return ToJson(projects);
}
} // namespace pg::build::project
