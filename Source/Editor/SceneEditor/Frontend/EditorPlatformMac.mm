#include "EditorInput.h"
#include "EditorPlatform.h"

#import <CoreText/CoreText.h>
#import <Foundation/Foundation.h>

#include <array>
#include <filesystem>
#include <imgui.h>
#include <string>
#include <system_error>

namespace pg::editor
{
namespace
{
constexpr std::array<UniChar, 10> kChineseCharacters{u'中', u'文', u'场', u'景', u'编',
                                                     u'辑', u'保', u'存', u'门', u'试'};

[[nodiscard]] bool CoversChinese(CTFontRef font)
{
    std::array<CGGlyph, kChineseCharacters.size()> glyphs{};
    return CTFontGetGlyphsForCharacters(font, kChineseCharacters.data(), glyphs.data(), kChineseCharacters.size());
}

[[nodiscard]] bool MergeFontFile(ImFontAtlas& fonts, CTFontRef font)
{
    NSString* const name = CFBridgingRelease(CTFontCopyPostScriptName(font));
    NSURL* const url = CFBridgingRelease(CTFontCopyAttribute(font, kCTFontURLAttribute));
    if (url.isFileURL != YES || name == nil || [name containsString:@"LastResort"] == YES)
    {
        return false;
    }
    const auto* path = url.fileSystemRepresentation;
    if (path == nullptr)
    {
        return false;
    }

    NSArray* const faces = CFBridgingRelease(CTFontManagerCreateFontDescriptorsFromURL((__bridge CFURLRef)url));
    for (NSUInteger index = 0; index < faces.count; ++index)
    {
        CTFontDescriptorRef const descriptor = (__bridge CTFontDescriptorRef)[faces objectAtIndex:index];
        NSString* const face = CFBridgingRelease(CTFontDescriptorCopyAttribute(descriptor, kCTFontNameAttribute));
        if ([face isEqualToString:name] == YES)
        {
            ImFontConfig source;
            source.MergeMode = true;
            source.Flags = ImFontFlags_NoLoadError;
            // 集合内按 PostScript 名匹配，避免把同一文件中的其他语言或字重作为默认 face。
            source.FontNo = static_cast<unsigned>(index);
            return fonts.AddFontFromFileTTF(path, 16.F, &source) != nullptr;
        }
    }
    return false;
}
} // namespace

std::string EditorLayoutPath()
{
    @autoreleasepool
    {
        namespace fs = std::filesystem;
        NSString* const overridePath = NSProcessInfo.processInfo.environment[@"PANGU_EDITOR_LAYOUT_PATH"];
        fs::path path;
        if (overridePath.length != 0)
        {
            path = overridePath.fileSystemRepresentation;
        }
        else
        {
            NSURL* const support = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                                        inDomains:NSUserDomainMask]
                                       .firstObject;
            if (support.fileSystemRepresentation == nullptr)
            {
                return {};
            }
            path = fs::path{support.fileSystemRepresentation} / "PanguEngine" / "SceneEditor.ini";
        }
        std::error_code error;
        if (path.has_parent_path())
        {
            fs::create_directories(path.parent_path(), error);
        }
        return error ? std::string{} : path.string();
    }
}

std::string MergePlatformFont(ImFontAtlas& fonts)
{
    @autoreleasepool
    {
        constexpr auto kMissing = "未找到中文字体，部分汉字将显示为缺字";
        constexpr auto kSize = 16.0;
        id const system = CFBridgingRelease(CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, kSize, nullptr));
        if (system == nil)
        {
            return kMissing;
        }
        // 系统的中文回退列表可能给出没有文件 URL 的中间字体，先按文本取实际字体。
        NSString* const sample = CFBridgingRelease(
            CFStringCreateWithCharacters(nullptr, kChineseCharacters.data(), kChineseCharacters.size()));
        id const preferred = CFBridgingRelease(
            CTFontCreateForStringWithLanguage((__bridge CTFontRef)system, (__bridge CFStringRef)sample,
                                              CFRangeMake(0, kChineseCharacters.size()), CFSTR("zh-Hans")));
        const auto* const preferredFont = (__bridge CTFontRef)preferred;
        if (preferredFont != nullptr && CoversChinese(preferredFont) && MergeFontFile(fonts, preferredFont))
        {
            return {};
        }
        NSArray<NSString*>* const languages = @[ @"zh-Hans" ];
        NSArray* const fallback = CFBridgingRelease(
            CTFontCopyDefaultCascadeListForLanguages((__bridge CTFontRef)system, (__bridge CFArrayRef)languages));
        for (id candidate in fallback)
        {
            id const font = CFBridgingRelease(
                CTFontCreateWithFontDescriptor((__bridge CTFontDescriptorRef)candidate, kSize, nullptr));
            const auto* const native = (__bridge CTFontRef)font;
            if (native != nullptr && CoversChinese(native) && MergeFontFile(fonts, native))
            {
                return {};
            }
        }
        return kMissing;
    }
}
} // namespace pg::editor
