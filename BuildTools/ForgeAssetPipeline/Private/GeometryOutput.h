#pragma once

#include <expected>
#include <filesystem>
#include <string_view>

namespace pg::build
{
inline constexpr int kInvalidGeometryExitCode = 3;
// 子进程在本轮私有工作目录中独占创建对应凭据，父进程同时核对退出状态。
inline constexpr std::string_view kValidGeometryCompletion = "geometry-validation-v1-valid";
inline constexpr std::string_view kInvalidGeometryCompletion = "geometry-validation-v1-invalid";

struct GeometryValidationError
{
    std::string_view Reason;
    bool ReadFailed{};
};

// 只用于尚未发布、由调用方独占的转换候选。
[[nodiscard]] std::expected<void, GeometryValidationError> ValidateGeometry(const std::filesystem::path& candidate);
} // namespace pg::build
