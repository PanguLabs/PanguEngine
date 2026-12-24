#pragma once

#import <AppKit/AppKit.h>

namespace pg::window::detail
{
struct WindowState;
}

@interface PanguMacContentView : NSView
- (instancetype)initWithFrame:(NSRect)frame state:(pg::window::detail::WindowState*)state;
- (pg::window::detail::WindowState*)windowState;
- (void)detach;
@end

@interface PanguMacContentView (TextInput) <NSTextInputClient>
@end

@interface PanguMacTextClient : NSObject <NSTextInputClient>
- (instancetype)initWithState:(pg::window::detail::WindowState*)state;
- (void)detach;
@end
