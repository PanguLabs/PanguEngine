#pragma once

#include "Catalog.h"

#include <span>
#include <string>
#include <string_view>

namespace pg::deployment
{
// 返回用于比较的规范等价键。持久化名称保留原始拼写。
[[nodiscard]] Checked<std::string> MemberKey(std::string_view name);
// 输入索引的原始路径供 Project 包级描述使用，调用方校验归属。
[[nodiscard]] Checked<void> ValidateMemberPaths(std::span<const std::string_view> names);
} // namespace pg::deployment
