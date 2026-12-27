#pragma once

#include <AssetBuildTask.h>
#include <DerivedDataCache.h>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <span>
#include <stop_token>
#include <string>

namespace pg::build
{
struct ForgeStatistics
{
    std::size_t ConverterStarts{};
    std::size_t Validations{};
};

struct ForgeTools
{
    std::filesystem::path AssetTool;
    std::filesystem::path Converter;
    std::filesystem::path Patch;
    std::string Fingerprint;
    std::chrono::milliseconds Timeout{std::chrono::minutes{5}};
    std::stop_token Stop;
    std::filesystem::path ValidationScratch;
    // 同一统计对象由调用者串行使用。
    ForgeStatistics* Statistics{};
};

[[nodiscard]] ddc::Result<ForgeTools> LoadForgeTools(const std::filesystem::path& assetTool,
                                                     const std::filesystem::path& converter,
                                                     const std::filesystem::path& patch);
[[nodiscard]] ddc::Result<ddc::Bytes> RunForge(const asset_tools::BuildTask& task, const ForgeTools& tools,
                                               const std::filesystem::path& scratch);
[[nodiscard]] ddc::Result<void> ValidateForge(const asset_tools::BuildTask& task, std::span<const std::byte> bytes,
                                              const ForgeTools& tools);
} // namespace pg::build
