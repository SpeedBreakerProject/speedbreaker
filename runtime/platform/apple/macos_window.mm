// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See ../macos_window.h.
//
// macOS only (AppKit); built for iOS too, as every platform/apple/*.mm is,
// where it is empty. Manual reference counting like the rest of the runtime.
#include <TargetConditionals.h>

#if TARGET_OS_OSX
#include <platform/macos_window.h>

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#include <cmath>
#include <SDL3/SDL.h>
#include <ui/ui.h>

// SpeedBreaker > Settings... in the menu bar (GitHub pull request #47). SDL's
// default app menu has the item with no action, so AppKit showed it greyed
// out, though Cmd+, opened the settings menu.
@interface SpeedBreakerMenuHandler : NSObject
- (void)openSettings:(id)sender;
@end

// Whether the game has the Cmd+, press itself (ui.cpp's ProcessEvent).
static bool GameHasCmdComma()
{
    SDL_Event events[64];
    int count = SDL_PeepEvents(events, 64, SDL_PEEKEVENT, SDL_EVENT_KEY_DOWN, SDL_EVENT_KEY_DOWN);
    for (int i = 0; i < count; i++)
        if (events[i].key.key == SDLK_COMMA && (events[i].key.mod & SDL_KMOD_GUI))
            return true;
    return false;
}

@implementation SpeedBreakerMenuHandler
- (void)openSettings:(id)sender
{
    // For a click on the item. Cmd+, is its key equivalent, so AppKit sends
    // this for the key too, but SDL has put the key in the game's queue by
    // then: acting on both opened the settings and closed them again at once.
    // The item takes the key only when the game doesn't have it as Cmd+, (a
    // keyboard layout SDL reads differently), and not for its repeats.
    NSEvent* event = NSApp.currentEvent;
    if (event.type == NSEventTypeKeyDown && (event.isARepeat || GameHasCmdComma()))
        return;
    ui::ToggleSettings();
}

- (BOOL)validateMenuItem:(NSMenuItem*)item
{
    return YES;
}
@end

namespace platform::macos
{
    namespace
    {
        NSWindow* s_window = nil;      // the game's (SDL's, not retained here)
        bool s_inTransition = false;   // between a fullscreen transition's "will" and its "did" (or "did fail")
        NSMutableArray* s_observers = nil;
        SpeedBreakerMenuHandler* s_menuHandler = nil;

        NSWindow* CocoaWindow(SDL_Window* window)
        {
            if (!window)
                return nil;
            return (__bridge NSWindow*)SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER,
                nullptr);
        }

        // No title, a transparent title bar, the picture under it.
        void ApplyLook(NSWindow* window)
        {
            window.titleVisibility = NSWindowTitleHidden;
            window.titlebarAppearsTransparent = YES;
            window.styleMask |= NSWindowStyleMaskFullSizeContentView;
        }

        void Observe(NSWindow* window, NSString* name, void (^block)(NSNotification*))
        {
            id token = [NSNotificationCenter.defaultCenter addObserverForName:name object:window queue:nil usingBlock:block];
            [s_observers addObject:token];
        }

        // Gives SDL's Settings... item (the app menu's Cmd+, one) its action.
        // Once; tried again at the next ConfigureWindow if the menu isn't
        // there yet.
        void WireSettingsMenu()
        {
            if (s_menuHandler)
                return;
            NSMenu* mainMenu = NSApp.mainMenu;
            if (!mainMenu || mainMenu.numberOfItems == 0)
                return;
            NSMenuItem* appMenuItem = [mainMenu itemAtIndex:0];
            NSMenu* appMenu = appMenuItem.submenu;
            if (!appMenu)
                return;
            for (NSMenuItem* item in appMenu.itemArray)
            {
                if ([item.keyEquivalent isEqualToString:@","])
                {
                    s_menuHandler = [[SpeedBreakerMenuHandler alloc] init];
                    item.target = s_menuHandler;
                    item.action = @selector(openSettings:);
                    break;
                }
            }
        }
    }

    void ConfigureWindow(SDL_Window* window, bool windowed)
    {
        NSWindow* w = CocoaWindow(window);
        if (!w)
            return;
        if (s_window != w)
        {
            ForgetWindow(nullptr);
            s_window = w;
            s_observers = [[NSMutableArray alloc] init];
            // Whether a fullscreen transition is under way (AppKit says
            // nothing else): the look is never changed in the middle of one.
            for (NSString* name in @[ NSWindowWillEnterFullScreenNotification, NSWindowWillExitFullScreenNotification ])
                Observe(w, name, ^(NSNotification*) { s_inTransition = true; });
            for (NSString* name in @[ NSWindowDidEnterFullScreenNotification, NSWindowDidExitFullScreenNotification,
                     @"NSWindowDidFailToEnterFullScreenNotification", @"NSWindowDidFailToExitFullScreenNotification" ])
                Observe(w, name, ^(NSNotification*) { s_inTransition = false; });
            // SDL takes the full-size content view off as a fullscreen
            // transition starts (its windowWillEnterFullScreen), but its
            // timing against AppKit's own steps varies, and the bit changing
            // after AppKit has set its fullscreen frame crashed AppKit. So it
            // goes now, as AppKit announces the transition. (In testing SDL
            // had always taken it off already; this is the safety net.)
            Observe(w, NSWindowWillEnterFullScreenNotification, ^(NSNotification* n) {
                NSWindow* nw = n.object;
                if (nw.styleMask & NSWindowStyleMaskFullSizeContentView)
                    nw.styleMask &= ~NSWindowStyleMaskFullSizeContentView;
            });
        }
        if (windowed)
            ApplyLook(w);
        WireSettingsMenu();
    }

    bool RestoreAfterFullscreen(SDL_Window* window)
    {
        NSWindow* w = CocoaWindow(window);
        if (!w || s_inTransition || (w.styleMask & NSWindowStyleMaskFullScreen))
            return false;
        // AppKit has put back the frame the window had before fullscreen;
        // -setStyleMask: would keep the content (one title bar shorter
        // without the bit) and shrink the frame to it, so the frame is set
        // back: the content is the whole frame again, as before fullscreen.
        const NSRect frame = w.frame;
        ApplyLook(w);
        [w setFrame:frame display:YES];
        return true;
    }

    void ShowWindowButtons(SDL_Window* window, bool shown)
    {
        NSWindow* w = CocoaWindow(window);
        if (!w)
            return;
        const NSWindowButton buttons[] = { NSWindowCloseButton, NSWindowMiniaturizeButton, NSWindowZoomButton };
        for (NSWindowButton b : buttons)
        {
            NSButton* button = [w standardWindowButton:b];
            if (button && button.hidden == shown)
                button.hidden = !shown;
        }
    }

    float TitleStripHeight(SDL_Window* window)
    {
        NSWindow* w = CocoaWindow(window);
        if (!w || (w.styleMask & NSWindowStyleMaskFullScreen) || !(w.styleMask & NSWindowStyleMaskFullSizeContentView))
            return 0.0f;
        // The layout rect is the part of the window no title bar covers.
        const CGFloat strip = NSHeight(w.frame) - NSMaxY(w.contentLayoutRect);
        return strip > 0 ? float(strip) : 0.0f;
    }

    bool DisplayRefreshFixed(SDL_Window* window, double* minHz, double* maxHz)
    {
        NSWindow* w = CocoaWindow(window);
        NSScreen* screen = w ? w.screen : nil;
        if (!screen)
            return false;
        const NSTimeInterval shortest = screen.minimumRefreshInterval, longest = screen.maximumRefreshInterval;
        if (minHz)
            *minHz = longest > 0 ? 1.0 / longest : 0.0;
        if (maxHz)
            *maxHz = shortest > 0 ? 1.0 / shortest : 0.0;
        NSNumber* number = screen.deviceDescription[@"NSScreenNumber"];
        if (number && CGDisplayIsBuiltin(CGDirectDisplayID(number.unsignedIntValue)))
            return false;
        return shortest > 0 && longest > 0 && std::abs(longest - shortest) <= 0.01 * shortest;
    }

    float DisplayHeadroom(SDL_Window* window)
    {
        NSWindow* w = CocoaWindow(window);
        NSScreen* screen = w ? w.screen : nil;
        if (!screen)
            return 1.0f;
        const CGFloat headroom = screen.maximumExtendedDynamicRangeColorComponentValue;
        return headroom > 1.0 ? float(headroom) : 1.0f;
    }

    float DisplayPotentialHeadroom(SDL_Window* window)
    {
        NSWindow* w = CocoaWindow(window);
        NSScreen* screen = w ? w.screen : nil;
        if (!screen)
            return 1.0f;
        const CGFloat headroom = screen.maximumPotentialExtendedDynamicRangeColorComponentValue;
        return headroom > 1.0 ? float(headroom) : 1.0f;
    }

    void ClearEdrMetadata(SDL_Window* window)
    {
        NSWindow* w = CocoaWindow(window);
        if (!w || !w.contentView)
            return;
        @autoreleasepool
        {
            // SDL's Metal view sits under the content view: every Metal layer
            // there, depth first.
            NSMutableArray<NSView*>* views = [NSMutableArray arrayWithObject:w.contentView];
            while (views.count)
            {
                NSView* view = views.lastObject;
                [views removeLastObject];
                if ([view.layer isKindOfClass:[CAMetalLayer class]])
                {
                    CAMetalLayer* layer = (CAMetalLayer*)view.layer;
                    if (layer.EDRMetadata)
                        layer.EDRMetadata = nil;
                }
                [views addObjectsFromArray:view.subviews];
            }
        }
    }

    void ForgetWindow(SDL_Window*)
    {
        for (id token in s_observers)
            [NSNotificationCenter.defaultCenter removeObserver:token];
        [s_observers release];
        s_observers = nil;
        s_window = nil;
        s_inTransition = false;
    }
}
#endif
