#pragma once

#include <array>
#include <string_view>

namespace pg::deployment
{
struct RenderRole
{
    std::string_view Name;
    std::string_view Kind;
    std::string_view EngineAsset;
};

// 解析策略和打开包共用角色身份，项目覆盖只能指向 Project 产品。
inline constexpr std::array kRenderRoles{
    RenderRole{.Name = "baseColor", .Kind = "Texture", .EngineAsset = "9afee9856c9c45409061417447c418b0"},
    RenderRole{.Name = "normal", .Kind = "Texture", .EngineAsset = "9afee9856c9c45409061417447c418b1"},
    RenderRole{.Name = "geometry", .Kind = "Mesh", .EngineAsset = "9afee9856c9c45409061417447c418b2"},
    RenderRole{.Name = "errorMaterial", .Kind = "Material", .EngineAsset = "9afee9856c9c45409061417447c418b3"},
};

} // namespace pg::deployment
