#include "GameInputAssets.h"
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include "DesktopLaunch.h"
#include "ProjectSelection.h"
#endif
#include "InputAssets.h"
#include "Result.h"
#ifdef PG_PROJECT_STAGE_STARTUP
#include "Deployment/Catalog.h"
#include "Deployment/CatalogSet.h"
#include "Deployment/Entry.h"
#include "Deployment/FileSource.h"
#include "StageStartup.h"
#include <AssetIdentityTypes.h>
#include <AssetRef.h>
#include <HostAssets.h>
#include <InputMapping.h>
#include <MappingAsset.h>
#include <MappingIdentity.h>
#include <algorithm>
#include <bit>
#include <format>
#endif
#include <ModuleError.h>
#include <expected>
#ifdef PG_PROJECT_DESKTOP_SETTINGS
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <limits>
#include <system_error>
#include <vector>
#endif
#include <string>
#include <string_view>
#include <utility>

namespace pg::project
{
#ifdef PG_PROJECT_DESKTOP_SETTINGS
namespace
{
namespace fs = std::filesystem;
Result<std::vector<std::byte>> ReadMember(const fs::path& root, std::string_view name)
{
    const auto invalid = std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    const fs::path relative{std::u8string{name.begin(), name.end()}};
    // LoadRecipes 已逐个核对清单和固定的 ID 文件名，再检查文件系统实际指向。
    if (!root.is_absolute() || root.filename() != "CompiledAssets" || relative.has_root_path() ||
        relative.parent_path() != "Input" || (name != "Input/index.json" && !name.ends_with(".input.recipe")))
    {
        return invalid;
    }
    std::error_code ec;
    const auto parent = fs::canonical(root.parent_path(), ec);
    if (ec)
    {
        return invalid;
    }
    const auto file = fs::canonical(root / relative, ec);
    if (ec || file != parent / root.filename() / relative || !fs::is_regular_file(file, ec))
    {
        return invalid;
    }
    std::ifstream stream(file, std::ios::binary);
    stream.seekg(0, std::ios::end);
    const auto size = static_cast<std::streamoff>(stream.tellg());
    if (size <= 0 || std::cmp_greater(size, std::numeric_limits<std::streamsize>::max()))
    {
        return invalid;
    }
    if (!stream.seekg(0))
    {
        return invalid;
    }
    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) -- 二进制流通过 char 写入字节存储。
    if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)) ||
        stream.peek() != std::char_traits<char>::eof() || stream.bad())
    {
        return invalid;
    }
    return bytes;
}
} // namespace
Result<input::MappingBundle> ReadBundleInput(std::string_view settings, std::string_view assetRoot,
                                             std::string& diagnostic)
{
    ProjectSelection selection;
    if (const auto status = ReadDesktopSettings(settings, selection, diagnostic); !status)
    {
        return std::unexpected(status.error());
    }
    selection.AssetRoot = assetRoot;
    return ReadGameInput(selection, diagnostic);
}

Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error)
{
    return ReadGameInput(selection, error, {});
}
Result<input::MappingBundle> ReadGameInput(const ProjectSelection& selection, std::string& error,
                                           const std::function<void(std::string_view)>& onRead)
{
    const fs::path root{std::u8string{selection.AssetRoot.begin(), selection.AssetRoot.end()}};
    return input::LoadRecipes(
        selection.Input,
        [&](std::string_view name)
        {
            if (onRead)
            {
                onRead(name);
            }
            return ReadMember(root, name);
        },
        error);
}
#endif

#ifdef PG_PROJECT_STAGE_STARTUP
Status LoadStageMappings(app::HostAssets& assets, const deployment::Startup& startup, LoadedStage& loaded,
                         std::string& diagnostic)
{
    const auto members =
        input::SelectCookedMappings(assets.MappingIndex(), startup.Mappings, startup.InitialMappings, diagnostic);
    if (!members)
    {
        return std::unexpected(members.error());
    }
    loaded.Mappings.InitialMappings = startup.InitialMappings;
    loaded.MappingHandles.reserve(members->size());
    loaded.Mappings.Mappings.reserve(members->size());
    for (const auto& entry : *members)
    {
        const asset::ProductId id{.Asset = std::bit_cast<asset::AssetId>(entry.Id)};
        auto handle = asset::AssetRef<input::MappingProduct>(id).LoadSynchronous(assets.Manager());
        if (!handle)
        {
            diagnostic = std::format("{}: 映射加载失败 (code={})", entry.Path, handle.error().Code());
            return std::unexpected(handle.error());
        }
        const auto mapping = handle->Borrow();
        if (!mapping)
        {
            diagnostic = entry.Path + ": 无法借用输入映射";
            return std::unexpected(mapping.error());
        }
        loaded.Mappings.Mappings.push_back((*mapping)->Mapping);
        loaded.MappingHandles.push_back(std::move(*handle));
    }
    return {};
}

Result<input::MappingBundle> ReadGameInput(const deployment::DeploymentView& view, std::string& diagnostic)
{
    constexpr std::string_view kPrefix = "Input/";
    constexpr std::string_view kSuffix = ".input.recipe";
    const auto invalid = std::unexpected(module::MakeModuleError(module::ModuleError::kInvalidState));
    const deployment::BlockKey indexKey{.Owner = deployment::Package{}, .Kind = deployment::BlockKind::kInputIndex};
    const auto& startup = view.Entry.Startup;
    const auto& products = view.Index.Products;
    const auto isMapping = [](const auto& item) { return item.second.Product.Kind == "InputMapping"; };
    const auto installed = std::ranges::count_if(products, isMapping);
    const auto contains = [&](input::MappingId id)
    {
        const auto found = products.find({.Asset = input::content::FormatMappingId(id)});
        return found != products.end() && isMapping(*found);
    };
    if (!std::cmp_equal(installed, startup.Mappings.size()) ||
        view.Index.Blocks.contains(indexKey) != !startup.Mappings.empty() ||
        !std::ranges::all_of(startup.Mappings, contains))
    {
        diagnostic = "Stage 启动映射与已安装目录或输入索引不一致";
        return invalid;
    }

    std::string blockDiagnostic;
    const auto read = [&](std::string_view member) -> Result<deployment::Bytes>
    {
        auto key = indexKey;
        if (member != deployment::kInputIndexName)
        {
            if (!member.starts_with(kPrefix) || !member.ends_with(kSuffix) ||
                member.size() <= kPrefix.size() + kSuffix.size())
            {
                return invalid;
            }
            const auto id = member.substr(kPrefix.size(), member.size() - kPrefix.size() - kSuffix.size());
            deployment::ProductKey productKey{.Asset = std::string{id}};
            const auto product = products.find(productKey);
            if (product == products.end() || !isMapping(*product) ||
                product->second.Product.Encoding != "input-recipe" || product->second.Product.EncodingVersion != 1 ||
                product->second.Product.Member != member)
            {
                blockDiagnostic = "目录缺少与输入索引一致的 Recipe";
                return invalid;
            }
            key = {.Owner = std::move(productKey), .Kind = deployment::BlockKind::kMain};
        }
        const auto block = view.Index.Blocks.find(key);
        if (block == view.Index.Blocks.end() || block->second.Member.Size > deployment::kMaxDeploymentBytes)
        {
            blockDiagnostic = "目录缺少输入块或成员长度超限";
            return invalid;
        }
        auto bytes = deployment::ReadBlock(view, key);
        if (!bytes)
        {
            blockDiagnostic = std::format("{}: {} (reason={})", bytes.error().Field, bytes.error().Member,
                                          std::to_underlying(bytes.error().Code));
            return invalid;
        }
        return std::move(*bytes);
    };
    auto mappings = input::LoadCookedMappings(startup.Mappings, startup.InitialMappings, read, diagnostic);
    if (!mappings && !blockDiagnostic.empty())
    {
        diagnostic += ": " + blockDiagnostic;
    }
    return mappings;
}
#endif
} // namespace pg::project
