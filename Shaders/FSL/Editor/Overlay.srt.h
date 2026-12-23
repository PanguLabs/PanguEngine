#pragma once

BEGIN_SRT_NO_AB(EditorOverlaySrt)
    BEGIN_SRT_SET(PerDraw)
        // 图集使用 PerDraw 的首个纹理槽，采样器沿用 Persistent 静态采样器。
        // NOLINTNEXTLINE(readability-identifier-naming,cppcoreguidelines-avoid-const-or-ref-data-members)
        DECL_TEXTURE(PerDraw, Tex2D(float4), gOverlayAtlas)
    END_SRT_SET(PerDraw)
END_SRT(EditorOverlaySrt)
