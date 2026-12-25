/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"

// AppKit's MacTypes and the `defer:` parameter collide with ours
#include "base/MacTypesHide.h"
#define BOOL MacObjcBool
#pragma push_macro("defer")
#undef defer
#import <AppKit/AppKit.h>
#pragma pop_macro("defer")
#undef BOOL
#include "base/MacTypesShow.h"

#include "base/UITask.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "gui/AppShell.h"

static StrVec gOpenDocs;
static bool gOpenDocsReady = false;

// the window the user last worked in
static MainWindow* KeyMainWindow() {
    NSWindow* key = [NSApp keyWindow] ?: [NSApp mainWindow];
    for (MainWindow* win : gWindows) {
        NSView* view = (__bridge NSView*)gp::PlatWindowHandle(win->gpuiWin);
        if (key && view.window == key) {
            return win;
        }
    }
    return len(gWindows) > 0 ? gWindows[0] : CreateAndShowMainWindow(nullptr);
}

static void OpenQueuedDocs() {
    int n = len(gOpenDocs);
    MainWindow* win = n > 0 ? KeyMainWindow() : nullptr;
    if (!win) {
        return;
    }
    Vec<Str> paths;
    for (Str path : gOpenDocs) {
        VecAppend(paths, path);
    }
    OpenDroppedFiles(win, paths.els, n);
    gOpenDocs.Reset();
    AppShellActivateWindow(win);
}

static void OnOpenUrls(gp::App*, const gp::Str* urls, int n) {
    for (int i = 0; i < n; i++) {
        if (!gp::StrStartsWith(urls[i], "file://")) {
            continue;
        }
        gOpenDocs.Append(FromGpui(wry::PathFromFileUriTemp(urls[i])));
    }
    if (gOpenDocsReady) {
        uitask::Post(MkFunc0Void(OpenQueuedDocs), "OpenQueuedDocs");
    }
}

// Finder's "Open With" and `open -a` deliver documents through gpui's
// on_open_urls, not in argv. Those arriving before the first window exists
// wait in gOpenDocs.
void AppShellHandleOpenDocs(gp::App* app) {
    gp::AppOnOpenUrls(app, OnOpenUrls);
}

void AppShellOpenDocsReady() {
    gOpenDocsReady = true;
    OpenQueuedDocs();
}

static NSWindow* NSWindowOf(MainWindow* win) {
    NSView* view = win && win->gpuiWin ? (__bridge NSView*)gp::PlatWindowHandle(win->gpuiWin) : nil;
    return view.window;
}

static bool IsOurWindow(NSWindow* w) {
    for (MainWindow* win : gWindows) {
        if (w && NSWindowOf(win) == w) {
            return true;
        }
    }
    return false;
}

// ng's own full screen covers the monitor (AppShellSetFullScreen), but the
// green button still enters AppKit's. There AppKit moves the title bar into
// a window of its own and slides it over the top of ours when the pointer
// reaches the top edge.
static NSWindow* FullScreenTitleBarWindow(NSWindow* w) {
    if (!w || !(w.styleMask & NSWindowStyleMaskFullScreen)) {
        return nil;
    }
    NSWindow* barWin = [w standardWindowButton:NSWindowCloseButton].window;
    return barWin != w ? barWin : nil;
}

// How far AppKit's title bar and, where it is drawn over the window, the menu
// bar reach into `w` when they are down. A display with a camera housing keeps
// the menu bar above the window.
static CGFloat FullScreenBarsDy(NSWindow* w) {
    NSView* container = [w standardWindowButton:NSWindowCloseButton].superview.superview;
    CGFloat dy = container ? container.frame.size.height : 0;
    if (w.screen && NSMaxY(w.frame) >= NSMaxY(w.screen.frame)) {
        dy += NSApp.mainMenu.menuBarHeight;
    }
    return dy;
}

// That title bar would land on the tabs, which then cannot be clicked. Slide
// our content down by as much as the bars show, as browsers do. The title bar's
// window stays over the tabs while the bars are away: it must not take clicks.
static void SetFullScreenReveal(NSWindow* w, CGFloat amount) {
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    amount = barWin ? std::clamp(amount, (CGFloat)0, (CGFloat)1) : 0;
    barWin.ignoresMouseEvents = amount <= 0;
    NSView* content = w.contentView;
    [content setFrameOrigin:NSMakePoint(content.frame.origin.x, -round(amount * FullScreenBarsDy(w)))];
}

static NSString* const kRevealAmount = @"revealAmount";

// An empty title bar accessory. AppKit sets its revealAmount (0 to 1) as the
// menu bar slides in and out in full screen. The property is not documented;
// Firefox and Chromium follow the menu bar the same way.
@interface SumatraTitleBarTracker : NSTitlebarAccessoryViewController
@property(weak) NSWindow* trackedWindow;
@end

@implementation SumatraTitleBarTracker
- (void)loadView {
    self.view = [[NSView alloc] initWithFrame:NSZeroRect];
}

- (void)observeValueForKeyPath:(NSString*)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id>*)change
                       context:(void*)context {
    if (![keyPath isEqualToString:kRevealAmount]) {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    NSNumber* amount = change[NSKeyValueChangeNewKey];
    SetFullScreenReveal(self.trackedWindow, [amount isKindOfClass:[NSNumber class]] ? amount.doubleValue : 0);
}
@end

static void StartTrackingTitleBar(NSWindow* w) {
    if (![NSTitlebarAccessoryViewController instancesRespondToSelector:NSSelectorFromString(kRevealAmount)]) {
        // the bars can't be followed: keep the title bar off the tabs
        FullScreenTitleBarWindow(w).contentView.superview.hidden = YES;
        FullScreenTitleBarWindow(w).ignoresMouseEvents = YES;
        return;
    }
    SumatraTitleBarTracker* tracker = [[SumatraTitleBarTracker alloc] init];
    tracker.trackedWindow = w;
    tracker.hidden = YES;
    [w addTitlebarAccessoryViewController:tracker];
    [tracker addObserver:tracker forKeyPath:kRevealAmount options:NSKeyValueObservingOptionNew context:nullptr];
    SetFullScreenReveal(w, 0);
}

static void StopTrackingTitleBar(NSWindow* w) {
    for (NSInteger i = (NSInteger)w.titlebarAccessoryViewControllers.count - 1; i >= 0; i--) {
        NSTitlebarAccessoryViewController* c = w.titlebarAccessoryViewControllers[(NSUInteger)i];
        if ([c isKindOfClass:[SumatraTitleBarTracker class]]) {
            [c removeObserver:c forKeyPath:kRevealAmount];
            [w removeTitlebarAccessoryViewControllerAtIndex:i];
        }
    }
    SetFullScreenReveal(w, 0);
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    barWin.contentView.superview.hidden = NO;
    barWin.ignoresMouseEvents = NO;
}

static void OnFullScreenChange(NSNotification* note, bool entered) {
    NSWindow* w = (NSWindow*)note.object;
    if (!IsOurWindow(w)) {
        return;
    }
    if (entered) {
        StartTrackingTitleBar(w);
    } else {
        StopTrackingTitleBar(w);
    }
}

void AppShellHandleFullScreen() {
    NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
    NSOperationQueue* mainQueue = [NSOperationQueue mainQueue];
    [nc addObserverForName:NSWindowDidEnterFullScreenNotification
                    object:nil
                     queue:mainQueue
                usingBlock:^(NSNotification* note) {
                    OnFullScreenChange(note, true);
                }];
    // the title bar goes back into the window: hand it over as it was
    [nc addObserverForName:NSWindowWillExitFullScreenNotification
                    object:nil
                     queue:mainQueue
                usingBlock:^(NSNotification* note) {
                    OnFullScreenChange(note, false);
                }];
}

bool AppShellExitNativeFullScreen(MainWindow* win) {
    NSWindow* w = NSWindowOf(win);
    if (!w || !(w.styleMask & NSWindowStyleMaskFullScreen)) {
        return false;
    }
    [w toggleFullScreen:nil];
    return true;
}

void AppShellTestFullScreen(MainWindow* win, FullScreenTest op) {
    NSWindow* w = NSWindowOf(win);
    if (op == FullScreenTest::Toggle) {
        [w toggleFullScreen:nil];
    } else if (op != FullScreenTest::State) {
        SetFullScreenReveal(w, op == FullScreenTest::ShowTitleBar ? 1 : 0);
    }
}

// where the first tab is, from the window's top left
constexpr CGFloat kTabProbeX = 28;
constexpr CGFloat kTabProbeY = 12;

// TestUiState macfullscreen: the full screen title bar's window, and whether
// a mouse down on the first tab would reach our window
TempStr AppShellFullScreenStateTemp(MainWindow* win) {
    NSWindow* w = NSWindowOf(win);
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    if (!barWin) {
        return str::DupTemp(StrL("fullscreen=0"));
    }
    int contentDy = (int)-w.contentView.frame.origin.y;
    NSPoint tab = NSMakePoint(NSMinX(w.frame) + kTabProbeX, NSMaxY(w.frame) - contentDy - kTabProbeY);
    bool tabHit = [NSWindow windowNumberAtPoint:tab belowWindowWithWindowNumber:0] == w.windowNumber;
    return fmt("fullscreen=1 titleBarHidden=%d titleBarAlpha=%d contentDy=%d tabHit=%d",
               barWin.contentView.superview.hidden ? 1 : 0, (int)lround(barWin.alphaValue * 100), contentDy,
               tabHit ? 1 : 0);
}

// Tests pass HWND_TOPMOST. Floating level stays above ordinary windows.
// FullScreenPrimary excludes FullScreenAuxiliary, so clear it or the frame
// stays off the space a drop is tested against.
void AppShellRaiseAbove(MainWindow* win) {
    NSView* view = win && win->gpuiWin ? (__bridge NSView*)gp::PlatWindowHandle(win->gpuiWin) : nil;
    NSWindow* w = view.window;
    if (!w) {
        return;
    }
    NSWindowCollectionBehavior behavior = w.collectionBehavior;
    behavior &= ~NSWindowCollectionBehaviorFullScreenPrimary;
    behavior &= ~NSWindowCollectionBehaviorFullScreenNone;
    if (@available(macOS 13.0, *)) {
        behavior &= ~NSWindowCollectionBehaviorPrimary;
        behavior &= ~NSWindowCollectionBehaviorAuxiliary;
        behavior |= NSWindowCollectionBehaviorCanJoinAllApplications;
    }
    behavior &= ~NSWindowCollectionBehaviorMoveToActiveSpace;
    behavior &= ~NSWindowCollectionBehaviorManaged;
    behavior &= ~NSWindowCollectionBehaviorTransient;
    behavior |= NSWindowCollectionBehaviorCanJoinAllSpaces;
    behavior |= NSWindowCollectionBehaviorStationary;
    behavior |= NSWindowCollectionBehaviorIgnoresCycle;
    behavior |= NSWindowCollectionBehaviorFullScreenAuxiliary;
    w.collectionBehavior = behavior;
    w.level = NSFloatingWindowLevel;
    [w orderFrontRegardless];
}
