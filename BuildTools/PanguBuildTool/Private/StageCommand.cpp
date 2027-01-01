#include "StageCommand.h"

#include "BuiltinCook.h"
#include "BuiltinCookCommand.h"
#include "BundleStage.h"
#include "DeploymentManifest.h"
#include "DesktopPublish.h"
#include "PathEncoding.h"
#include "PreviewStage.h"
#include "StageBatch.h"
#include "StageRequest.h"

#include <Deployment/Entry.h>
#include <DerivedDataKey.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#ifdef _WIN32
#include <array>
#include <corecrt_wstdlib.h>
#else
#include <cstdlib>
#endif

namespace pg::build
{
namespace
{
namespace fs = std::filesystem;
using namespace cook_request;

constexpr unsigned kReceiptVersion = 1;

[[nodiscard]] std::unexpected<ddc::Error> Fail(std::string_view key, std::string reason, fs::path path = {})
{
    return std::unexpected(ddc::Error{
        .Stage = ddc::ErrorStage::kValidate,
        .Path = std::move(path),
        .Key = std::string(key),
        .Reason = std::move(reason),
    });
}

[[nodiscard]] Json ToJson(const StageReceipt& receipt)
{
    Json output{
        {"version", kReceiptVersion},
        {"projectId", receipt.Identity.ProjectId},
        {"targetId", receipt.Identity.Target},
        {"batch", receipt.Batch},
        {"manifestPath", plugin::PathToUtf8(receipt.ManifestPath, true)},
        {"manifestHash", receipt.ManifestHash.ToHex()},
    };
    if (receipt.Revision)
    {
        output.emplace("deploymentRoot", plugin::PathToUtf8(receipt.DesktopRoot, true));
        output.emplace("revision", *receipt.Revision);
        if (!receipt.StateWarning.empty())
        {
            output.emplace("stateWarning", receipt.StateWarning);
        }
    }
    return output;
}

[[nodiscard]] std::optional<ddc::ContentHash> ParseHash(std::string_view text)
{
    ddc::ContentHash hash;
    constexpr std::size_t kHexDigitsPerByte = 2;
    constexpr std::string_view kHexDigits = "0123456789abcdef";
    if (text.size() != hash.Bytes.size() * kHexDigitsPerByte)
    {
        return std::nullopt;
    }
    for (auto& byte : hash.Bytes)
    {
        const auto pair = text.substr(0, kHexDigitsPerByte);
        const auto high = kHexDigits.find(pair.front());
        const auto low = kHexDigits.find(pair.back());
        if (high == std::string_view::npos || low == std::string_view::npos)
        {
            return std::nullopt;
        }
        byte = static_cast<std::byte>((high * kHexDigits.size()) + low);
        text.remove_prefix(kHexDigitsPerByte);
    }
    return hash;
}

[[nodiscard]] ddc::Result<StageReceipt> ReadReceipt(const fs::path& path)
{
    const auto text = ReadRequest(path);
    if (!text)
    {
        return Fail("--receipt", "无法读取 Stage 回执", path);
    }
    const auto root = Json::parse(*text, nullptr, false);
    const auto& version = Field(root, "version");
    const auto hash = ParseHash(String(Field(root, "manifestHash")));
    if (!version.is_number_unsigned() || version.get<std::uint64_t>() != kReceiptVersion || !hash)
    {
        return Fail("--receipt", "Stage 回执版本或描述摘要无效", path);
    }
    return StageReceipt{
        .Identity =
            {
                .ProjectId = std::string(String(Field(root, "projectId"))),
                .Target = std::string(String(Field(root, "targetId"))),
            },
        .Batch = std::string(String(Field(root, "batch"))),
        .ManifestPath = Path(root, "manifestPath"),
        .ManifestHash = *hash,
    };
}

[[nodiscard]] ddc::Result<PreparedBatch> OpenStage(const fs::path& receiptPath, std::string_view batch,
                                                   const fs::path& requestPath, const StageRequestIdentity& expected)
{
    const auto receipt = ReadReceipt(receiptPath);
    if (!receipt)
    {
        return std::unexpected(receipt.error());
    }
    std::error_code error;
    const auto work = fs::weakly_canonical(expected.WorkRoot, error);
    if (error || receipt->ManifestPath != work / "Batches" / batch / kDeploymentManifestName)
    {
        return Fail("manifestPath", "描述路径不属于请求的工作根及预期批次", receipt->ManifestPath);
    }
    auto opened = OpenBatch(*receipt, expected.Identity, batch);
    if (!opened)
    {
        return std::unexpected(opened.error());
    }
    if (opened->Manifest.Layout != expected.Layout || opened->Manifest.Strategy != expected.Strategy)
    {
        return Fail("--request", "批次布局或 Cook 策略与请求不一致", requestPath);
    }
    return opened;
}

using Options = std::map<std::string_view, std::string_view>;

[[nodiscard]] std::optional<Options> ReadOptions(std::span<const std::string_view> args, Options options)
{
    if (args.size() != 2U * options.size())
    {
        return std::nullopt;
    }
    while (!args.empty())
    {
        const auto option = options.find(args.front());
        const auto value = args.subspan(1).front();
        if (option == options.end() || !option->second.empty() || value.empty())
        {
            return std::nullopt;
        }
        option->second = value;
        args = args.subspan(2);
    }
    return IsStageBatchId(options.at("--batch")) ? std::optional{std::move(options)} : std::nullopt;
}

[[nodiscard]] bool ObserveInputEncodings()
{
#ifdef _WIN32
    std::array<wchar_t, 2> value{};
    std::size_t length{};
    return _wgetenv_s(&length, value.data(), value.size(), L"PANGU_TEST_STAGE_COOK_REPORT") == 0 &&
           length == value.size() && value.front() == L'1';
#else
    const auto* value = std::getenv("PANGU_TEST_STAGE_COOK_REPORT");
    return value != nullptr && std::string_view{value} == "1";
#endif
}

int ReportError(const ddc::Error& error)
{
    std::cerr << error.Key << " " << plugin::PathToUtf8(error.Path) << " " << error.Reason << '\n';
    return 1;
}
} // namespace

std::string EncodeStageReceipt(const StageReceipt& receipt) { return ToJson(receipt).dump() + "\n"; }
ddc::Result<StageReceipt> ReadStageReceipt(const fs::path& path) { return ReadReceipt(path); }

namespace
{
[[nodiscard]] ddc::Result<StageReceipt> RunStageRequest(const fs::path& path, std::string_view batch,
                                                        const DesktopPublishObserver& observe, CookReport* report,
                                                        PreviewEvidence* preview)
{
    StageReceipt receipt;
    const auto staged = WithStageRequest(
        path, batch,
        [&](const StageRequest& request, const StageView& view) -> ddc::Result<void>
        {
            auto prepared = PrepareBatch(view, request);
            if (!prepared)
            {
                return std::unexpected(std::move(prepared.error()));
            }
            receipt = std::move(*prepared);
            if (request.Layout == deployment::Layout::kDesktop)
            {
                std::error_code error;
                const auto work = fs::canonical(request.WorkRoot, error);
                if (error || receipt.ManifestPath != work / "Batches" / batch / kDeploymentManifestName)
                {
                    return Fail("manifestPath", "回执不属于请求的本轮批次", receipt.ManifestPath);
                }
                const auto destination = fs::canonical(request.Cook.Destination, error);
                if (error || destination != view.Session.Destination())
                {
                    return Fail("destination", "实际部署根与会话锁不一致", destination);
                }
                const auto opened = OpenBatch(receipt, request.Identity, batch);
                if (!opened)
                {
                    return std::unexpected(opened.error());
                }
                const auto published = PublishDesktop(view, *opened, request, observe);
                if (!published)
                {
                    return std::unexpected(published.error());
                }
                receipt.Revision = published->Revision;
                receipt.DesktopRoot = published->VersionRoot.parent_path().parent_path();
                receipt.StateWarning = published->StateWarning;
            }
            return {};
        },
        report, preview);
    if (!staged)
    {
        return std::unexpected(staged.error());
    }
    return receipt;
}
} // namespace

ddc::Result<StageReceipt> RunStageRequest(const fs::path& path, std::string_view batch,
                                          const DesktopPublishObserver& observe, CookReport* report)
{
    return RunStageRequest(path, batch, observe, report, nullptr);
}

int RunPreviewStage(std::span<const std::string_view> args)
{
    const auto options = ReadOptions(args, {{"--request", {}}, {"--batch", {}}});
    if (!options || options->at("--batch").find_first_not_of('0') == std::string_view::npos)
    {
        std::cerr
            << "Usage: PanguBuildTool preview-assets --request <json> --batch <32 nonzero lowercase hex digits>\n";
        return 2;
    }
    CookReport report;
    PreviewEvidence evidence;
    const auto receipt =
        RunStageRequest(Utf8Path(options->at("--request")), options->at("--batch"), {}, &report, &evidence);
    if (!receipt)
    {
        return ReportError(receipt.error());
    }
    const auto result = EncodePreviewReceipt(*receipt, report, evidence);
    if (!result)
    {
        return ReportError(result.error());
    }
    std::cout << *result << std::flush;
    if (!std::cout)
    {
        std::cerr << "无法交付预览回执。\n";
        return 1;
    }
    return 0;
}

int RunAssetStage(std::span<const std::string_view> args, const DesktopPublishObserver& observe)
{
    const auto options = ReadOptions(args, {{"--request", {}}, {"--batch", {}}});
    if (!options)
    {
        std::cerr << "Usage: PanguBuildTool stage-assets --request <json> --batch <32 lowercase hex digits>\n";
        return 2;
    }
    const bool observeInputs = ObserveInputEncodings();
    CookReport report;
    const auto result = RunStageRequest(Utf8Path(options->at("--request")), options->at("--batch"), observe,
                                        observeInputs ? &report : nullptr);
    if (!result)
    {
        return ReportError(result.error());
    }
    if (result->Revision && observe)
    {
        if (const auto checked = observe(DesktopPublishPoint::kReceipt); !checked)
        {
            std::cerr << "桌面入口已提交，成功回执未交付，提交结果待核对。\n";
            return ReportError(checked.error());
        }
    }
    auto receipt = ToJson(*result);
    if (observeInputs)
    {
        // 只在显式测试观测时报告。已参与任务但未进入 Encode 回调才是本轮命中。
        auto encodings = Json::object();
        for (const auto& [task, key] : report.TaskKeys)
        {
            if (task.Generator == "builtin.input")
            {
                encodings.emplace(task.SourceKey, report.Encoded.contains(task));
            }
        }
        receipt.emplace("inputEncodings", std::move(encodings));
    }
    std::cout << receipt.dump() << '\n' << std::flush;
    if (!std::cout)
    {
        std::cerr << "成功回执未交付，提交结果待核对。\n";
        return 1;
    }
    return 0;
}

int RunVerifyStage(std::span<const std::string_view> args)
{
    Options accepted{{"--receipt", {}}, {"--batch", {}}, {"--request", {}}};
    std::string_view operation;
    if (args.size() == 2U * (accepted.size() + 1U))
    {
        for (auto fields = args; !fields.empty(); fields = fields.subspan(2))
        {
            const auto option = fields.front();
            if (option == "--materialize-bundle" || option == "--check-bundle" || option == "--publish-ios-bundle")
            {
                accepted.emplace(option, std::string_view{});
                operation = option;
                break;
            }
        }
    }
    const auto options = ReadOptions(args, std::move(accepted));
    if (!options)
    {
        std::cerr << "Usage: PanguBuildTool verify-stage --receipt <json> --batch <32 lowercase hex digits> --request "
                     "<json> [--materialize-bundle <root> | --check-bundle <root> | --publish-ios-bundle <app>]\n";
        return 2;
    }
    const auto requestPath = Utf8Path(options->at("--request"));
    const auto expected = ReadStageRequestIdentity(requestPath, options->at("--batch"));
    if (!expected)
    {
        return ReportError(expected.error());
    }
    const auto receiptPath = Utf8Path(options->at("--receipt"));
    const auto batch = OpenStage(receiptPath, options->at("--batch"), requestPath, *expected);
    if (!batch)
    {
        return ReportError(batch.error());
    }
    if (operation.empty())
    {
        return 0;
    }
    const auto root = Utf8Path(options->at(operation));
    if (operation == "--publish-ios-bundle")
    {
        const auto published = PublishIosBundle(*batch, *expected, root, receiptPath, requestPath);
        return published ? 0 : ReportError(published.error());
    }
    const auto checked =
        operation == "--materialize-bundle" ? MaterializeBundle(*batch, root) : VerifyBundle(*batch, root);
    return checked ? 0 : ReportError(checked.error());
}

int RunRecoverIosReceipt(const fs::path& destination)
{
    const auto recovered = RecoverIosReceipt(destination);
    return recovered ? 0 : ReportError(recovered.error());
}
} // namespace pg::build
