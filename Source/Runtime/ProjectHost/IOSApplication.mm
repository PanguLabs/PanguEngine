#include "GameInputAssets.h"
#include "GameSceneRecipe.h"
#include "GraphicsApplication.h"
#include "IOSFrameLoop.h"
#include "MobileGameConfig.h"
#include "MobileInputSession.h"
#include "ProjectHost.h"
#include <EcsModule.h>

#ifdef PG_PROJECT_STAGE_STARTUP
#include "ProjectSelection.h"
#include "StageStartup.h"
#endif

#include <ApplicationModule.h>
#include <GameEntry.h>
#include <IOSWindow.h>
#include <InputModule.h>
#include <RendererAccess.h>
#include <RendererModule.h>
#include <RendererSession.h>
#include <WindowModule.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <optional>
#include <print>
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
using app::detail::IOSFrameLoop;
using window::ios::Phase;

[[nodiscard]] Result<std::string> SelectedScene()
{
    NSArray<NSString*>* const args = NSProcessInfo.processInfo.arguments;
    std::string selection;
    for (NSUInteger index = 1; index < args.count; ++index)
    {
        if ([args[index] isEqualToString:@"--scene"])
        {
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
        NSString* const resourceRoot = NSBundle.mainBundle.resourcePath;
#ifdef PG_PROJECT_STAGE_STARTUP
        const char* const path = resourceRoot.fileSystemRepresentation;
        if (path == nullptr)
        {
            return project::SceneRecipeError();
        }
        const project::DeploymentRequest request{
            .Identity =
                {
                    .ProjectId = std::string{app::detail::kStageProjectId},
                    .Target = std::string{app::detail::kStageTarget},
                },
            .Entry = std::string{app::detail::kStageEntry},
        };
        std::string diagnostic;
        // 仅在启动时解析 NSBundle。设备重开沿用 StageSession 固定的目录句柄。
        const std::filesystem::path bundleRoot{path};
        auto startup = project::OpenStageView(bundleRoot, request, deployment::Layout::kBundle, diagnostic);
        if (!startup)
        {
            std::println(stderr, "Game Stage {}: {}", app::detail::kGameName, diagnostic);
            return std::unexpected(startup.error());
        }
#else
        NSString* const directory = [resourceRoot stringByAppendingPathComponent:@"CompiledAssets"];
        const char* const path = directory.UTF8String;
        if (path == nullptr)
        {
            return project::SceneRecipeError();
        }
        std::string assetRoot{path};
        std::string diagnostic;
        const auto legacyMappings = project::ReadBundleInput(app::detail::GameInputSettings(), assetRoot, diagnostic);
        if (!legacyMappings)
        {
            std::println(stderr, "Game input {}: {}", app::detail::kGameName, diagnostic);
            return std::unexpected(legacyMappings.error());
        }
        const auto& mappings = *legacyMappings;
        auto assets = app::detail::GameAssets();
        const auto legacyRecipe = project::ReadGameSceneRecipe(
            assets, *selected, [&](const std::string& member)
            { return project::ReadGameSceneFile(std::filesystem::path{assetRoot} / member); });
        if (!legacyRecipe)
        {
            return std::unexpected(legacyRecipe.error());
        }
        const auto& recipe = *legacyRecipe;
#endif
        std::vector<module::ModuleLoadCandidate> modules;
#ifdef PG_PROJECT_STATIC_CATALOG
        for (const auto& entry : module::GeneratedStaticModuleCatalog().Entries)
        {
            modules.emplace_back(module::StaticModuleCandidate{.Query = entry.Query});
        }
#else
        app::detail::AppendSharedGameModules(modules, ModuleImagePath);
#endif
        const std::array baseQueries{
            renderer::QueryRendererModule, input::QueryInputModule,   app::QueryApplicationModule,
            ecs::QueryEcsModule,           window::QueryWindowModule,
        };
#ifdef PG_PROJECT_STAGE_STARTUP
        const auto queries = project::StageQueries(baseQueries);
#else
        const auto& queries = baseQueries;
#endif
        if (auto status = project::StartProjectHost(Host, modules, queries); !status)
        {
            return status;
        }
#ifdef PG_PROJECT_STAGE_STARTUP
        auto loaded = project::StartStageSession(Host, std::move(*startup), *selected, bundleRoot, diagnostic);
        if (!loaded)
        {
            std::println(stderr, "Game Stage {}: {}", app::detail::kGameName, diagnostic);
            return std::unexpected(loaded.error());
        }
        Stage.emplace(std::move(*loaded));
        const auto& mappings = Stage->Loaded.Mappings;
        const auto& recipe = Stage->Loaded.Recipe;
        auto assetRoot = std::move(Stage->AssetRoot);
        auto assets = std::move(Stage->AssetFiles);
#endif
        if (const auto status = Inputs.Start(Host, mappings); !status)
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
        const auto world = Entry->StartWorld(Host, app::detail::kGameModule, recipe ? &recipe.value() : nullptr);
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
                                        .AssetRoot = std::move(assetRoot),
                                        .AssetFiles = std::move(assets),
#ifdef PG_PROJECT_STAGE_STARTUP
                                        .RequireSceneShaders = Stage->RequiresSceneShaders(),
#endif
                                    });
        Graphics->GetSurface().BindRequests(&Inputs.Game().Queue());
        return Graphics->Open();
    }

    [[nodiscard]] std::uint64_t Generation() const noexcept { return Loop.Generation(); }

    [[nodiscard]] bool IsCurrentView(UIView* view) const noexcept
    {
        return SurfaceView == view && SurfaceLayer == view.layer;
    }

    [[nodiscard]] Status UpdateView(UIView* view, bool resumed, bool focused)
    {
        CALayer* const candidate = view.window != nil ? view.layer : nil;
        CAMetalLayer* const layer = [candidate isKindOfClass:CAMetalLayer.class] ? (CAMetalLayer*)candidate : nil;
        const auto bounds = view.bounds.size;
        const auto metrics = window::ios::Measure(bounds.width, bounds.height, view.contentScaleFactor);
        const bool drawable = layer.device != nil && metrics.PixelWidth != 0 && metrics.PixelHeight != 0;
        if (Generation() != 0 && (!resumed || !drawable || SurfaceView != view || SurfaceLayer != layer))
        {
            if (const auto retired = RetireView(resumed); !retired)
            {
                return retired;
            }
        }
        const auto state = Loop.SetState(resumed, drawable, focused, [this](std::uint64_t generation)
                                         { return Graphics->RetireDrawable(generation); });
        if (!Loop.ReceivesInput())
        {
            Touches.Reset();
        }
        if (state && Generation() != 0)
        {
            SurfaceView = view;
            SurfaceLayer = layer;
            SurfaceSize = {.Width = metrics.PixelWidth, .Height = metrics.PixelHeight};
            const auto pixels = CGSizeMake(metrics.PixelWidth, metrics.PixelHeight);
            if (!CGSizeEqualToSize(layer.drawableSize, pixels))
            {
                layer.drawableSize = pixels;
            }
        }
        return state;
    }

    [[nodiscard]] Status Receive(std::uint64_t generation, const void* token, Phase phase, float x, float y)
    {
        if (generation != Generation() || !Loop.ReceivesInput())
        {
            return {};
        }
        const auto contact = Touches.Accept(token, phase, x, y);
        return contact ? Loop.Submit(generation, *contact, IOSFrameLoop::Clock::now()) : Status{};
    }

    [[nodiscard]] Result<app::LoopControl> Frame(UIView* view, std::uint64_t generation)
    {
        if (!IsCurrentView(view))
        {
            return app::LoopControl::kContinue;
        }
        return Loop.Tick(
            generation, IOSFrameLoop::Clock::now(), [this](double delta) { return Inputs.Advance(*Entry, delta); },
            [this](std::uint64_t current)
            {
                const renderer::MetalSurface surface{
                    .View = (__bridge void*)SurfaceView,
                    .Layer = (__bridge void*)SurfaceLayer,
                };
                return Graphics->Frame(*Entry, {.Surface = renderer::NativeSurface{surface}, .Size = SurfaceSize},
                                       current);
            });
    }

    [[nodiscard]] Status RetireView(bool resumed)
    {
        Touches.Reset();
        const auto state = Loop.SetState(resumed, false, false, [this](std::uint64_t generation)
                                         { return Graphics->RetireDrawable(generation); });
        if (state)
        {
            SurfaceView = nil;
            SurfaceLayer = nil;
        }
        return state;
    }

    [[nodiscard]] Status Stop()
    {
        if (Graphics)
        {
            Graphics->GetSurface().BindRequests(nullptr);
        }
        Inputs.BeginStop();
        const auto retired = Entry ? Entry->FinishWorld() : Status{};
        const auto closed = Graphics ? Graphics->Close() : Status{};
        Graphics.reset();
        Renderer.Release();
        if (Entry)
        {
            Entry->Stop();
            Entry.Release();
        }
        Inputs.FinishStop();
#ifdef PG_PROJECT_STAGE_STARTUP
        Stage.reset();
#endif
        const auto stopped = Host.GetState() == engine::HostState::kReady ? project::CloseProjectHost(Host) : Status{};
        if (!retired)
        {
            return retired;
        }
        return closed ? stopped : closed;
    }

private:
    engine::EngineHost Host;
#ifdef PG_PROJECT_STAGE_STARTUP
    std::optional<project::StageSession> Stage;
#endif
    app::detail::MobileInputSession Inputs;
    IOSFrameLoop Loop{Inputs};
    window::ios::TouchStream Touches;
    module::ScopeBorrow<app::GameEntry> Entry;
    module::ScopeBorrow<renderer::RendererSession> Renderer;
    std::optional<GraphicsApplication> Graphics;
    // 退役或关闭 Renderer 之前保留原生借用对应的对象。
    UIView* SurfaceView{};
    CAMetalLayer* SurfaceLayer{};
    renderer::PixelSize SurfaceSize{};
};
} // namespace

@class PanguMetalView;

@protocol PanguMetalViewDelegate <NSObject>
- (void)metalViewChanged:(PanguMetalView*)view;
- (void)metalViewControllerDidLayout;
- (void)metalView:(PanguMetalView*)view touches:(NSSet<UITouch*>*)touches phase:(Phase)phase;
@end

@interface PanguMetalView : UIView
{
    __weak id<PanguMetalViewDelegate> EventDelegate;
}
@property(nonatomic, weak) id<PanguMetalViewDelegate> eventDelegate;
@end

@implementation PanguMetalView
@synthesize eventDelegate = EventDelegate;

+ (Class)layerClass
{
    return CAMetalLayer.class;
}

- (instancetype)initWithFrame:(CGRect)frame
{
    self = [super initWithFrame:frame];
    if (self != nil)
    {
        self.multipleTouchEnabled = YES;
        CAMetalLayer* const layer = (CAMetalLayer*)self.layer;
        layer.device = MTLCreateSystemDefaultDevice();
    }
    return self;
}

- (void)didMoveToWindow
{
    [super didMoveToWindow];
    [self.eventDelegate metalViewChanged:self];
}

- (void)layoutSubviews
{
    [super layoutSubviews];
    [self.eventDelegate metalViewChanged:self];
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    [self.eventDelegate metalView:self touches:touches phase:Phase::kStart];
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    [self.eventDelegate metalView:self touches:touches phase:Phase::kMove];
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    [self.eventDelegate metalView:self touches:touches phase:Phase::kEnd];
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event
{
    [self.eventDelegate metalView:self touches:touches phase:Phase::kCancel];
}
@end

@interface PanguMetalViewController : UIViewController
{
    __weak id<PanguMetalViewDelegate> EventDelegate;
}
@property(nonatomic, weak) id<PanguMetalViewDelegate> eventDelegate;
@end

@implementation PanguMetalViewController
@synthesize eventDelegate = EventDelegate;

- (void)viewDidLayoutSubviews
{
    [super viewDidLayoutSubviews];
    [self.eventDelegate metalViewControllerDidLayout];
}
@end

@interface PanguIOSAppDelegate : UIResponder <UIApplicationDelegate, PanguMetalViewDelegate>
@property(nonatomic, strong) UIWindow* window;
@end

@implementation PanguIOSAppDelegate
{
    std::optional<IOSGame> Game;
    CADisplayLink* DisplayLink;
    PanguMetalViewController* Controller;
    PanguMetalView* View;
    std::uint64_t DisplayGeneration;
    bool Active;
}
@synthesize window = Window;

- (void)stopGame
{
    [DisplayLink invalidate];
    DisplayLink = nil;
    DisplayGeneration = 0;
    View.eventDelegate = nil;
    Controller.eventDelegate = nil;
    [NSNotificationCenter.defaultCenter removeObserver:self];
    if (Game)
    {
        if (Game->Generation() != 0)
        {
            pg::app::detail::GraphicsExitCode(Game->RetireView(false));
        }
        pg::app::detail::GraphicsExitCode(Game->Stop());
        Game.reset();
    }
}

- (void)updateView
{
    if (!Game)
    {
        return;
    }
    UIView* const root = Controller.viewIfLoaded;
    if (View != root)
    {
        View.eventDelegate = nil;
        View = [root isKindOfClass:PanguMetalView.class] ? (PanguMetalView*)root : nil;
        View.eventDelegate = self;
    }
    const auto state = Game->UpdateView(View, Active, View.window.isKeyWindow);
    if (!state)
    {
        pg::app::detail::GraphicsExitCode(state);
        [self stopGame];
        return;
    }
    const auto generation = Game->Generation();
    if (DisplayGeneration == generation)
    {
        return;
    }
    [DisplayLink invalidate];
    DisplayLink = nil;
    DisplayGeneration = generation;
    if (generation != 0)
    {
        DisplayLink = [CADisplayLink displayLinkWithTarget:self selector:@selector(drawFrame:)];
        [DisplayLink addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
    }
}

- (void)metalViewChanged:(PanguMetalView*)view
{
    if (view == View)
    {
        [self updateView];
    }
}

- (void)metalViewControllerDidLayout
{
    [self updateView];
}

- (void)keyWindowChanged:(NSNotification*)notification
{
    [self updateView];
}

- (void)metalView:(PanguMetalView*)view touches:(NSSet<UITouch*>*)touches phase:(Phase)phase
{
    if (!Game || view != View || view != Controller.viewIfLoaded || !Game->IsCurrentView(view))
    {
        return;
    }
    const auto generation = Game->Generation();
    const auto origin = view.bounds.origin;
    for (UITouch* touch in touches)
    {
        if (touch.type != UITouchTypeDirect)
        {
            continue;
        }
        const auto point = [touch locationInView:view];
        const auto status =
            Game->Receive(generation, (__bridge const void*)touch, phase, static_cast<float>(point.x - origin.x),
                          static_cast<float>(point.y - origin.y));
        if (!status)
        {
            pg::app::detail::GraphicsExitCode(status);
            [self stopGame];
            return;
        }
    }
}

- (BOOL)application:(UIApplication*)application didFinishLaunchingWithOptions:(NSDictionary*)options
{
    self.window = [[UIWindow alloc] initWithFrame:CGRectZero];
    self.window.frame = self.window.screen.bounds;
    Controller = [[PanguMetalViewController alloc] init];
    View = [[PanguMetalView alloc] initWithFrame:self.window.bounds];
    Controller.view = View;
    View.contentScaleFactor = self.window.screen.scale;
    self.window.rootViewController = Controller;
    [self.window makeKeyAndVisible];
    if (const auto started = Game.emplace().Start(); !started)
    {
        pg::app::detail::GraphicsExitCode(started);
        [self stopGame];
        return NO;
    }
    View.eventDelegate = self;
    Controller.eventDelegate = self;
    NSNotificationCenter* const notifications = NSNotificationCenter.defaultCenter;
    [notifications addObserver:self
                      selector:@selector(keyWindowChanged:)
                          name:UIWindowDidBecomeKeyNotification
                        object:nil];
    [notifications addObserver:self
                      selector:@selector(keyWindowChanged:)
                          name:UIWindowDidResignKeyNotification
                        object:nil];
    [self updateView];
    return Game.has_value();
}

- (void)drawFrame:(CADisplayLink*)sender
{
    if (sender != DisplayLink || !Game || DisplayGeneration != Game->Generation())
    {
        return;
    }
    const auto generation = DisplayGeneration;
    [self updateView];
    if (sender != DisplayLink || !Game || generation != Game->Generation())
    {
        return;
    }
    const auto frame = Game->Frame(View, generation);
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
    Active = true;
    [self updateView];
}

- (void)applicationWillResignActive:(UIApplication*)application
{
    Active = false;
    [self updateView];
}

- (void)applicationDidEnterBackground:(UIApplication*)application
{
    Active = false;
    [self updateView];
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
