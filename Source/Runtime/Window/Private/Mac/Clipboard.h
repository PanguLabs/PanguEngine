#pragma once

#include <PanguWindowExport.h>
#include <Result.h>
#include <string>
#include <string_view>

#import <AppKit/AppKit.h>

@protocol PanguMacTextPasteboard
- (NSInteger)clearContents;
- (BOOL)setString:(NSString* _Nonnull)text forType:(NSPasteboardType _Nonnull)type;
- (NSString* _Nullable)stringForType:(NSPasteboardType _Nonnull)type;
@end

@interface NSPasteboard (PanguMacTextPasteboard) <PanguMacTextPasteboard>
@end

namespace pg::window::detail
{
[[nodiscard]] PG_WINDOW_API Result<std::string> ReadPasteboardText(id<PanguMacTextPasteboard> _Nullable pasteboard);
[[nodiscard]] PG_WINDOW_API Status WritePasteboardText(id<PanguMacTextPasteboard> _Nullable pasteboard,
                                                       std::string_view text);
} // namespace pg::window::detail
