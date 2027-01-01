#include "../Renderer/Acceptance/MacWindowObserver.h"

#include <CommonCrypto/CommonDigest.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <iostream>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace
{
using namespace pg::test::mac;

bool EvidenceAccepted(id input, NSString* label, NSArray<NSString*>* checks);
bool TestEvidenceFiles(NSString* directory);
bool TestPadReconnect();

int TestOwnership(NSString* evidence)
{
    constexpr Window kTarget{.Pid = 213, .Id = 31};
    constexpr Window kSameTitleOtherProcess{.Pid = 214, .Id = 32};
    const auto check = [](std::string_view name, Rejection actual, Rejection expected)
    {
        std::println("{}: {}", name, actual == expected ? "verified" : "incorrect result");
        return actual == expected;
    };
    const auto future = Clock::now() + 5s;
    NSString* const dir = [evidence stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
    Child exited;
    if (!FreshDirectory(dir) || !exited.Start(@"/usr/bin/true", @[], dir, NSProcessInfo.processInfo.environment) ||
        !WaitUntil(future, [&] { return !exited.Running(); }) || !exited.ExitedNormally())
    {
        return Fail("could not verify exit of the owned child");
    }
    bool correct = true;
    correct &= check("owned foreground window", Confirm(true, true, kTarget.Pid, kTarget, kTarget, kTarget.Pid, true),
                     Rejection::kNone);
    correct &= check("wrong PID", Confirm(true, true, 215, kTarget, kTarget, kTarget.Pid, true), Rejection::kOwnership);
    correct &= check("same-title decoy", Confirm(true, true, kTarget.Pid, kTarget, kSameTitleOtherProcess, 214, true),
                     Rejection::kOwnership);
    correct &= check("wrong window from same PID",
                     Confirm(true, true, kTarget.Pid, kTarget, {.Pid = kTarget.Pid, .Id = 32}, kTarget.Pid, true),
                     Rejection::kOwnership);
    correct &=
        check("owned child exited", Confirm(true, exited.Running(), exited.Pid(), kTarget, kTarget, kTarget.Pid, true),
              Rejection::kExited);
    correct &=
        check("foreground lost", Confirm(true, true, kTarget.Pid, kTarget, kTarget, 214, true), Rejection::kFocus);
    correct &= check("focused window lost", Confirm(true, true, kTarget.Pid, kTarget, kTarget, kTarget.Pid, false),
                     Rejection::kFocus);
    correct &= check("permission denied", Confirm(false, true, kTarget.Pid, kTarget, kTarget, kTarget.Pid, true),
                     Rejection::kPermission);
    correct &= check("capture of current request", ConfirmCapture(2, 2, future), Rejection::kNone);
    correct &= check("stale screenshot", ConfirmCapture(2, 1, future), Rejection::kStale);
    correct &= check("capture timeout", ConfirmCapture(2, 2, Clock::now()), Rejection::kTimeout);
    correct &= check("focus lost and regained during capture", ConfirmCapture(2, 2, future, false), Rejection::kFocus);
    const auto native = [](pid_t owner, CGWindowID window)
    {
        return @{
            (__bridge NSString*)kCGWindowOwnerPID : [NSNumber numberWithInt:owner],
            (__bridge NSString*)kCGWindowNumber : [NSNumber numberWithUnsignedInt:window],
            (__bridge NSString*)kCGWindowLayer : @0,
            (__bridge NSString*)kCGWindowName : @"Same title",
            (__bridge NSString*)
            kCGWindowBounds : CFBridgingRelease(CGRectCreateDictionaryRepresentation(CGRectMake(0, 0, 800, 600))),
        };
    };
    NSDictionary* const owned = native(kTarget.Pid, kTarget.Id);
    NSDictionary* const decoy = native(kSameTitleOtherProcess.Pid, kSameTitleOtherProcess.Id);
    NSDictionary* const overlapping = native(kTarget.Pid, kSameTitleOtherProcess.Id);
    correct &= check("native selection rejects same-title other PID",
                     MatchWindow(@[ decoy, owned ], kTarget.Pid, @"Same title", kTarget.Id).Id == kTarget.Id
                         ? Rejection::kNone
                         : Rejection::kOwnership,
                     Rejection::kNone);
    correct &= check("native selection rejects overlapping same PID and title",
                     MatchWindow(@[ owned, overlapping ], kTarget.Pid, @"Same title", kTarget.Id).Id == 0
                         ? Rejection::kOwnership
                         : Rejection::kNone,
                     Rejection::kOwnership);
    const bool valid = EvidenceAccepted(
        @{
            @"checkpoint" : @"pad-first",
            @"result" : @"pass",
            @"checks" : @{@"press" : @{@"source" : @"physical", @"observed" : @"door moved"}}
        },
        @"pad-first", @[ @"press" ]);
    const bool arbitrary = EvidenceAccepted(@"OK", @"pad-first", @[ @"press" ]);
    const bool synthetic = EvidenceAccepted(
        @{
            @"checkpoint" : @"pad-first",
            @"result" : @"pass",
            @"checks" : @{@"press" : @{@"source" : @"synthetic", @"observed" : @"door moved"}}
        },
        @"pad-first", @[ @"press" ]);
    std::println("structured checkpoint validation: {}", valid && !arbitrary && !synthetic ? "verified" : "failed");
    correct &= valid && !arbitrary && !synthetic;
    correct &= TestEvidenceFiles(dir);
    correct &= TestPadReconnect();
    return correct ? EXIT_SUCCESS : EXIT_FAILURE;
}

bool EvidenceAccepted(id input, NSString* label, NSArray<NSString*>* checks)
{
    if ([input isKindOfClass:NSDictionary.class] == NO)
    {
        return false;
    }
    NSDictionary* const record = input;
    if ([label isEqual:record[@"checkpoint"]] == NO || [@"pass" isEqual:record[@"result"]] == NO ||
        [record[@"checks"] isKindOfClass:NSDictionary.class] == NO)
    {
        return false;
    }
    for (NSString* check in checks)
    {
        NSDictionary* const observation = record[@"checks"][check];
        if ([observation isKindOfClass:NSDictionary.class] == NO ||
            [observation[@"observed"] isKindOfClass:NSString.class] == NO)
        {
            return false;
        }
        NSString* const detail = observation[@"observed"];
        const id source = observation[@"source"];
        if ([detail stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length == 0 ||
            source == nil || [@[ @"physical", @"synthetic", @"visual" ] containsObject:source] == NO ||
            ([label hasPrefix:@"pad-"] == YES && [@"physical" isEqual:source] == NO))
        {
            return false;
        }
    }
    return true;
}

struct ImageDigest
{
    std::size_t Width{};
    std::size_t Height{};
    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> Bytes{};

    bool operator==(const ImageDigest&) const = default;
};

std::optional<ImageDigest> PngDigest(NSString* path)
{
    const CFHandle<CGImageSourceRef> source{
        CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], nullptr)};
    if (!source || CGImageSourceGetCount(source.get()) != 1 ||
        CGImageSourceGetStatus(source.get()) != kCGImageStatusComplete)
    {
        return std::nullopt;
    }
    const auto* const type = CGImageSourceGetType(source.get());
    if (type == nullptr || CFEqual(type, CFSTR("public.png")) == 0U)
    {
        return std::nullopt;
    }
    const CFHandle<CGImageRef> image{CGImageSourceCreateImageAtIndex(source.get(), 0, nullptr)};
    if (!image)
    {
        return std::nullopt;
    }
    const CFHandle<CFDataRef> pixels{CGDataProviderCopyData(CGImageGetDataProvider(image.get()))};
    if (!pixels || CFDataGetLength(pixels.get()) <= 0 ||
        CFDataGetLength(pixels.get()) > std::numeric_limits<CC_LONG>::max())
    {
        return std::nullopt;
    }
    ImageDigest digest{.Width = CGImageGetWidth(image.get()), .Height = CGImageGetHeight(image.get())};
    static_cast<void>(CC_SHA256(CFDataGetBytePtr(pixels.get()), static_cast<CC_LONG>(CFDataGetLength(pixels.get())),
                                digest.Bytes.data()));
    return digest;
}

class CandidateEvidence final
{
public:
    CandidateEvidence(NSString* directory, NSString* checkpoint)
        : Directory(directory)
        , Filename([NSString stringWithFormat:@"%@-candidate-%@.png", checkpoint, NSUUID.UUID.UUIDString])
    {
        for (NSString* entry in [NSFileManager.defaultManager contentsOfDirectoryAtPath:directory error:nil])
        {
            if ([entry.pathExtension isEqualToString:@"png"] == YES)
            {
                if (const auto digest = PngDigest([directory stringByAppendingPathComponent:entry]))
                {
                    PriorImages.push_back(*digest);
                }
            }
        }
        Issued = NSDate.date;
    }

    [[nodiscard]] NSString* Name() const { return Filename; }
    [[nodiscard]] bool Accept(NSString* artifact) const
    {
        if ([Filename isEqualToString:artifact] == NO)
        {
            return false;
        }
        NSString* const path = [Directory stringByAppendingPathComponent:Filename];
        NSDictionary* const attributes = [NSFileManager.defaultManager attributesOfItemAtPath:path error:nil];
        NSDate* const created = attributes[NSFileCreationDate];
        NSDate* const modified = attributes[NSFileModificationDate];
        if ([NSFileTypeRegular isEqual:attributes[NSFileType]] == NO || created == nil || modified == nil ||
            [created compare:Issued] == NSOrderedAscending || [modified compare:Issued] == NSOrderedAscending)
        {
            return false;
        }
        const auto digest = PngDigest(path);
        return digest && std::ranges::find(PriorImages, *digest) == PriorImages.end();
    }

private:
    NSString* Directory;
    NSString* Filename;
    NSDate* Issued = nil;
    std::vector<ImageDigest> PriorImages;
};

bool TestEvidenceFiles(NSString* directory)
{
    const CFHandle<CGColorSpaceRef> colorSpace{CGColorSpaceCreateDeviceRGB()};
    const CFHandle<CGContextRef> context{
        CGBitmapContextCreate(nullptr, 2, 2, 8, 8, colorSpace.get(), kCGImageAlphaPremultipliedLast)};
    if (!context)
    {
        return false;
    }
    const CGRect square = CGRectMake(0, 0, 2, 2);
    CGContextSetRGBFillColor(context.get(), 0.2, 0.4, 0.6, 1);
    CGContextFillRect(context.get(), square);
    const CFHandle<CGImageRef> prior{CGBitmapContextCreateImage(context.get())};
    NSString* const priorPath = [directory stringByAppendingPathComponent:@"prior.png"];
    if (!PublishPng(prior.get(), priorPath, [] { return true; }))
    {
        return false;
    }
    unsigned validations = 0;
    NSString* const rejectedPath = [directory stringByAppendingPathComponent:@"rejected.png"];
    const bool rejected = !PublishPng(prior.get(), rejectedPath, [&] { return ++validations == 1; }) &&
                          validations == 2 && [NSFileManager.defaultManager fileExistsAtPath:rejectedPath] == NO;

    const CandidateEvidence candidate{directory, @"ime-preedit"};
    NSString* const path = [directory stringByAppendingPathComponent:candidate.Name()];
    NSFileManager* const files = NSFileManager.defaultManager;
    const bool wrongName = !candidate.Accept(@"prior.png") && !candidate.Accept(@"ime-preedit.template.json");
    const bool notPng = [files createFileAtPath:path
                                       contents:[@"{}" dataUsingEncoding:NSUTF8StringEncoding]
                                     attributes:nil] == YES &&
                        !candidate.Accept(candidate.Name()) && [files removeItemAtPath:path error:nil] == YES;
    const bool recycled = [[NSData dataWithContentsOfFile:priorPath] writeToFile:path
                                                                         options:NSDataWritingWithoutOverwriting
                                                                           error:nil] == YES &&
                          !candidate.Accept(candidate.Name()) && [files removeItemAtPath:path error:nil] == YES;
    CGContextSetRGBFillColor(context.get(), 0.6, 0.4, 0.2, 1);
    CGContextFillRect(context.get(), square);
    const CFHandle<CGImageRef> fresh{CGBitmapContextCreateImage(context.get())};
    const bool accepted = PublishPng(fresh.get(), path, [] { return true; }) && candidate.Accept(candidate.Name());
    const bool stale = [files setAttributes:@{NSFileModificationDate : [NSDate dateWithTimeIntervalSinceNow:-60]}
                               ofItemAtPath:path
                                      error:nil] == YES &&
                       !candidate.Accept(candidate.Name());
    std::println("PNG publication rechecked after staging: {}", rejected ? "verified" : "failed");
    const bool validated = wrongName && notPng && recycled && accepted && stale;
    std::println("candidate PNG challenge, content and replay controls: {}", validated ? "verified" : "failed");
    return rejected && validated;
}

bool ReadEvidence(const Child& child, NSString* directory, NSString* label, NSArray<NSString*>* checks, bool expectExit,
                  const CaptureFocus* focus = nullptr)
{
    NSString* const name = [directory stringByAppendingPathComponent:label];
    NSString* const report = [name stringByAppendingString:@".json"];
    NSString* const form = [name stringByAppendingString:@".template.json"];
    const auto candidate = [checks containsObject:@"candidate_evidence"] == YES
                               ? std::make_unique<CandidateEvidence>(directory, label)
                               : nullptr;
    NSMutableDictionary* const observations = [NSMutableDictionary dictionary];
    for (NSString* check in checks)
    {
        NSString* const expected =
            candidate && [check isEqualToString:@"candidate_evidence"] == YES ? candidate->Name() : @"";
        observations[check] = @{@"source" : @"", @"observed" : expected};
    }
    NSData* const templateData =
        [NSJSONSerialization dataWithJSONObject:@{@"checkpoint" : label, @"result" : @"", @"checks" : observations}
                                        options:NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys
                                          error:nil];
    if ([templateData writeToFile:form options:NSDataWritingWithoutOverwriting error:nil] == NO)
    {
        return false;
    }
    std::println("用独立终端填写 {}，通过同目录中的原子重命名提交 {}。"
                 "输入来源填写 physical、synthetic 或 visual，结果填写 pass 或 fail。",
                 form.UTF8String, report.UTF8String);
    if (candidate)
    {
        std::println("在本检查点目录中保存本次候选画面的 PNG，文件名为 {}。", candidate->Name().UTF8String);
    }
    std::fflush(stdout);
    NSData* data = nil;
    const bool received = WaitUntil(Clock::now() + 120s,
                                    [&]
                                    {
                                        data = [NSData dataWithContentsOfFile:report];
                                        return data != nil || (!expectExit && !child.Running()) ||
                                               (focus != nullptr && !focus->Unchanged());
                                    });
    const id record = data == nil ? nil : [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    if (!received || (focus != nullptr && !focus->Unchanged()) || !EvidenceAccepted(record, label, checks))
    {
        std::println(stderr, "Incomplete, timed out or failed checkpoint: {}", label.UTF8String);
        return false;
    }
    if (candidate && !candidate->Accept(record[@"checks"][@"candidate_evidence"][@"observed"]))
    {
        std::println(stderr, "Candidate evidence must be a fresh PNG issued for this preedit checkpoint");
        return false;
    }
    return true;
}

class EditorRun final
{
public:
    explicit EditorRun(NSString* evidence)
        : Directory(evidence)
    {
    }

    bool Start(NSString* executable, NSString* project, NSString* home) API_AVAILABLE(macos(14.0))
    {
        NSMutableDictionary* const environment = [NSProcessInfo.processInfo.environment mutableCopy];
        environment[@"HOME"] = home;
        environment[@"CFFIXED_USER_HOME"] = home;
        environment[@"PANGU_EDITOR_LAYOUT_PATH"] = [home stringByAppendingPathComponent:@"layout.ini"];
        environment[@"PANGU_TRACE_MAC_GAMEPAD"] = @"1";
        return FreshDirectory(Directory) &&
               Product.Start(executable, @[ @"--project", project, @"--edit-scene", @"/Game/Scenes/origin.scene" ],
                             Directory, environment) &&
               View.Bind(Title);
    }

    bool Record(NSString* label, std::string_view instructions, NSArray<NSString*>* checks, CGFloat* scale = nullptr)
        API_AVAILABLE(macos(14.0))
    {
        if (!View.Bind(Title))
        {
            return false;
        }
        std::println("\n{}\n{}\n提交记录前保持 Editor 及目标控件处于当前状态。", label.UTF8String, instructions);
        std::fflush(stdout);
        const bool transient = [label hasSuffix:@"-capture"] == YES || [label isEqualToString:@"ime-preedit"] == YES;
        const auto focus = transient ? std::make_unique<CaptureFocus>(Product.Pid()) : nullptr;
        if ((focus && !focus->Unchanged()) || !ReadEvidence(Product, Directory, label, checks, false, focus.get()))
        {
            return false;
        }
        const auto frame = View.Capture(Title);
        if (!SaveFrame(Product, Title, frame, Directory, label, focus.get()))
        {
            return false;
        }
        if (scale != nullptr)
        {
            *scale = frame.Scale;
        }
        return true;
    }

    bool Close() API_AVAILABLE(macos(14.0))
    {
        if (!View.Bind(Title) || !SaveFrame(Product, Title, View.Capture(Title), Directory, @"before-close"))
        {
            return false;
        }
        std::println("\n在已确认的 Editor 窗口用 Cmd+Q 正常退出，记录退出动作。");
        std::fflush(stdout);
        return ReadEvidence(Product, Directory, @"normal-exit", @[ @"close_action" ], true) &&
               WaitUntil(Clock::now() + 15s, [&] { return !Product.Running(); }) && Product.ExitedNormally();
    }

    [[nodiscard]] NSString* Log() const { return Product.ReadLog(); }

private:
    NSString* const Title = @"Pangu Scene Editor";
    NSString* Directory;
    Child Product;
    Observer View{Product};
};

// 把目标父路径暂时换成普通文件，仅在隔离项目制造实际写入失败。
class BlockSave final
{
public:
    explicit BlockSave(NSString* scene)
        : Scenes([scene stringByDeletingLastPathComponent])
        , Backup([Scenes stringByAppendingString:@".held-for-save-failure"])
    {
    }

    BlockSave(const BlockSave&) = delete;
    BlockSave& operator=(const BlockSave&) = delete;
    BlockSave(BlockSave&&) = delete;
    BlockSave& operator=(BlockSave&&) = delete;

    ~BlockSave()
    {
        if (Moved)
        {
            static_cast<void>(Restore());
        }
    }

    bool Apply()
    {
        NSFileManager* const files = NSFileManager.defaultManager;
        Moved = [files moveItemAtPath:Scenes toPath:Backup error:nil] == YES;
        Blocked = Moved && [files createFileAtPath:Scenes contents:[NSData data] attributes:nil] == YES;
        return Blocked;
    }

    bool Restore()
    {
        NSFileManager* const files = NSFileManager.defaultManager;
        if (Blocked && [files removeItemAtPath:Scenes error:nil] == NO)
        {
            return false;
        }
        Blocked = false;
        if (!Moved)
        {
            return true;
        }
        Moved = [files moveItemAtPath:Backup toPath:Scenes error:nil] == NO;
        return !Moved;
    }

    [[nodiscard]] NSData* OriginalScene(NSString* scene) const
    {
        return [NSData dataWithContentsOfFile:[Backup stringByAppendingPathComponent:scene.lastPathComponent]];
    }

private:
    NSString* Scenes;
    NSString* Backup;
    bool Moved{};
    bool Blocked{};
};

bool DoorAt(NSData* bytes, double x)
{
    if (bytes == nil)
    {
        return false;
    }
    NSDictionary* const scene = [NSJSONSerialization JSONObjectWithData:bytes options:0 error:nil];
    for (NSDictionary* node in scene[@"nodes"])
    {
        if ([node[@"id"] isEqualToString:@"00000000000000000000000000001003"] == NO)
        {
            continue;
        }
        for (NSDictionary* component in node[@"components"])
        {
            if ([component[@"id"] isEqualToString:@"70672e7363656e650000000000000001"] == NO)
            {
                continue;
            }
            NSDictionary* const values = [component[@"fields"] firstObject];
            NSString* const matrix = values[@"value"][@"json"];
            if (matrix == nil)
            {
                return false;
            }
            NSArray* const transform =
                [NSJSONSerialization JSONObjectWithData:[matrix dataUsingEncoding:NSUTF8StringEncoding]
                                                options:0
                                                  error:nil];
            return transform.count == 16 && std::abs([transform[12] doubleValue] - x) < 0.0001;
        }
    }
    return false;
}

bool ObserveScale(EditorRun& editor, NSString* capture, NSString* release, bool second, CGFloat& scale)
    API_AVAILABLE(macos(14.0))
{
    return editor.Record(capture,
                         second ? "将 Editor 移到另一种有效倍率的显示器。核对字体、裁剪、视口和命中并保持捕获。"
                                : "核对中文字体、裁剪、视口边缘和命中。点击视口并保持指针捕获。",
                         @[ @"font", @"clip", @"viewport", @"hit", @"capture" ], &scale) &&
           editor.Record(release, "按 Escape，核对指针和光标恢复。",
                         @[ @"escape", @"pointer_restored", @"cursor_restored" ]);
}

enum class PadEventKind : std::uint8_t
{
    kConnect,
    kInput,
    kDisconnect,
};

struct PadEvent
{
    PadEventKind Kind{};
    bool FaceSouth{};
    std::uint64_t Device{};
    std::uint64_t Time{};
    std::string Name;
};

std::optional<PadEvent> ParsePadEvent(std::string_view text)
{
    const auto read = [&text](std::string_view field)
    {
        if (!text.starts_with(field))
        {
            return std::string_view{};
        }
        text.remove_prefix(field.size());
        const auto end = text.find(' ');
        const auto value = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        return value;
    };
    constexpr std::array kKinds{
        std::pair{"connect", PadEventKind::kConnect},
        std::pair{"input", PadEventKind::kInput},
        std::pair{"disconnect", PadEventKind::kDisconnect},
    };
    const auto kind = read("mac-gamepad-raw kind=");
    const auto* const found = std::ranges::find_if(kKinds, [&](const auto& entry) { return kind == entry.first; });
    const auto button = read("face-south=");
    const auto id = read("device=");
    const auto timestamp = read("t-us=");
    const auto nameField = text.find(" name=");
    const auto name = nameField == std::string_view::npos ? text : text.substr(nameField + 1);
    if (found == kKinds.end() || (button != "0" && button != "1") || id.empty() || timestamp.empty() ||
        !name.starts_with("name="))
    {
        return std::nullopt;
    }
    PadEvent result{.Kind = found->second, .FaceSouth = button == "1", .Name = std::string{name.substr(5)}};
    const auto* const deviceEnd = std::to_address(id.end());
    const auto* const timeEnd = std::to_address(timestamp.end());
    if (std::from_chars(std::to_address(id.begin()), deviceEnd, result.Device).ptr != deviceEnd || result.Device == 0 ||
        std::from_chars(std::to_address(timestamp.begin()), timeEnd, result.Time).ptr != timeEnd || result.Time == 0)
    {
        return std::nullopt;
    }
    return result;
}

std::optional<std::vector<PadEvent>> PadEvents(NSString* log, NSUInteger start)
{
    if (log == nil || log.length < start)
    {
        return std::nullopt;
    }
    std::vector<PadEvent> events;
    for (NSString* line in [[log substringFromIndex:start] componentsSeparatedByString:@"\n"])
    {
        if ([line hasPrefix:@"mac-gamepad-raw "] == YES)
        {
            const char* const bytes = line.UTF8String;
            auto event = bytes != nullptr ? ParsePadEvent(bytes) : std::nullopt;
            if (!event)
            {
                return std::nullopt;
            }
            events.push_back(std::move(*event));
        }
    }
    return events;
}

bool AllInputFrom(std::span<const PadEvent> events, std::uint64_t device)
{
    return std::ranges::all_of(events, [device](const PadEvent& event)
                               { return event.Kind == PadEventKind::kInput && event.Device == device; });
}

struct PadReconnection
{
    PadEvent Connection;
    std::optional<PadEvent> Held;
};

std::optional<PadReconnection> CheckReconnect(std::span<const PadEvent> events, const PadEvent& previous, bool held)
{
    const auto departure =
        std::ranges::find_if(events, [](const PadEvent& event) { return event.Kind == PadEventKind::kDisconnect; });
    if (departure == events.end() || departure->Device != previous.Device || departure->Time < previous.Time ||
        !AllInputFrom(std::span{events.begin(), departure}, previous.Device))
    {
        return std::nullopt;
    }
    const auto arrival = std::next(departure);
    if (arrival == events.end() || arrival->Kind != PadEventKind::kConnect || arrival->Device <= previous.Device ||
        arrival->Name != previous.Name || arrival->Time < departure->Time)
    {
        return std::nullopt;
    }
    const std::span updates{std::next(arrival), events.end()};
    if (!AllInputFrom(updates, arrival->Device))
    {
        return std::nullopt;
    }
    const auto pressed = std::ranges::find_if(updates, &PadEvent::FaceSouth);
    if (!held)
    {
        return !arrival->FaceSouth && pressed == updates.end()
                   ? std::optional{PadReconnection{.Connection = *arrival, .Held = {}}}
                   : std::nullopt;
    }
    if (arrival->FaceSouth)
    {
        return PadReconnection{.Connection = *arrival, .Held = *arrival};
    }
    if (pressed == updates.end() || pressed->Time < arrival->Time)
    {
        return std::nullopt;
    }
    return PadReconnection{.Connection = *arrival, .Held = *pressed};
}

bool TestPadReconnect()
{
    const PadEvent previous{.Kind = PadEventKind::kConnect, .Device = 1, .Time = 1, .Name = "Fixture"};
    NSString* const normal = @"mac-gamepad-raw kind=disconnect face-south=0 device=1 t-us=10 name=\n"
                              "mac-gamepad-raw kind=connect face-south=0 device=2 t-us=20 name=Fixture\n";
    NSString* const pressed = @"mac-gamepad-raw kind=input face-south=1 device=2 t-us=30 name=Fixture\n";
    const auto empty = PadEvents(normal, 0);
    const auto late = PadEvents([normal stringByAppendingString:pressed], 0);
    const auto early = PadEvents([normal stringByReplacingOccurrencesOfString:@"connect face-south=0 device=2"
                                                                   withString:@"connect face-south=1 device=2"],
                                 0);
    const auto otherDevice =
        PadEvents([normal stringByAppendingString:[pressed stringByReplacingOccurrencesOfString:@"device=2"
                                                                                     withString:@"device=3"]],
                  0);
    const auto otherModel =
        PadEvents([normal stringByReplacingOccurrencesOfString:@"name=Fixture" withString:@"name=Other"], 0);
    const auto wrongOrder = PadEvents([pressed stringByAppendingString:normal], 0);
    const bool good = empty && late && early && otherDevice && otherModel && wrongOrder &&
                      CheckReconnect(*empty, previous, false).has_value() && !CheckReconnect(*empty, previous, true) &&
                      !CheckReconnect(*late, previous, false) && CheckReconnect(*early, previous, true).has_value() &&
                      CheckReconnect(*late, previous, true).has_value() &&
                      !CheckReconnect(*otherDevice, previous, true) && !CheckReconnect(*otherModel, previous, false) &&
                      !CheckReconnect(*wrongOrder, previous, true);
    std::println("gamepad reconnect order, same device and delayed FaceSouth: {}", good ? "verified" : "failed");
    return good;
}

bool ObservePhysicalPad(EditorRun& editor) API_AVAILABLE(macos(14.0))
{
    if (!editor.Record(@"pad-neutral",
                       "进入 Play 后仅接入待验实体手柄，手离按钮，确认门静止。等此检查点截图再进行首次按下。",
                       @[ @"vendor", @"model", @"connection", @"neutral_door", @"neutral_raw" ]))
    {
        return false;
    }
    NSString* const neutral = editor.Log();
    const auto baseline = PadEvents(neutral, 0);
    if (!baseline || baseline->empty() || baseline->front().Kind != PadEventKind::kConnect ||
        baseline->front().Name.empty() || !AllInputFrom(std::span{*baseline}.subspan(1), baseline->front().Device) ||
        std::ranges::any_of(*baseline, &PadEvent::FaceSouth) ||
        !editor.Record(@"pad-first", "保持视口焦点，首次按下 FaceSouth。记录原始事件和门的位置变化。",
                       @[ @"first_press_raw", @"first_press_door" ]))
    {
        return false;
    }
    NSString* const first = editor.Log();
    const auto press = PadEvents(first, neutral.length);
    if (!press || !AllInputFrom(*press, baseline->front().Device) ||
        !std::ranges::any_of(*press, &PadEvent::FaceSouth) ||
        !editor.Record(@"pad-normal-reconnect",
                       "松开按钮，断开同一手柄，再在不按按钮的状态下连回。"
                       "记录连接事件和门的状态。",
                       @[ @"disconnect_raw", @"reconnect_raw", @"reconnect_door" ]))
    {
        return false;
    }
    NSString* const normalLog = editor.Log();
    const auto normalEvents = PadEvents(normalLog, first.length);
    const auto normal = normalEvents ? CheckReconnect(*normalEvents, baseline->front(), false) : std::nullopt;
    if (!normal || !editor.Record(@"pad-held-reconnect",
                                  "断开同一手柄并按住 FaceSouth 重连。记录原始事件和门是否移动。"
                                  "若先报告中性，等按住状态上报后再提交记录。",
                                  @[ @"held_reconnect_raw", @"held_reconnect_door" ]))
    {
        return false;
    }
    NSString* const heldLog = editor.Log();
    const auto heldEvents = PadEvents(heldLog, normalLog.length);
    const auto held = heldEvents ? CheckReconnect(*heldEvents, normal->Connection, true) : std::nullopt;
    if (!held)
    {
        return false;
    }
    std::println("GameController reconnect: baseline-device={} neutral-device={} held-device={} connect-t-us={} "
                 "first-held-t-us={}",
                 baseline->front().Device, normal->Connection.Device, held->Connection.Device, held->Connection.Time,
                 held->Held->Time);
    return editor.Record(@"pad-controls",
                         "核对双摇杆方向、死区及扳机中间行程和迟滞。验证面板持焦时门不动，重获焦不补按。"
                         "记录 Windows 和 Linux 的厂牌证据路径。",
                         @[
                             @"sticks", @"dead_zones", @"triggers", @"hysteresis", @"panel_focus", @"focus_regain",
                             @"windows_vendor_evidence", @"linux_vendor_evidence"
                         ]);
}
bool InspectEditor(NSArray<NSString*>* args) API_AVAILABLE(macos(14.0))
{
    NSString* const executable = args[1];
    NSString* const project = args[2];
    NSString* const home = args[3];
    NSString* const evidence = args[4];
    // 保存故障只允许在 CMake 创建的隔离工作区触发。
    const auto resolve = [](NSString* path) { return path.stringByResolvingSymlinksInPath; };
    NSString* const root = resolve(evidence);
    if ([resolve(project) isEqualToString:[root stringByAppendingPathComponent:@"Project/Project.toml"]] == NO ||
        [resolve(home) isEqualToString:[root stringByAppendingPathComponent:@"Home"]] == NO ||
        [NSFileManager.defaultManager fileExistsAtPath:[root stringByAppendingPathComponent:@".pangu-test-run"]] == NO)
    {
        return false;
    }
    NSString* const source = project.stringByDeletingLastPathComponent;
    NSString* const scene = [source stringByAppendingPathComponent:@"Assets/Scenes/origin.scene"];
    const auto read = [&] { return [NSData dataWithContentsOfFile:scene]; };
    NSData* const original = read();
    EditorRun editor{[evidence stringByAppendingPathComponent:@"Editor"]};
    CGFloat initialScale = 0;
    CGFloat secondScale = 0;
    if (!DoorAt(original, 0.45) || !editor.Start(executable, project, home) ||
        !editor.Record(@"initial", "核对 OriginGame 同屏 UI、固定左参照物与右侧门，记录二者相对视口的位置。",
                       @[ @"ui", @"reference_position", @"door_position" ]) ||
        !editor.Record(@"dock", "拖拽 Inspector 标签到其他停靠区，记录目标、结果与操作方式。", @[ @"dock_target" ]) ||
        !editor.Record(@"undo",
                       "在 Inspector 将 SlidingDoor 的 X 改为 0.18，再撤销。核对门回到原位和参照物未移动，"
                       "不要保存。",
                       @[ @"position_after_undo", @"reference_position" ]) ||
        [read() isEqualToData:original] == NO ||
        !editor.Record(@"redo", "重做并保存。核对门移动以及参照物未移动，记录位置。",
                       @[ @"position_after_redo", @"reference_position" ]) ||
        !DoorAt(read(), 0.18))
    {
        return false;
    }
    NSData* const saved = read();
    BlockSave blocker{scene};
    if (!blocker.Apply() ||
        !editor.Record(@"save-error", "把门的 X 改为 0.14 并保存，核对错误提示。关闭提示，保留编辑和窗口。",
                       @[ @"save_error", @"unsaved_edit" ]) ||
        [blocker.OriginalScene(scene) isEqualToData:saved] == NO ||
        [editor.Log() containsString:@"Scene save failed [/Game/scenes/origin.scene]"] == NO || !blocker.Restore() ||
        !editor.Record(@"save-repair", "路径已恢复。再次保存，核对无错误并保留 X=0.14。", @[ @"saved_position" ]) ||
        !DoorAt(read(), 0.14))
    {
        return false;
    }
    NSData* const repaired = read();
    if (!editor.Record(@"play",
                       "点击 Play，在视口驱动门打开、释放、中途反向。记录门和固定参照物的位置及输入来源。"
                       "固定步的 PressCount、Held、方向与变换以 DoorParity 的任务 9 基准为准。",
                       @[ @"open", @"release", @"reverse", @"reference_position" ]) ||
        !editor.Record(@"stop", "点击 Stop，核对作者门的位置、固定参照物和指针恢复。",
                       @[ @"authoring_position", @"reference_position", @"pointer_restored" ]) ||
        [read() isEqualToData:repaired] == NO ||
        !ObserveScale(editor, @"scale-a-capture", @"scale-a-release", false, initialScale) ||
        !ObserveScale(editor, @"scale-b-capture", @"scale-b-release", true, secondScale) || initialScale <= 0 ||
        secondScale <= 0 || initialScale == secondScale ||
        !editor.Record(@"ime-preedit",
                       "用系统中文输入法，保持预编辑和候选窗口可见。记录候选相对于插入点的位置和外部画面证据，"
                       "将候选画面的外部证据放到本检查点目录，把文件名填入 candidate_evidence。"
                       "Editor 窗口截图仅包含本进程内容。",
                       @[ @"ime", @"marked_text", @"candidate_position", @"selection", @"candidate_evidence" ]) ||
        !editor.Record(@"ime-commit", "核对提交、取消和快捷键隔离。从另一应用复制中文，切回 Editor 粘贴后提交检查点。",
                       @[ @"commit", @"cancel", @"shortcut_isolation", @"clipboard" ]) ||
        !ObservePhysicalPad(editor) ||
        !editor.Record(@"cancel-close",
                       "Stop 后修改门但不保存，用 Cmd+Q 打开确认，按 Escape 取消。核对仍可编辑且磁盘值未变。"
                       "然后撤销这次编辑，使窗口可以正常关闭。",
                       @[ @"escape_close", @"still_editable" ]) ||
        [read() isEqualToData:repaired] == NO || !editor.Close())
    {
        return false;
    }
    EditorRun reopened{[evidence stringByAppendingPathComponent:@"Reopened"]};
    return reopened.Start(executable, project, home) &&
           reopened.Record(@"reopen", "核对停靠布局、同屏画面、磁盘 X=0.14、门和参照物的位置。",
                           @[ @"layout", @"scene", @"reference_position", @"door_position" ]) &&
           [read() isEqualToData:repaired] == YES && reopened.Close();
}
// 由本观察器创建和回收子进程，Python 通过 stdin 请求单张截图。
int ObserveAssets(NSArray<NSString*>* args) API_AVAILABLE(macos(14.0))
{
    Child child;
    Observer view(child);
    const bool editor = [args[2] isEqualToString:@"editor"] == YES;
    NSString* const title = editor ? @"Pangu Scene Editor" : @"OriginGame";
    NSString* const directory = NSFileManager.defaultManager.currentDirectoryPath;
    if (!child.Start(args[3], [args subarrayWithRange:NSMakeRange(4, args.count - 4)], directory,
                     NSProcessInfo.processInfo.environment) ||
        !view.Bind(title))
    {
        return EXIT_FAILURE;
    }
    const auto respond = [&]
    {
        std::println("{} {}", child.Pid(), view.TargetWindow().Id);
        std::fflush(stdout);
    };
    respond();
    std::string name;
    while (std::getline(std::cin, name))
    {
        if (name.empty() || name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos)
        {
            return EXIT_FAILURE;
        }
        const auto shot = view.Capture(title);
        NSString* const path =
            [directory stringByAppendingPathComponent:[NSString stringWithFormat:@"%s.png", name.c_str()]];
        if (!shot.Image || !PublishPng(shot.Image.get(), path,
                                       [&]
                                       {
                                           return shot.Focus && shot.Focus->Unchanged() &&
                                                  RequireForeground(child, shot.Captured, title) != nullptr;
                                       }))
        {
            return EXIT_FAILURE;
        }
        respond();
    }
    return WaitUntil(Clock::now() + 45s, [&] { return !child.Running(); }) && child.ExitedNormally() ? EXIT_SUCCESS
                                                                                                     : EXIT_FAILURE;
}
} // namespace

int main()
{
    @autoreleasepool
    {
        NSArray<NSString*>* const args = NSProcessInfo.processInfo.arguments;
        if (args.count == 3 && [args[1] isEqualToString:@"--test-ownership"] == YES)
        {
            return TestOwnership(args[2]);
        }
        if (args.count == 2 && [args[1] isEqualToString:@"--preflight"] == YES)
        {
            return Preflight() ? EXIT_SUCCESS : 77;
        }
        if (args.count >= 5 && [args[1] isEqualToString:@"--asset-observe"] == YES && Preflight())
        {
            if (@available(macOS 14.0, *))
            {
                return ObserveAssets(args);
            }
            return EXIT_FAILURE;
        }
        if (args.count != 5 || !Preflight())
        {
            return Fail("expected an active desktop, executable, isolated project, home and result directory");
        }
        if (@available(macOS 14.0, *))
        {
            return InspectEditor(args)
                       ? EXIT_SUCCESS
                       : Fail("Editor checkpoint or native exit failed; see process logs and screenshots");
        }
        return Fail("Editor observation requires macOS 14");
    }
}
