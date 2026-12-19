#include "GameSceneRecipe.h"
#include "GraphicsApplication.h"
#include "MobileGameConfig.h"
#include "ProjectHost.h"
#include <EcsModule.h>

#include <ApplicationModule.h>
#include <GameEntry.h>
#include <InputModule.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef PG_PROJECT_STATIC_CATALOG
#include <GeneratedModuleCatalog.h>
#else
#include <dlfcn.h>
#endif

#import <Metal/Metal.h>
#import <QuartzCore/CADisplayLink.h>
#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>

namespace
{
using namespace pg;
using app::detail::GraphicsApplication;

[[nodiscard]] Result<std::string> SelectedScene()
{
    NSArray<NSString*>* const args = NSProcessInfo.processInfo.arguments;
    std::string selection;
    for (NSUInteger index = 1; index < args.count; ++index)
    {
        if (![args[index] isEqualToString:@"--scene"])
        {
            continue;
        }
        ++index;
        if (!selection.empty() || index == args.count || args[index].length == 0)
        {
            return project::SceneRecipeError();
        }
        const char* const text = args[index].UTF8String;
        if (text == nullptr)
        {
            return project::SceneRecipeError();
        }
        selection = text;
    }
    return selection;
}

#ifndef PG_PROJECT_STATIC_CATALOG
// dyld 已链接各项目模块，按 Query 地址定位实际镜像，兼容构建目录和搬移后的 App。
std::filesystem::path ModuleImagePath(module::QueryModuleFn query)
{
    Dl_info info{};
    // Darwin 的 dladdr 通过 const void* 接收代码地址。
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (dladdr(reinterpret_cast<const void*>(query), &info) != 0 && info.dli_fname != nullptr)
    {
        return info.dli_fname;
    }
    return {};
}
#endif

// UIKit 在主线程串行投递生命周期与显示回调。所有借用均在关闭宿主前释放。
class IOSGame final
{
public:
    [[nodiscard]] Status Start()
    {
        const auto selected = SelectedScene();
        if (!selected)
        {
            return std::unexpected(selected.error());
        }
        NSString* const directory = [NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"CompiledAssets"];
        const char* const path = directory.UTF8String;
        if (path == nullptr)
        {
            return project::SceneRecipeError();
        }
        const std::string assetRoot{path};
        auto assets = app::detail::GameAssets();
        const auto recipe = project::ReadGameSceneRecipe(
            assets, *selected, [&](const std::string& member)
            { return project::ReadGameSceneFile(std::filesystem::path{assetRoot} / member); });
        if (!recipe)
        {
            return std::unexpected(recipe.error());
        }
        std::vector<module::ModuleLoadCandidate> modules;
#ifdef PG_PROJECT_STATIC_CATALOG
        for (const auto& entry : module::GeneratedStaticModuleCatalog().Entries)
        {
            modules.emplace_back(module::StaticModuleCandidate{.Query = entry.Query});
        }
#else
        app::detail::AppendSharedGameModules(modules, ModuleImagePath);
#endif
        const std::array queries{
            renderer::QueryRendererModule,
            input::QueryInputModule,
            app::QueryApplicationModule,
            ecs::QueryEcsModule,
        };
        if (auto status = project::StartProjectHost(Host, modules, queries); !status)
        {
            return status;
        }
        auto game = app::detail::BorrowGameEntry(Host, app::detail::kGameModule);
        if (!game)
        {
            return std::unexpected(game.error());
        }
        if (auto status = (*game)->Start(app::detail::kGameName, *selected); !status)
        {
            return status;
        }
        Entry = std::move(*game);
        const auto world = Entry->StartWorld(Host, app::detail::kGameModule, *recipe ? &recipe->value() : nullptr);
        if (!world)
        {
            return world;
        }
        const auto access = renderer::AcquireRenderer(Host);
        if (!access)
        {
            return std::unexpected(access.error());
        }
        auto session = access->TryBorrow();
        if (!session)
        {
            return std::unexpected(session.error());
        }
        Renderer = std::move(*session);
        Graphics.emplace(*Renderer, renderer::RendererOpenDesc{
                                        .Quad = Entry->GetQuad(),
                                        .ProjectName = std::string{app::detail::kGameName},
                                        .ShaderFiles = app::detail::GameShaders(),
                                        .AssetRoot = assetRoot,
                                        .AssetFiles = std::move(assets),
                                    });
        return Graphics->Open();
    }

    [[nodiscard]] Result<app::LoopControl> Frame(UIView* view)
    {
        const auto bounds = view.bounds.size;
        const auto scale = view.contentScaleFactor;
        const renderer::PixelSize size{
            .Width = static_cast<std::uint32_t>(std::lround(bounds.width * scale)),
            .Height = static_cast<std::uint32_t>(std::lround(bounds.height * scale)),
        };
        if (size.Width == 0 || size.Height == 0)
        {
            return app::LoopControl::kContinue;
        }
        const renderer::MetalSurface surface{.View = (__bridge void*)view, .Layer = (__bridge void*)view.layer};
        return Graphics->Frame(*Entry, {.Surface = renderer::NativeSurface{surface}, .Size = size});
    }

    [[nodiscard]] Status Pause() { return Graphics->RetireDrawable(); }

    [[nodiscard]] Status Stop()
    {
        const auto retired = Entry ? Entry->FinishWorld() : Status{};
        const auto closed = Graphics ? Graphics->Close() : Status{};
        Graphics.reset();
        Renderer.Release();
        if (Entry)
        {
            Entry->Stop();
            Entry.Release();
        }
        const auto stopped = Host.GetState() == engine::HostState::kReady ? project::CloseProjectHost(Host) : Status{};
        if (!retired)
        {
            return retired;
        }
        return closed ? stopped : closed;
    }

private:
    engine::EngineHost Host;
    module::ScopeBorrow<app::GameEntry> Entry;
    module::ScopeBorrow<renderer::RendererSession> Renderer;
    std::optional<GraphicsApplication> Graphics;
};
} // namespace

@interface PanguMetalView : UIView
@end

@implementation PanguMetalView
+ (Class)layerClass
{
    return CAMetalLayer.class;
}
@end

@interface PanguIOSAppDelegate : UIResponder <UIApplicationDelegate>
@property(nonatomic, strong) UIWindow* window;
@end

@implementation PanguIOSAppDelegate
{
    std::optional<IOSGame> Game;
    CADisplayLink* DisplayLink;
}
@synthesize window = Window;

- (void)stopGame
{
    [DisplayLink invalidate];
    DisplayLink = nil;
    if (Game)
    {
        pg::app::detail::GraphicsExitCode(Game->Stop());
        Game.reset();
    }
}

- (BOOL)application:(UIApplication*)application didFinishLaunchingWithOptions:(NSDictionary*)options
{
    self.window = [[UIWindow alloc] initWithFrame:CGRectZero];
    self.window.frame = self.window.screen.bounds;
    UIViewController* controller = [[UIViewController alloc] init];
    controller.view = [[PanguMetalView alloc] initWithFrame:self.window.bounds];
    CAMetalLayer* layer = (CAMetalLayer*)controller.view.layer;
    layer.device = MTLCreateSystemDefaultDevice();
    controller.view.contentScaleFactor = self.window.screen.scale;
    self.window.rootViewController = controller;
    [self.window makeKeyAndVisible];
    if (const auto started = Game.emplace().Start(); !started)
    {
        pg::app::detail::GraphicsExitCode(started);
        [self stopGame];
        return NO;
    }
    DisplayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(drawFrame:)];
    DisplayLink.paused = YES;
    [DisplayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    return YES;
}

- (void)drawFrame:(CADisplayLink*)sender
{
    if (!Game)
    {
        return;
    }
    const auto frame = Game->Frame(self.window.rootViewController.view);
    if (!frame)
    {
        pg::app::detail::GraphicsExitCode(std::unexpected(frame.error()));
    }
    if (!frame || *frame == pg::app::LoopControl::kStop)
    {
        [self stopGame];
    }
}

- (void)applicationDidBecomeActive:(UIApplication*)application
{
    DisplayLink.paused = NO;
}

- (void)applicationWillResignActive:(UIApplication*)application
{
    DisplayLink.paused = YES;
    if (Game)
    {
        if (const auto paused = Game->Pause(); !paused)
        {
            pg::app::detail::GraphicsExitCode(paused);
            [self stopGame];
        }
    }
}

- (void)applicationWillTerminate:(UIApplication*)application
{
    [self stopGame];
}
@end

int main(int argc, char** argv)
{
    @autoreleasepool
    {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass(PanguIOSAppDelegate.class));
    }
}
