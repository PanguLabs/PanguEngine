#if defined(DIRECT3D12) && !defined(__cplusplus)
// 寄存器与 C++ 描述符表的数组顺序一致。显式声明避免依赖 FSL v1.63 的自动编号。
ByteBuffer gIndices[256] MAKE_REGISTER_SPACE(t, 0, SET_Persistent);
ByteBuffer gPositions[256] MAKE_REGISTER_SPACE(t, 256, SET_Persistent);
ByteBuffer gUvs[256] MAKE_REGISTER_SPACE(t, 512, SET_Persistent);
Tex2D(float4) gTextures[256] MAKE_REGISTER_SPACE(t, 768, SET_Persistent);
DECL_CBUFFER(PerFrame, CBUFFER(SceneFrame), gFrame)
DECL_CBUFFER(PerBatch, CBUFFER(TriangleBatches), gBatches)
RWBuffer(uint) gBins MAKE_REGISTER_SPACE(u, 0, SET_PerDraw);
RWBuffer(uint64_t) gVisibility MAKE_REGISTER_SPACE(u, 1, SET_PerDraw);
#else
// SRT 与 FSL 共用 g 前缀资源名，固定 Forge 展开为 const Descriptor 成员。
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-const-or-ref-data-members)
BEGIN_SRT(SceneVisibilitySrt)
BEGIN_SRT_SET(Persistent)
#if defined(__cplusplus) && defined(METAL)
// FSL 将只读 ByteBuffer 数组放入参数缓冲。固定 Metal 的 RW 数组宏声明顶层写缓冲，类型与槽位均不同。
const Descriptor gIndices = { IF_VALIDATE_DESCRIPTOR("gIndices", SET_Persistent, ) DESCRIPTOR_TYPE_BUFFER, 256, 0, IS_AB_RES(1) };
const Descriptor gPositions = { IF_VALIDATE_DESCRIPTOR("gPositions", SET_Persistent, ) DESCRIPTOR_TYPE_BUFFER, 256, 0, IS_AB_RES(1) };
const Descriptor gUvs = { IF_VALIDATE_DESCRIPTOR("gUvs", SET_Persistent, ) DESCRIPTOR_TYPE_BUFFER, 256, 0, IS_AB_RES(1) };
#else
DECL_ARRAY_RWBUFFERS(Persistent, ByteBuffer, gIndices, 256)
DECL_ARRAY_RWBUFFERS(Persistent, ByteBuffer, gPositions, 256)
DECL_ARRAY_RWBUFFERS(Persistent, ByteBuffer, gUvs, 256)
#endif
DECL_ARRAY_TEXTURES(Persistent, Tex2D(float4), gTextures, 256)
END_SRT_SET(Persistent)
BEGIN_SRT_SET(PerFrame)
DECL_CBUFFER(PerFrame, CBUFFER(SceneFrame), gFrame)
END_SRT_SET(PerFrame)
BEGIN_SRT_SET(PerBatch)
DECL_CBUFFER(PerBatch, CBUFFER(TriangleBatches), gBatches)
END_SRT_SET(PerBatch)
BEGIN_SRT_SET(PerDraw)
DECL_RWBUFFER(PerDraw, RWBuffer(uint), gBins)
DECL_RWBUFFER(PerDraw, RWBuffer(uint64_t), gVisibility)
END_SRT_SET(PerDraw)
END_SRT(SceneVisibilitySrt)
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-const-or-ref-data-members)
#endif
