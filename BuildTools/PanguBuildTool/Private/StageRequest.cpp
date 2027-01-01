#include "StageRequest.h"

#include "BuiltinCook.h"
#include "BuiltinCookCommand.h"
#include "DeploymentManifest.h"
#include "NativeFramework.h"
#include "PreviewStage.h"
#include "StageBatch.h"
#include <AuthorPolicy.h>

#include <AssetAnalysisTypes.h>
#include <AssetCookPlan.h>
#include <AssetFileSystem.h>
#include <AssetIdentity.h>
#include <AssetPath.h>
#include <AssetRegistry.h>
#include <AssetScan.h>
#include <AuthorProject.h>
#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <WindowTypes.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <span>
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
using namespace asset_tools;
using namespace cook_request;

constexpr std::size_t kMaxRequestBytes = 1024UZ * 1024UZ;

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string_view key, std::string reason, fs::path path = {})
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = std::move(path),
        .Key = std::string(key),
        .Reason = std::move(reason),
    });
}

[[nodiscard]] std::unexpected<ddc::Error> Fail(const AssetIssue& issue, const fs::path& path = {})
{
    return Fail(issue.Key, issue.Location + " " + issue.Reason, path);
}

[[nodiscard]] std::string LowerAscii(std::string_view value)
{
    std::string result(value);
    std::ranges::transform(result, result.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; });
    return result;
}

[[nodiscard]] bool LowerOrDigit(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

[[nodiscard]] bool TargetComponent(std::string_view value)
{
    constexpr std::size_t kMaxComponentLength = 32;
    return !value.empty() && value.size() <= kMaxComponentLength && LowerOrDigit(value.front()) &&
           LowerOrDigit(value.back()) && std::ranges::all_of(value, [](char c) { return LowerOrDigit(c) || c == '_'; });
}

[[nodiscard]] ddc::Result<std::string> ReadTargetId(const Json& root, const fs::path& source)
{
    const auto target = String(Field(root, "target"));
    const auto& row = Field(root, "targetId");
    const auto platform = LowerAscii(String(Field(row, "platform")));
    auto architecture = LowerAscii(String(Field(row, "architecture")));
    const auto configuration = LowerAscii(String(Field(row, "configuration")));
    const auto variant = LowerAscii(String(Field(row, "variant")));
    if (architecture == "amd64" || architecture == "x86_64" || architecture == "x86-64")
    {
        architecture = "x64";
    }
    else if (architecture == "aarch64" || architecture == "arm64-v8a")
    {
        architecture = "arm64";
    }
    if (!detail::IsBuiltinCookTarget(target) || platform != LowerAscii(target) || !TargetComponent(architecture) ||
        !TargetComponent(configuration) || (row.contains("variant") && !TargetComponent(variant)))
    {
        return Fail("/targetId", "需要与 target 一致的平台及有效的 architecture、configuration 和可选 variant", source);
    }
    auto id = platform + "-" + architecture + "-" + configuration;
    if (!variant.empty())
    {
        id += "-" + variant;
    }
    return id;
}

[[nodiscard]] ddc::Result<FileRecord> CaptureFile(const fs::path& path, std::string_view prefix)
{
    auto file = author::CaptureFile(path, prefix);
    if (!file)
    {
        return Fail(file.error(), path);
    }
    return std::move(*file);
}

struct RequestDocument
{
    fs::path Path;
    Json Root;
    StageRequestIdentity Expected;
    std::optional<FileRecord> GraphFile;
    FileRecord RequestFile;
    FileRecord ProjectFile;
};

[[nodiscard]] ddc::Result<Json> ReadDocument(const FileRecord& file, const fs::path& source)
{
    const auto bytes = ReadAssetInput(file, kMaxRequestBytes);
    if (!bytes)
    {
        return Fail(bytes.error(), source);
    }
    auto root = ParseRequest(*bytes);
    const auto& version = Field(root, "version");
    if (!version.is_number_unsigned() || version.get<std::uint64_t>() != 1)
    {
        return Fail("/version", "需要 Stage 请求版本 1", source);
    }
    return root;
}

[[nodiscard]] ddc::Result<void> CheckPolicyBinding(const Json& document, const fs::path& policy, const fs::path& root,
                                                   AssetId id, std::string_view target)
{
    if (document.contains("projectId") && ParseAssetId(String(Field(document, "projectId"))) != id)
    {
        return Fail("/projectId", "策略与项目身份不一致", policy);
    }
    std::error_code error;
    if (document.contains("projectRoot") &&
        !fs::equivalent(Path(document, "projectRoot", policy.parent_path()), root, error))
    {
        return Fail("/projectRoot", "策略与项目根不一致", policy);
    }
    if ((document.contains("target") && String(Field(document, "target")) != target) ||
        (document.contains("targetId") && !ReadTargetId(document, policy)))
    {
        return Fail("/target", "Asset policy target differs from the selected platform", policy);
    }
    return {};
}

enum class Operation : std::uint8_t
{
    kStage,
    kPreview,
    kVerify,
};

[[nodiscard]] bool IsPreviewRequest(const Json& request, const fs::path& base)
{
    // 额外根可为空或省略。无额外根时仍保护预览专属目录，普通 bundle 不以策略值推断用途。
    if (request.contains("previewRoots"))
    {
        return true;
    }
    const auto build = Path(request, "buildRoot", base).lexically_normal();
    const auto reserved = [&](std::string_view name)
    {
        const auto relative = Path(request, name, base).lexically_normal().lexically_relative(build);
        return !relative.empty() && LowerAscii(AssetPathUtf8(*relative.begin())) == "editorpreview";
    };
    return reserved("workRoot") || reserved("destination");
}

[[nodiscard]] ddc::Result<RequestDocument> LoadDocument(const fs::path& path, Operation operation,
                                                        std::string_view batch)
{
    std::error_code error;
    auto source = fs::absolute(path, error).lexically_normal();
    if (path.empty() || error)
    {
        return Fail("--request", "无法定位 Stage 请求", path);
    }
    auto requestFile = CaptureFile(source, "/StageRequest");
    if (!requestFile)
    {
        return std::unexpected(std::move(requestFile.error()));
    }
    auto document = ReadDocument(*requestFile, source);
    if (!document)
    {
        return std::unexpected(std::move(document.error()));
    }
    auto root = std::move(*document);
    bool preview = IsPreviewRequest(root, source.parent_path());
    std::optional<FileRecord> graphFile;
    if (root.contains("buildGraph"))
    {
        const auto& graph = Field(root, "buildGraph");
        const auto policy = Path(root, "policy", source.parent_path());
        if (!graph.is_object() || policy.empty() || policy == source)
        {
            return Fail("/buildGraph", "需要可信构建配置和独立的 Stage 策略文件", source);
        }
        auto policyFile = CaptureFile(policy, "/StagePolicy");
        if (!policyFile)
        {
            return std::unexpected(std::move(policyFile.error()));
        }
        auto policyRoot = ReadDocument(*policyFile, policy);
        if (!policyRoot)
        {
            return std::unexpected(std::move(policyRoot.error()));
        }
        const auto graphProject = ParseAssetId(String(Field(graph, "projectId")));
        if (!graphProject)
        {
            return Fail("/buildGraph/projectId", "无效的项目身份", source);
        }
        if (auto binding = CheckPolicyBinding(*policyRoot, policy, Path(graph, "projectRoot", source.parent_path()),
                                              *graphProject, String(Field(graph, "target")));
            !binding)
        {
            return std::unexpected(std::move(binding.error()));
        }
        if (policyRoot->contains("targetId") && ReadTargetId(graph, source) != *ReadTargetId(*policyRoot, policy))
        {
            return Fail("/targetId", "策略与构建图目标不一致", policy);
        }
        // 只有构建图可选择目标、工具与输出。挂载等策略路径仍相对于原始请求。
        constexpr std::array kGraphFields{
            "engineRoot", "projectRoot", "buildRoot", "destination", "workRoot",     "projectId",
            "target",     "targetId",    "layout",    "tools",       "supportFiles",
        };
        for (const auto* field : kGraphFields)
        {
            if (!graph.contains(field))
            {
                return Fail("/buildGraph", std::string("缺少 ") + field, source);
            }
            policyRoot->erase(field);
            policyRoot->emplace(field, graph.at(field));
        }
        // 只有预览和对应回执核验可覆盖作者策略。正式 Stage 始终按原策略执行。
        preview = preview || IsPreviewRequest(graph, policy.parent_path());
        if (preview && operation != Operation::kStage)
        {
            if (String(Field(graph, "strategy")) != "development")
            {
                return Fail("/buildGraph/strategy", "预览必须显式选择 development", source);
            }
            policyRoot->erase("strategy");
            policyRoot->emplace("strategy", "development");
            policyRoot->erase("previewRoots");
            if (graph.contains("previewRoots"))
            {
                policyRoot->emplace("previewRoots", graph.at("previewRoots"));
            }
        }
        policyRoot->erase("nativeFrameworks");
        if (graph.contains("nativeFrameworks"))
        {
            policyRoot->emplace("nativeFrameworks", graph.at("nativeFrameworks"));
        }
        if (const auto cache = policyRoot->find("cache"); cache != policyRoot->end() && cache->is_object())
        {
            cache->erase("analysisDirectory");
        }
        graphFile = std::move(*requestFile);
        requestFile = std::move(policyFile);
        source = policy;
        root = std::move(*policyRoot);
    }
    const auto base = source.parent_path();
    if ((preview && operation == Operation::kStage) || (!preview && operation == Operation::kPreview))
    {
        return Fail("preview-assets", "预览工作区与普通 Stage 请求不能混用", source);
    }
    if (preview)
    {
        if (String(Field(root, "strategy")) != "development" || String(Field(root, "layout")) != "bundle" ||
            Field(root, "cache").contains("analysisDirectory"))
        {
            return Fail("preview", "需要独立的 development/bundle 请求和宿主分析缓存", source);
        }
        if (root.contains("previewRoots"))
        {
            const auto& extra = root.at("previewRoots");
            if (!extra.is_array() || !Field(Field(root, "cook"), "roots").is_array())
            {
                return Fail("/previewRoots", "预览根和已保存的入口必须是产品数组", source);
            }
            auto& roots = root.at("cook").at("roots");
            roots.insert(roots.end(), extra.begin(), extra.end());
        }
    }
    const auto projectRoot = Path(root, "projectRoot", base);
    auto workRoot = Path(root, "workRoot", base);
    const auto strategy = String(Field(root, "strategy"));
    const auto layout = String(Field(root, "layout"));
    if (projectRoot.empty() || workRoot.empty() || (layout != "desktop" && layout != "bundle") ||
        (strategy != "development" && strategy != "shipping"))
    {
        return Fail("/projectRoot /workRoot /layout /strategy", "缺少项目根、暂存根或有效的布局和策略", source);
    }
    auto target = ReadTargetId(root, source);
    if (!target)
    {
        return std::unexpected(std::move(target.error()));
    }
    const auto projectId = ParseAssetId(String(Field(root, "projectId")));
    if (!projectId)
    {
        return Fail("/projectId", projectId.error().Reason, source);
    }
    const auto projectPath = projectRoot / "Project.toml";
    auto projectFile = CaptureFile(projectPath, "/StageProject");
    if (!projectFile)
    {
        return std::unexpected(std::move(projectFile.error()));
    }
    const auto id = author::ReadManifest(*projectFile);
    if (!id)
    {
        return Fail(id.error(), projectPath);
    }
    if (*id != *projectId)
    {
        return Fail("[project].id", "Project.toml 必须声明与请求一致的持久非零 ProjectId", projectPath);
    }
    auto expected = StageRequestIdentity{
        .Identity = {.ProjectId = FormatAssetId(*id), .Target = std::move(*target)},
        .WorkRoot = std::move(workRoot),
        .BuildRoot = Path(root, "buildRoot", base),
        .Layout = layout == "bundle" ? deployment::Layout::kBundle : deployment::Layout::kDesktop,
        .Strategy = strategy == "shipping" ? CookMode::kShipping : CookMode::kDevelopment,
    };
    if (preview && operation == Operation::kVerify)
    {
        if (const auto bound = BindPreviewWorkspace(expected, batch, String(Field(root, "target")),
                                                    Path(root, "destination", base), nullptr);
            !bound)
        {
            return std::unexpected(bound.error());
        }
    }
    return RequestDocument{
        .Path = source,
        .Root = std::move(root),
        .Expected = std::move(expected),
        .GraphFile = std::move(graphFile),
        .RequestFile = std::move(*requestFile),
        .ProjectFile = std::move(*projectFile),
    };
}

[[nodiscard]] bool ReadWindow(const Json& row, window::Settings& window)
{
    const auto title = String(Field(row, "title"));
    const auto mode = String(Field(row, "mode"));
    const auto& width = Field(row, "width");
    const auto& height = Field(row, "height");
    const auto bounded = [](const Json& value)
    {
        return value.is_number_unsigned() && value.get<std::uint64_t>() > 0 &&
               value.get<std::uint64_t>() <= std::numeric_limits<std::int32_t>::max();
    };
    if (title.empty() || (mode != "Windowed" && mode != "Borderless") || !bounded(width) || !bounded(height) ||
        !row.contains("resizable") || !ReadBool(row, "resizable", window.Resizable))
    {
        return false;
    }
    window.Title = title;
    window.Content = {.Width = width.get<std::uint32_t>(), .Height = height.get<std::uint32_t>()};
    window.Display = mode == "Windowed" ? window::Mode::kWindowed : window::Mode::kBorderless;
    return true;
}

[[nodiscard]] bool ReadExportedTags(const Json& tags, std::vector<std::string>& output)
{
    if (!tags.is_array())
    {
        return false;
    }
    for (const auto& row : tags)
    {
        const auto tag = String(row);
        if (tag.empty())
        {
            return false;
        }
        output.emplace_back(tag);
    }
    return true;
}

[[nodiscard]] bool ReadSupportFiles(const Json& entries, const fs::path& base, std::vector<SupportFile>& output)
{
    struct Role
    {
        std::string_view Name;
        MemberCategory Category;
        bool Native{};
    };
    constexpr std::array kRoles{
        Role{.Name = "binary", .Category = MemberCategory::kBinary, .Native = true},
        Role{.Name = "module", .Category = MemberCategory::kModule, .Native = true},
        Role{.Name = "supportLibrary", .Category = MemberCategory::kSupportLibrary, .Native = true},
        Role{.Name = "shader", .Category = MemberCategory::kShader},
        Role{.Name = "gpuConfig", .Category = MemberCategory::kGpuConfig},
        Role{.Name = "pathStatement", .Category = MemberCategory::kPathStatement},
        Role{.Name = "config", .Category = MemberCategory::kConfig},
    };
    if (!entries.is_array())
    {
        return false;
    }
    for (const auto& row : entries)
    {
        const auto role = std::ranges::find(kRoles, String(Field(row, "role")), &Role::Name);
        auto source = Path(row, "source", base);
        const auto path = String(Field(row, "path"));
        if (role == kRoles.end() || source.empty() || path.empty())
        {
            return false;
        }
        output.push_back({
            .Source = std::move(source),
            .Owner = "Project",
            .Category = role->Category,
            .Path = std::string(path),
            .Native = role->Native,
        });
    }
    return true;
}

[[nodiscard]] bool ReadNativeFrameworks(const Json& entries, const fs::path& base,
                                        std::vector<NativeFrameworkSource>& output)
{
    if (!entries.is_array())
    {
        return false;
    }
    for (const auto& row : entries)
    {
        auto source = Path(row, "source", base);
        const auto path = String(Field(row, "path"));
        if (!row.is_object() || row.size() != 2 || source.empty() || path.empty())
        {
            return false;
        }
        output.push_back({.Source = std::move(source), .Path = std::string{path}});
    }
    return true;
}

[[nodiscard]] std::string MemberKey(std::string_view prefix, const fs::path& relative)
{
    return std::string(prefix) + "/" + AssetPathUtf8(fs::path(FoldAssetPath(relative)));
}

[[nodiscard]] std::string NormalizeKey(std::string_view key, std::span<const AssetMount> mounts)
{
    const AssetMount* match{};
    for (const auto& mount : mounts)
    {
        if (key.starts_with(mount.VirtualPrefix) && key.substr(mount.VirtualPrefix.size()).starts_with('/') &&
            (match == nullptr || mount.VirtualPrefix.size() > match->VirtualPrefix.size()))
        {
            match = &mount;
        }
    }
    if (match == nullptr)
    {
        return {};
    }
    const auto tail = key.substr(match->VirtualPrefix.size() + 1);
    const auto relative = Utf8Path(tail);
    return HasPortableAssetPath(relative) && AssetPathUtf8(relative) == tail && relative.lexically_normal() == relative
               ? MemberKey(match->VirtualPrefix, relative)
               : std::string{};
}

using Inventory = std::map<std::string, FileRecord, std::less<>>;

[[nodiscard]] ddc::Result<Inventory> ReadInventory(const ScanResult& scan, std::span<const AssetMount> mounts)
{
    Inventory files;
    for (const auto& file : scan.Files)
    {
        files.emplace(file.Key, file);
    }
    for (const auto& mount : mounts)
    {
        std::error_code error;
        const auto root = fs::canonical(mount.PhysicalRoot, error);
        if (error)
        {
            return Fail(mount.VirtualPrefix, error.message(), mount.PhysicalRoot);
        }
        const auto directory = asset_tools::detail::OpenRoot(root);
        if (!directory)
        {
            return Fail(mount.VirtualPrefix, directory.error().message(), root);
        }
        const FileRecord anchor{
            .MountPrefix = mount.VirtualPrefix,
            .Root = root,
            .RootIdentity = (*directory)->Identity,
        };
        for (const auto& member : scan.Members)
        {
            if (!member.Key.starts_with(mount.VirtualPrefix) ||
                member.Key != MemberKey(mount.VirtualPrefix, member.Relative))
            {
                continue;
            }
            if (const auto known = files.find(member.Key); known != files.end())
            {
                if (known->second.OriginalPath != member.Relative || known->second.Root != root)
                {
                    return Fail(member.Key, "原件虚拟路径具有多个物理来源");
                }
                continue;
            }
            const auto entry = asset_tools::detail::ResolveEntry(*directory, *directory, root, member.Relative,
                                                                 member.Key, member.Key, false);
            if (!entry)
            {
                return Fail(entry.error(), root);
            }
            if (entry->Kind != asset_tools::detail::EntryKind::kFile)
            {
                continue;
            }
            auto file = ReadAssetInput(anchor, member.Relative);
            if (!file)
            {
                return Fail(file.error(), root);
            }
            // 保留枚举到的虚拟键，另由读取记录保留解析路径和物理身份。
            file->Key = member.Key;
            files.emplace(member.Key, std::move(*file));
        }
    }
    return files;
}

struct StageInputs
{
    std::vector<Json> ExternalDocuments;
    std::vector<ExternalProductDeclaration> ExternalProducts;
    std::vector<std::string_view> RequiredExternal;
    std::vector<FileRecord> Policies;
    std::vector<RawCookCandidate> Raw;
};

[[nodiscard]] AssetKind ExternalKind(std::string_view value)
{
    constexpr std::array kKinds{
        std::pair{"Scene", AssetKind::kScene},       std::pair{"InputMapping", AssetKind::kInputMapping},
        std::pair{"Material", AssetKind::kMaterial}, std::pair{"Mesh", AssetKind::kMesh},
        std::pair{"Texture", AssetKind::kTexture},
    };
    const auto found = std::ranges::find(kKinds, value, [](const auto& kind) { return std::string_view(kind.first); });
    return found == kKinds.end() ? AssetKind::kUnknown : found->second;
}

[[nodiscard]] ddc::Result<void> AddExternal(const FileRecord& file, StageInputs& inputs)
{
    const auto bytes = ReadAssetInput(file, kMaxRequestBytes);
    if (!bytes)
    {
        return Fail(bytes.error());
    }
    const auto& json = inputs.ExternalDocuments.emplace_back(Json::parse(*bytes, nullptr, false));
    const auto& version = Field(json, "version");
    const auto& subId = Field(json, "subId");
    const auto& owner = Field(json, "owner");
    const auto asset = ParseAssetId(String(Field(json, "asset")));
    const auto domain = ReadDomain(String(Field(owner, "domain")));
    const auto ownerId = String(Field(owner, "id"));
    const auto provider = String(Field(json, "providerPluginId"));
    const auto kind = ExternalKind(String(Field(json, "kind")));
    const auto scope = ReadScope(json);
    bool dlc{};
    if (!version.is_number_unsigned() || version.get<std::uint64_t>() != 1 || !asset || !domain || ownerId.empty() ||
        provider.empty() || kind == AssetKind::kUnknown || !scope || !ReadBool(json, "dlc", dlc) ||
        (json.contains("subId") &&
         (!subId.is_number_unsigned() || !std::in_range<std::uint32_t>(subId.get<std::uint64_t>()))))
    {
        return Fail(file.Key, "外部产品声明需要版本、有效的产品和 Owner、Provider、Kind 及有效的可选范围和 DLC 标记");
    }
    const ProductId id{.Asset = *asset, .SubId = json.contains("subId") ? subId.get<std::uint32_t>() : 0U};
    if (std::ranges::contains(inputs.ExternalProducts, id, &ExternalProductDeclaration::Id))
    {
        return Fail(file.Key, "外部产品 ID 重复");
    }
    inputs.ExternalProducts.push_back({
        .Id = id,
        .Owner = {.Domain = *domain, .Id = ownerId},
        .ProviderPluginId = provider,
        .Kind = kind,
        .Scope = *scope,
        .Dlc = dlc,
        .DeclarationKey = file.Key,
        .Digest = file.Digest,
    });
    return {};
}

struct PolicySources
{
    std::set<std::string, std::less<>> Keys;
    std::set<asset_tools::detail::PhysicalIdentity> Files;

    [[nodiscard]] bool Contains(const FileRecord& file) const
    {
        return Keys.contains(file.Key) || (file.PhysicalIdentity && Files.contains(*file.PhysicalIdentity));
    }
};

[[nodiscard]] ddc::Result<PolicySources> ReadPolicies(const RequestDocument& document, const BuiltinCookRequest& cook,
                                                      const Inventory& inventory, StageInputs& inputs)
{
    PolicySources policies;
    const auto remember = [&](const FileRecord& file)
    {
        if (policies.Keys.insert(file.Key).second)
        {
            inputs.Policies.push_back(file);
            if (file.PhysicalIdentity)
            {
                policies.Files.insert(*file.PhysicalIdentity);
            }
        }
    };
    remember(document.RequestFile);
    if (document.GraphFile)
    {
        remember(*document.GraphFile);
    }
    remember(document.ProjectFile);
    const auto findFile = [&](std::string_view key) -> const FileRecord*
    {
        const auto found = inventory.find(NormalizeKey(key, cook.Scan.Mounts));
        return found == inventory.end() ? nullptr : &found->second;
    };
    for (const auto& owner : cook.Scan.Analysis.Domains->Owners)
    {
        if (owner.DeclarationKey.empty() || owner.DeclarationKey == "/Project.toml")
        {
            continue;
        }
        const auto* file = findFile(owner.DeclarationKey);
        if (file == nullptr)
        {
            return Fail(owner.DeclarationKey, "Owner 声明不在当前挂载中");
        }
        remember(*file);
    }
    const auto& external = Field(document.Root, "externalProducts");
    const auto& required = Field(document.Root, "requiredExternal");
    if ((document.Root.contains("externalProducts") && !external.is_array()) ||
        (document.Root.contains("requiredExternal") && !required.is_array()))
    {
        return Fail("/externalProducts /requiredExternal", "外部产品声明和必需 Provider 必须为数组");
    }
    inputs.ExternalDocuments.reserve(external.size());
    for (const auto& row : external)
    {
        const auto key = String(row);
        const auto* file = findFile(key);
        if (file == nullptr)
        {
            return Fail(key, "外部产品声明不在当前挂载中");
        }
        if (auto parsed = AddExternal(*file, inputs); !parsed)
        {
            return std::unexpected(std::move(parsed.error()));
        }
        remember(*file);
    }
    for (const auto& row : required)
    {
        const auto provider = String(row);
        if (provider.empty())
        {
            return Fail("/requiredExternal", "必须指定非空 Provider ID");
        }
        inputs.RequiredExternal.push_back(provider);
    }
    return policies;
}

[[nodiscard]] ddc::Result<void> ReadRaw(const Json& rows, const StageRequest& request, const Inventory& inventory,
                                        const PolicySources& policies, std::vector<RawCookCandidate>& output)
{
    if (!rows.is_array())
    {
        return Fail("/raw", "需要原件规则数组");
    }
    const auto mounts = request.Cook.Scan.Mounts;
    std::map<std::string, std::string_view, std::less<>> rules;
    for (const auto& row : rows)
    {
        const auto key = NormalizeKey(String(Field(row, "key")), mounts);
        const auto& location = Field(row, "ruleLocation");
        const auto* value = location.get_ptr<const std::string*>();
        if (!inventory.contains(key) || value == nullptr || (!value->empty() && String(location).empty()) ||
            !rules.emplace(key, *value).second)
        {
            return Fail("/raw", "原件规则必须指定唯一、真实的虚拟文件键和规则位置");
        }
        if (policies.Contains(inventory.at(key)) && !value->empty())
        {
            return Fail(key, "策略声明不能作为原件交付");
        }
    }
    for (const auto& [key, file] : inventory)
    {
        if (request.Strategy == CookMode::kDevelopment && policies.Contains(file))
        {
            continue;
        }
        const auto rule = rules.find(key);
        output.push_back({.File = file, .RuleLocation = rule == rules.end() ? "" : std::string(rule->second)});
    }
    return {};
}

[[nodiscard]] ddc::Result<void> CookStage(const RequestDocument& document, StageRequest request,
                                          const StageRequestSink& accept, CookReport* report)
{
    auto scan = ScanAssets(request.Cook.Scan.Mounts);
    if (!scan.Complete)
    {
        return Fail(scan.Issues.front());
    }
    auto inventory = ReadInventory(scan, request.Cook.Scan.Mounts);
    if (!inventory)
    {
        return std::unexpected(std::move(inventory.error()));
    }
    StageInputs inputs;
    const auto policies = ReadPolicies(document, request.Cook, *inventory, inputs);
    if (!policies)
    {
        return std::unexpected(policies.error());
    }
    if (auto raw = ReadRaw(Field(document.Root, "raw"), request, *inventory, *policies, inputs.Raw); !raw)
    {
        return raw;
    }
    auto domains = *request.Cook.Scan.Analysis.Domains;
    domains.TrustedExternalProducts = inputs.ExternalProducts;
    domains.RequiredExternal = inputs.RequiredExternal;
    request.Cook.Scan.Analysis.Domains = &domains;
    request.Cook.PolicyInputs = inputs.Policies;
    request.Cook.Selection.RawCandidates = inputs.Raw;
    auto cooked =
        CookForStage(request.Cook,
                     [&](const StageView& view) -> ddc::Result<void>
                     {
                         const auto current = ScanAssets(view.Mounts);
                         if (!current.Complete || current.Members != scan.Members || current.Files != scan.Files)
                         {
                             return Fail("/mounts", "准备原件清单后挂载成员或来源已改变，请重试");
                         }
                         return accept(request, view);
                     });
    if (!cooked)
    {
        return std::unexpected(std::move(cooked.error()));
    }
    if (report != nullptr)
    {
        *report = std::move(*cooked);
    }
    return {};
}
} // namespace

ddc::Result<window::Settings> ReadProjectAssetSettings(const fs::path& policy, const fs::path& root, AssetId id,
                                                       std::string_view target)
{
    auto file = CaptureFile(policy, "/StagePolicy");
    if (!file)
    {
        return std::unexpected(std::move(file.error()));
    }
    auto document = ReadDocument(*file, policy);
    if (!document)
    {
        return std::unexpected(std::move(document.error()));
    }
    const auto& base = file->Root;
    if (auto binding = CheckPolicyBinding(*document, policy, root, id, target); !binding)
    {
        return std::unexpected(std::move(binding.error()));
    }
    window::Settings settings;
    if (!ReadWindow(Field(*document, "window"), settings))
    {
        return Fail("/window", "需要有效的标题、尺寸、显示模式和 resizable", policy);
    }
    // 目标来自消费图，策略不得改写平台、工具或输出位置。
    auto project = author::Decoder::Decode(std::move(*document), base, target, root, id);
    if (!project)
    {
        return Fail(project.error(), policy);
    }
    return settings;
}

bool IsStageBatchId(std::string_view batch)
{
    constexpr std::size_t kBatchLength = 32;
    return batch.size() == kBatchLength &&
           std::ranges::all_of(batch, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

ddc::Result<StageRequestIdentity> ReadStageRequestIdentity(const fs::path& path, std::string_view batch)
{
    auto document = LoadDocument(path, Operation::kVerify, batch);
    if (!document)
    {
        return std::unexpected(std::move(document.error()));
    }
    return std::move(document->Expected);
}

ddc::Result<void> WithStageRequest(const fs::path& path, std::string_view batch, const StageRequestSink& accept,
                                   CookReport* report)
{
    return WithStageRequest(path, batch, accept, report, nullptr);
}

ddc::Result<void> WithStageRequest(const fs::path& path, std::string_view batch, const StageRequestSink& accept,
                                   CookReport* report, PreviewEvidence* preview)
{
    if (!IsStageBatchId(batch))
    {
        return Fail("--batch", "需要 32 位小写十六进制批次", path);
    }
    const auto document = LoadDocument(path, preview != nullptr ? Operation::kPreview : Operation::kStage, batch);
    if (!document)
    {
        return std::unexpected(document.error());
    }
    return WithCookRequest(
        document->Root, document->Path,
        [&](BuiltinCookRequest cook, std::optional<deployment::RenderDefaults> defaults) -> ddc::Result<void>
        {
            const auto& expected = document->Expected;
            auto& database = cook.Scan.Cache.Directory;
            // 沿用工作区域键，将其与部署身份合并到单个固定长度的目录段。
            const auto identity =
                AssetPathUtf8(database.filename()) + "/" + expected.Identity.ProjectId + "/" + expected.Identity.Target;
            database.replace_filename(ddc::HashBytes(std::as_bytes(std::span{identity})).ToHex());
            cook.ScratchRoot = expected.WorkRoot;
            cook.RetainCandidate = false;
            cook.Selection.Mode = expected.Strategy;
            cook.Publication = {.ProjectId = expected.Identity.ProjectId, .Target = expected.Identity.Target};
            auto request = StageRequest{
                .Cook = std::move(cook),
                .Identity = expected.Identity,
                .Batch = std::string(batch),
                .Layout = expected.Layout,
                .Strategy = expected.Strategy,
                .WorkRoot = expected.WorkRoot,
                .RenderDefaults = std::move(defaults),
            };
            const auto& root = document->Root;
            if (!ReadWindow(Field(root, "window"), request.Window))
            {
                return Fail("/window", "需要有效的标题、尺寸、显示模式和 resizable", document->Path);
            }
            if (!ReadExportedTags(Field(root, "exportedTags"), request.ExportedTags))
            {
                return Fail("/exportedTags", "需要标签数组", document->Path);
            }
            if (!ReadSupportFiles(Field(root, "supportFiles"), document->Path.parent_path(), request.SupportFiles))
            {
                return Fail("/supportFiles", "需要有效的 source、path 和 role", document->Path);
            }
            if (root.contains("nativeFrameworks") &&
                (!ReadNativeFrameworks(Field(root, "nativeFrameworks"), document->Path.parent_path(),
                                       request.NativeFrameworks) ||
                 (!request.NativeFrameworks.empty() && request.Layout != deployment::Layout::kDesktop)))
            {
                return Fail("/nativeFrameworks", "原生 Framework 需要桌面部署和有效的 source、path", document->Path);
            }
            if (!preview)
            {
                return CookStage(*document, std::move(request), accept, report);
            }
            if (auto bound = BindPreviewWorkspace(expected, batch, request.Cook.Settings.Target,
                                                  request.Cook.Destination, &request.Cook.Scan.Cache.Directory);
                !bound)
            {
                return bound;
            }
            const auto author = author::Decoder::Decode(
                root, document->Path.parent_path(), request.Cook.Settings.Target, request.Cook.ProjectRoot,
                *ParseAssetId(expected.Identity.ProjectId), {document->ProjectFile, document->RequestFile});
            if (!author)
            {
                return Fail(author.error(), document->Path);
            }
            return CookStage(
                *document, std::move(request),
                [&](const StageRequest& stage, const StageView& view) -> ddc::Result<void>
                {
                    auto fingerprint = PreviewFingerprint(*author, *view.Plan.Snapshot, stage.Cook.Selection.Roots);
                    if (!fingerprint)
                    {
                        return Fail(fingerprint.error(), document->Path);
                    }
                    preview->Fingerprint = std::move(*fingerprint);
                    for (const auto& product : view.Products)
                    {
                        const auto matches = view.Plan.Snapshot->FindProduct(product.Id);
                        if (matches.size() != 1)
                        {
                            return Fail("products", "预览产品缺少唯一的来源");
                        }
                        preview->Products.emplace(product.Id, PreviewEvidence::Product{
                                                                  .Source = matches.front().Source->Analysis.Key,
                                                                  .Key = product.BuildKey,
                                                              });
                    }
                    return accept(stage, view);
                },
                report);
        });
}
} // namespace pg::build
