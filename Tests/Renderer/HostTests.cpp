#include <EngineHost.h>
#include <HostOperation.h>
#include <HostStartupConfig.h>
#include <LogTypes.h>
#include <ModuleDescriptor.h>
#include <NativeSurface.h>
#include <RenderScene.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <RendererTypes.h>
#include <SceneResourceSource.h>
#include <fstream>
#include <gtest/gtest.h>
#include <ios>
#include <windows.h> // IWYU pragma: keep

#include <minwindef.h>
#include <winuser.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>

namespace pg::renderer
{
namespace
{
TEST(Host, RequiredShaderMissing)
{
    const std::array<module::QueryModuleFn, 1> queries{QueryRendererModule};
    const engine::HostStartupConfig config{
        .AdditionalResidentQueries = queries,
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(host.Start(config, report));
    const auto access = AcquireRenderer(host);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto* session = borrow->Get();
    RendererOpenDesc open;
    open.RequireSceneShaders = true;
    open.ShaderFiles.emplace();
    const auto opened = session->Open(open);
    if (opened)
    {
        EXPECT_TRUE(session->Close());
    }
    ASSERT_FALSE(opened);
    EXPECT_EQ(GetRendererStage(opened.error()), RendererStage::kOpen);
    EXPECT_EQ(GetRendererCause(opened.error()), RendererError::kShaderUnavailable);
    ASSERT_TRUE(session->Open({}));
    const auto reopened = session->Reopen(open);
    ASSERT_FALSE(reopened);
    EXPECT_EQ(GetRendererCause(reopened.error()), RendererError::kShaderUnavailable);
    const auto closed = session->Close();
    ASSERT_FALSE(closed);
    EXPECT_EQ(GetRendererCause(closed.error()), RendererError::kShaderUnavailable);
    borrow->Release();
    EXPECT_TRUE(host.BeginShutdown(report));
    EXPECT_TRUE(host.TryFinishShutdown(report));
}

TEST(Host, SingleRowBaseColorIsTwoDimensionalAndFileErrorsAreDistinct)
{
    const std::array<module::QueryModuleFn, 1> queries{QueryRendererModule};
    const engine::HostStartupConfig config{
        .AdditionalResidentQueries = queries,
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(host.Start(config, report));
    const auto access = AcquireRenderer(host);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto* session = borrow->Get();
    RendererOpenDesc open;
    open.AssetRoot = PANGU_TEST_SCENE_TEXTURE_ROOT;
    open.AssetFiles = {{"row", "Textures/row.tex"}, {"input", "Textures/row.png"}, {"missing", "Textures/absent.tex"}};
    ASSERT_TRUE(session->Open(std::move(open)));
    const auto scene = session->CreateScene();
    ASSERT_TRUE(scene);
    // 加载入口核对真实 D3D12_RESOURCE_DESC.Dimension，8×1 也必须为 Texture2D。
    EXPECT_TRUE(session->LoadTexture(*scene, "row"));
    testing::internal::CaptureStderr();
    const auto missing = session->LoadTexture(*scene, "missing");
    const auto invalid = session->LoadTexture(*scene, "input");
    const auto diagnostic = testing::internal::GetCapturedStderr();
    ASSERT_FALSE(missing);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(GetRendererCause(missing.error()), RendererError::kAssetNotFound);
    EXPECT_EQ(GetRendererCause(invalid.error()), RendererError::kInvalidAsset);
    EXPECT_TRUE(diagnostic.contains("key=missing member="));
    EXPECT_TRUE(diagnostic.contains("Textures/absent.tex: file not found"));
    EXPECT_TRUE(diagnostic.contains("key=input member="));
    EXPECT_TRUE(diagnostic.contains("Textures/row.png: invalid container or payload"));
    EXPECT_EQ(diagnostic.find("Textures/absent.tex: file not found"),
              diagnostic.rfind("Textures/absent.tex: file not found"));
    EXPECT_EQ(diagnostic.find("Textures/row.png: invalid container or payload"),
              diagnostic.rfind("Textures/row.png: invalid container or payload"));
    EXPECT_TRUE(session->DestroyScene(*scene));
    EXPECT_TRUE(session->Close());
    borrow->Release();
    EXPECT_TRUE(host.BeginShutdown(report));
    EXPECT_TRUE(host.TryFinishShutdown(report));
}

TEST(Host, MemoryUploadAndReopen)
{
    const std::array<module::QueryModuleFn, 1> queries{QueryRendererModule};
    const engine::HostStartupConfig config{
        .AdditionalResidentQueries = queries,
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    engine::EngineHost host;
    engine::HostOperationReport report;
    ASSERT_TRUE(host.Start(config, report));
    const auto access = AcquireRenderer(host);
    ASSERT_TRUE(access);
    auto borrow = access->TryBorrow();
    ASSERT_TRUE(borrow);
    auto* session = borrow->Get();
    RendererOpenDesc open;
    open.AssetRoot = PANGU_TEST_SCENE_TEXTURE_ROOT;
    open.AssetFiles = {{"row", "Textures/row.tex"}, {"input", "Textures/row.png"}, {"missing", "Textures/absent.tex"}};
    ASSERT_TRUE(session->Open(std::move(open)));
    const auto scene = session->CreateScene();
    ASSERT_TRUE(scene);
    const auto file = session->LoadTexture(*scene, "row");
    ASSERT_TRUE(file);
    ASSERT_TRUE(session->Release(*scene, *file));

    struct Data
    {
        std::array<std::uint32_t, 15> Draws{3, 1, 0, 0, 0, 3, 1, 3, 0, 0, 3, 1, 6, 0, 0};
        std::array<std::uint16_t, 9> Indices{0, 1, 2, 0, 1, 2, 0, 1, 2};
        std::array<std::uint32_t, 9> Wide{0, 1, 2, 0, 1, 2, 0, 1, 2};
        std::array<float, 9> Positions{-1, -1, 0, 1, -1, 0, 0, 1, 0};
        std::array<std::byte, 12> Uvs{};
        std::array<char, 32> Pixels{};
    };
    const auto data = std::make_shared<Data>();
    // 将同一份 8×1 DDS 的 RGBA8 数据交给内存入口，恢复时不再挂载任何文件。
    std::ifstream stream(PANGU_TEST_SCENE_TEXTURE_ROOT "/Textures/row.tex", std::ios::binary);
    ASSERT_TRUE(stream.seekg(148));
    ASSERT_TRUE(stream.read(data->Pixels.data(), 32));
    stream.close();
    MeshInput mesh{
        .Draws = std::as_bytes(std::span(data->Draws)),
        .Indices = std::as_bytes(std::span(data->Indices)),
        .Positions = std::as_bytes(std::span(data->Positions)),
        .Texcoords = data->Uvs,
        .DrawCount = 3,
        .IndexCount = 9,
        .IndexStride = 2,
        .VertexCount = 3,
        .Pin = data,
    };
    const TextureInput texture{.Width = 8, .Height = 1, .Pixels = std::as_bytes(std::span(data->Pixels)), .Pin = data};
    const SceneSource<TextureInput> source{[value = texture] { return value; }};
    auto truncated = texture;
    truncated.Pixels = texture.Pixels.first(31);
    EXPECT_FALSE(session->LoadTexture(*scene, truncated, source));
    unsigned reopens{};
    const auto original = session->LoadMesh(*scene, mesh,
                                            {
                                                [mesh, &reopens]
                                                {
                                                    ++reopens;
                                                    return mesh;
                                                },
                                            });
    ASSERT_TRUE(original);
    mesh.Indices = std::as_bytes(std::span(data->Wide));
    mesh.IndexStride = 4;
    const auto wide = session->LoadMesh(*scene, mesh, {[mesh] { return mesh; }});
    ASSERT_TRUE(wide);
    const auto row = session->LoadTexture(*scene, texture, source);
    ASSERT_TRUE(row);
    const auto material = session->CreateMaterial(*scene, *row);
    ASSERT_TRUE(material);
    const InstanceDesc desc{.Mesh = *original, .Material = *material, .World = {}};
    const auto instance = session->AddInstance(*scene, desc);
    ASSERT_TRUE(instance);
    ASSERT_TRUE(session->AddInstance(*scene, desc));
    ASSERT_TRUE(session->Reopen({}));
    EXPECT_EQ(reopens, 1U);
    EXPECT_TRUE(session->UpdateInstance(*scene, *instance, desc));
    EXPECT_TRUE(session->Release(*scene, *wide));
    EXPECT_TRUE(session->DestroyScene(*scene));
    EXPECT_TRUE(session->Close());
    borrow->Release();
    EXPECT_TRUE(host.BeginShutdown(report));
    EXPECT_TRUE(host.TryFinishShutdown(report));
}

TEST(Host, RendererOwnedByExactHost)
{
    const std::array<module::QueryModuleFn, 1> queries{QueryRendererModule};
    engine::HostStartupConfig config{
        .AdditionalResidentQueries = {},
        .ResidentBindings = {},
        .Modules = {},
        .ModuleBindings = {},
        .Logging = {.Directory = {}, .Enabled = log::OutputMask::kNone},
    };
    engine::EngineHost headless;
    engine::EngineHost first;
    engine::EngineHost second;
    engine::HostOperationReport report;
    ASSERT_TRUE(headless.Start(config, report));
    EXPECT_FALSE(AcquireRenderer(headless));
    config.AdditionalResidentQueries = queries;
    ASSERT_TRUE(first.Start(config, report));
    ASSERT_TRUE(second.Start(config, report));

    const auto firstAccess = AcquireRenderer(first);
    const auto secondAccess = AcquireRenderer(second);
    ASSERT_TRUE(firstAccess);
    ASSERT_TRUE(secondAccess);
    auto firstBorrow = firstAccess->TryBorrow();
    auto secondBorrow = secondAccess->TryBorrow();
    ASSERT_TRUE(firstBorrow);
    ASSERT_TRUE(secondBorrow);
    EXPECT_NE(firstBorrow->Get(), secondBorrow->Get());
    EXPECT_FALSE(firstBorrow->Get()->Present({}));
    ASSERT_TRUE(firstBorrow->Get()->Open());

    // 已撤销的 HWND 仍是非空句柄，交给 Forge 前必须判定无效。
    auto* const window =
        CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    ASSERT_NE(window, nullptr);
    ASSERT_NE(DestroyWindow(window), FALSE);
    constexpr SurfaceId kStaleSurface{1};
    const auto attached = firstBorrow->Get()->Attach(kStaleSurface, NativeSurface{Win32Surface{window}},
                                                     PixelSize{.Width = 64, .Height = 64});
    ASSERT_FALSE(attached);
    EXPECT_EQ(GetRendererStage(attached.error()), RendererStage::kAttach);
    EXPECT_EQ(GetRendererCause(attached.error()), RendererError::kInvalidSurface);
    ASSERT_TRUE(firstBorrow->Get()->Detach(kStaleSurface));

    const auto busy = secondBorrow->Get()->Open();
    ASSERT_FALSE(busy);
    EXPECT_EQ(GetRendererCause(busy.error()), RendererError::kBusy);
    ASSERT_TRUE(firstBorrow->Get()->Close());
    firstBorrow->Release();
    ASSERT_TRUE(first.BeginShutdown(report));
    ASSERT_TRUE(first.TryFinishShutdown(report));
    EXPECT_FALSE(firstAccess->TryBorrow());
    EXPECT_FALSE(AcquireRenderer(headless));

    ASSERT_TRUE(secondBorrow->Get()->Open());
    ASSERT_TRUE(secondBorrow->Get()->Close());
    secondBorrow->Release();
    ASSERT_TRUE(second.BeginShutdown(report));
    ASSERT_TRUE(second.TryFinishShutdown(report));
    ASSERT_TRUE(headless.BeginShutdown(report));
    ASSERT_TRUE(headless.TryFinishShutdown(report));
}
} // namespace
} // namespace pg::renderer
