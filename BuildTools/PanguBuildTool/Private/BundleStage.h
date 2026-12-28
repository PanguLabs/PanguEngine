#pragma once

#include <DerivedDataKey.h>
#include <filesystem>

namespace pg::build
{
struct PreparedBatch;
struct StageRequestIdentity;

// 资源根由打包器独占分配。由平台安装的原生成员另行核对。
[[nodiscard]] ddc::Result<void> MaterializeBundle(const PreparedBatch& batch,
                                                  const std::filesystem::path& resourceRoot);
[[nodiscard]] ddc::Result<void> VerifyBundle(const PreparedBatch& batch, const std::filesystem::path& extractedRoot);
[[nodiscard]] ddc::Result<void> PublishIosBundle(const PreparedBatch& batch, const StageRequestIdentity& request,
                                                 const std::filesystem::path& destination,
                                                 const std::filesystem::path& receiptPath,
                                                 const std::filesystem::path& requestPath);
[[nodiscard]] ddc::Result<void> RecoverIosReceipt(const std::filesystem::path& destination);
} // namespace pg::build
