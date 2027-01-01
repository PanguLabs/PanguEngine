#include "PreviewStage.h"

#include "BuiltinCook.h"
#include "BuiltinCookCommand.h"
#include "DeploymentManifest.h"
#include "PathEncoding.h"
#include "StageBatch.h"
#include "StageCommand.h"
#include "StageDirectory.h"
#include "StageRequest.h"
#include <AssetCookPlan.h>
#include <AssetIdentity.h>
#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <algorithm>
#include <expected>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using namespace cook_request;

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string reason, fs::path path = {})
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = std::move(path),
        .Key = "preview-assets",
        .Reason = std::move(reason),
    });
}

[[nodiscard]] ddc::Result<StageDirectory> HostBuildRoot(const fs::path& build)
{
    std::error_code error;
    const auto configured = Utf8Path(PANGU_PREVIEW_HOST_ROOT);
    const auto root = fs::canonical(configured, error);
    if (!error && build == root && configured == root)
    {
        return StageDirectory::Open(root);
    }
    return Fail("只允许当前宿主的 BuildRoot", build);
}
} // namespace

std::string PreviewHostTarget()
{
    std::string platform{kPreviewPlatform};
    std::ranges::transform(platform, platform.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; });
    return platform + "-" + std::string(kPreviewArchitecture);
}

ddc::Result<void> BindPreviewWorkspace(const StageRequestIdentity& request, std::string_view batch,
                                       std::string_view target, const fs::path& destination,
                                       const fs::path* writeDatabase)
{
    const auto& id = request.Identity;
    if (target != kPreviewPlatform || !id.Target.starts_with(PreviewHostTarget() + "-") || !IsStageBatchId(batch) ||
        batch.find_first_not_of('0') == std::string_view::npos || request.Layout != deployment::Layout::kBundle ||
        request.Strategy != asset_tools::CookMode::kDevelopment)
    {
        return Fail("预览只允许当前宿主目标的 development/bundle");
    }
    const auto relative = "EditorPreview/" + id.ProjectId + "/" + id.Target + "/" + std::string(batch);
    const auto expected = request.BuildRoot / relative;
    if (request.WorkRoot != expected / "Stage" || destination != expected / "Delivery" ||
        (writeDatabase != nullptr && writeDatabase->parent_path() != request.BuildRoot / "AssetDatabase"))
    {
        return Fail("预览工作区、目的地或缓存不属于当前宿主与批次", expected);
    }
    const auto root = HostBuildRoot(request.BuildRoot);
    if (!root)
    {
        return std::unexpected(root.error());
    }
    if (writeDatabase == nullptr)
    {
        for (const auto* suffix : {"/Stage", "/Delivery"})
        {
            if (const auto opened = root->Bind(relative + suffix); !opened)
            {
                return std::unexpected(opened.error());
            }
        }
        return {};
    }
    // 逐段固定父目录，拒绝链接、拼写别名和已经占用的批次，避免复用历史 Payload。
    const auto workspace = root->Bind(relative, StageDirectoryMode::kCreateExclusive);
    if (!workspace)
    {
        return std::unexpected(workspace.error());
    }
    const auto database = plugin::PathToUtf8(writeDatabase->lexically_relative(request.BuildRoot), true);
    for (const auto name : {std::string_view(database), std::string_view("DerivedDataCache")})
    {
        if (const auto bound = root->Bind(name, StageDirectoryMode::kCreateParents); !bound)
        {
            return std::unexpected(bound.error());
        }
    }
    return {};
}

ddc::Result<std::string> EncodePreviewReceipt(const StageReceipt& receipt, const CookReport& report,
                                              const PreviewEvidence& preview)
{
    const auto opened = OpenBatch(receipt, receipt.Identity, receipt.Batch);
    if (!opened)
    {
        return std::unexpected(opened.error());
    }
    const auto& manifest = opened->Manifest;
    if (manifest.InputManifestHash != report.InputManifestHash.ToHex() ||
        opened->Deployment.Index.Products.size() != preview.Products.size())
    {
        return Fail("已发布的输入清单或产品集合与本轮 Cook 不一致");
    }
    auto products = Json::array();
    for (const auto& [id, product] : preview.Products)
    {
        // 同一有效键可由多个源共享，实际执行者还要匹配来源，不能按键推断重建。
        const auto task = report.TaskKeys.lower_bound({.SourceKey = product.Source});
        if (task == report.TaskKeys.end() || task->first.SourceKey != product.Source || task->second != product.Key)
        {
            return Fail("产品未能匹配本轮 Cook 任务");
        }
        products.push_back({
            {"asset", asset_tools::FormatAssetId(id.Asset)},
            {"subId", id.SubId},
            {"inputHash", product.Key.ToHex()},
            {"rebuilt", report.Encoded.contains(task->first)},
        });
    }
    return Json{
               {"version", 1},
               {"batch", receipt.Batch},
               {"fingerprint", preview.Fingerprint},
               {"receipt", ParseRequest(EncodeStageReceipt(receipt))},
               {"catalogHash", manifest.CatalogSetHash},
               {"inputManifestHash", manifest.InputManifestHash},
               {"products", std::move(products)},
           }
               .dump() +
           "\n";
}
} // namespace pg::build
