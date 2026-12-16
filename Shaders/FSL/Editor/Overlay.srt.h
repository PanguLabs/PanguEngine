#pragma once

BEGIN_SRT_NO_AB(EditorOverlaySrt)
    BEGIN_SRT_SET(PerDraw)
        // Forge 以相同名称生成 HLSL 资源和 C++ 描述符。
        // NOLINTNEXTLINE(readability-identifier-naming,cppcoreguidelines-avoid-const-or-ref-data-members)
        DECL_TEXTURE(PerDraw, Tex2D(float4), gOverlayAtlas)
    END_SRT_SET(PerDraw)
END_SRT(EditorOverlaySrt)
