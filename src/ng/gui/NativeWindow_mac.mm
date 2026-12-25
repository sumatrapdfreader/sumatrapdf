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

bool AppShellIsNativeFullScreen(MainWindow* win) {
    return (NSWindowOf(win).styleMask & NSWindowStyleMaskFullScreen) != 0;
}

bool AppShellExitNativeFullScreen(MainWindow* win) {
    if (!AppShellIsNativeFullScreen(win)) {
        return false;
    }
    [NSWindowOf(win) toggleFullScreen:nil];
    return true;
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

// Fallback for systems where we can't follow the animation.
static void ShowFullScreenTitleBar(NSWindow* w, bool show) {
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    if (!barWin) {
        return;
    }
    barWin.contentView.superview.hidden = !show;
    barWin.ignoresMouseEvents = !show;
}

// Based on eghammond's PR #6779. AppKit animates this undocumented property
// on title bar accessories as the pointer reveals the menu and title bars.
static NSString* const kRevealAmount = @"revealAmount";
static char gRevealContext;

@interface SumatraTitleBarTracker : NSTitlebarAccessoryViewController
@property(weak) NSWindow* trackedWindow;
@property NSRect originalFrame;
- (void)applyReveal:(CGFloat)amount;
- (void)stopTracking;
- (void)windowWillClose:(NSNotification*)note;
@end

// Only the portion of the menu bar inside the window needs space. A screen
// with a camera housing can leave the entire menu bar above the window.
static CGFloat FullScreenBarsDy(NSWindow* w) {
    CGFloat title = NSHeight([NSWindow frameRectForContentRect:NSZeroRect styleMask:NSWindowStyleMaskTitled]);
    // Find the row spanning the window without assuming a fixed number of
    // ancestors above the button. The animation window itself may be taller.
    NSButton* button = [w standardWindowButton:NSWindowCloseButton];
    for (NSView* row = button.superview; row; row = row.superview) {
        CGFloat height = NSHeight(row.frame);
        if (NSWidth(row.frame) >= NSWidth(w.contentView.frame) && height >= title && height <= 2 * title) {
            title = height;
            break;
        }
    }
    CGFloat gap = w.screen ? MAX(0, NSMaxY(w.screen.frame) - NSMaxY(w.frame)) : 0;
    return title + MAX(0, NSApp.mainMenu.menuBarHeight - gap);
}

@implementation SumatraTitleBarTracker
- (void)loadView {
    self.view = [[NSView alloc] initWithFrame:NSZeroRect];
}

- (void)windowWillClose:(NSNotification*)note {
    // The main window may already have been removed from gWindows.
    [self stopTracking];
}

- (void)stopTracking {
    NSWindow* w = self.trackedWindow;
    [[NSNotificationCenter defaultCenter] removeObserver:self name:NSWindowWillCloseNotification object:w];
    [self removeObserver:self forKeyPath:kRevealAmount context:&gRevealContext];
    [self applyReveal:0];
    if (w.styleMask & NSWindowStyleMaskTitled) {
        NSUInteger idx = [w.titlebarAccessoryViewControllers indexOfObjectIdenticalTo:self];
        if (idx != NSNotFound) {
            [w removeTitlebarAccessoryViewControllerAtIndex:idx];
        }
    }
}

- (void)applyReveal:(CGFloat)amount {
    NSWindow* w = self.trackedWindow;
    NSWindow* bar = FullScreenTitleBarWindow(w);
    amount = bar ? std::clamp(amount, (CGFloat)0, (CGFloat)1) : 0;
    bar.ignoresMouseEvents = amount <= 0;
    // Keep the bottom edge fixed. GPUI lays out and hit-tests the resized
    // view, including the toolbar when it's at the bottom of the window.
    NSRect frame = self.originalFrame;
    CGFloat dy = amount > 0 ? round(amount * FullScreenBarsDy(w)) : 0;
    frame.size.height = MAX(1, frame.size.height - dy);
    if (!NSEqualRects(frame, w.contentView.frame)) {
        w.contentView.frame = frame;
        w.contentView.needsDisplay = YES;
    }
}

- (void)observeValueForKeyPath:(NSString*)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id>*)change
                       context:(void*)context {
    if (context != &gRevealContext) {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    NSNumber* amount = change[NSKeyValueChangeNewKey];
    if ([amount isKindOfClass:[NSNumber class]]) {
        [self applyReveal:amount.doubleValue];
    }
}
@end

static SumatraTitleBarTracker* TitleBarTracker(NSWindow* w) {
    // AppKit throws for windows without a title bar (eghammond, PR #6780).
    if (!(w.styleMask & NSWindowStyleMaskTitled)) {
        return nil;
    }
    for (NSTitlebarAccessoryViewController* c in w.titlebarAccessoryViewControllers) {
        if ([c isKindOfClass:[SumatraTitleBarTracker class]]) {
            return (SumatraTitleBarTracker*)c;
        }
    }
    return nil;
}

static void StartTrackingTitleBar(NSWindow* w) {
    if (!(w.styleMask & NSWindowStyleMaskTitled) || TitleBarTracker(w)) {
        return;
    }
    if (![NSTitlebarAccessoryViewController instancesRespondToSelector:NSSelectorFromString(kRevealAmount)]) {
        ShowFullScreenTitleBar(w, false);
        return;
    }
    SumatraTitleBarTracker* tracker = [[SumatraTitleBarTracker alloc] init];
    tracker.trackedWindow = w;
    tracker.hidden = YES;
    [w addTitlebarAccessoryViewController:tracker];
    tracker.originalFrame = w.contentView.frame;
    [tracker addObserver:tracker forKeyPath:kRevealAmount
                 options:NSKeyValueObservingOptionInitial | NSKeyValueObservingOptionNew
                 context:&gRevealContext];
    [[NSNotificationCenter defaultCenter] addObserver:tracker
                                             selector:@selector(windowWillClose:)
                                                 name:NSWindowWillCloseNotification
                                               object:w];
}

static void OnFullScreenChange(NSNotification* note) {
    NSWindow* w = (NSWindow*)note.object;
    for (MainWindow* win : gWindows) {
        if (!w || NSWindowOf(win) != w) {
            continue;
        }
        if ([note.name isEqualToString:NSWindowWillExitFullScreenNotification]) {
            // Hand the title bar back before AppKit moves it into the window.
            [TitleBarTracker(w) stopTracking];
            ShowFullScreenTitleBar(w, true);
            return;
        }
        if ([note.name isEqualToString:NSWindowDidEnterFullScreenNotification]) {
            StartTrackingTitleBar(w);
        }
        // The style mask reflects the new state after the transition.
        RebuildMenuBar(win);
        return;
    }
}

void AppShellHandleFullScreen() {
    NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
    NSOperationQueue* mainQueue = [NSOperationQueue mainQueue];
    for (NSNotificationName name in @[ NSWindowDidEnterFullScreenNotification, NSWindowWillExitFullScreenNotification,
                                      NSWindowDidExitFullScreenNotification ]) {
        [nc addObserverForName:name object:nil queue:mainQueue usingBlock:^(NSNotification* note) {
            OnFullScreenChange(note);
        }];
    }
}

void AppShellTestFullScreen(MainWindow* win, FullScreenTest op) {
    NSWindow* w = NSWindowOf(win);
    if (op == FullScreenTest::CloseBorderless) {
        // Like AppKit's helper window for the text cursor (#6780).
#pragma push_macro("defer")
#undef defer
        NSWindow* helper = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 16, 16)
                                                     styleMask:NSWindowStyleMaskBorderless
                                                       backing:NSBackingStoreBuffered
                                                         defer:NO];
#pragma pop_macro("defer")
        helper.releasedWhenClosed = NO;
        [helper close];
    } else if (op == FullScreenTest::Toggle) {
        [w toggleFullScreen:nil];
    } else if (op != FullScreenTest::State) {
        [TitleBarTracker(w) applyReveal:op == FullScreenTest::ShowTitleBar ? 1 : 0];
    }
}

// where the first tab is, from the window's top left
constexpr CGFloat kTabProbeX = 28;
constexpr CGFloat kTabProbeY = 12;

// TestUiState macfullscreen: the full screen title bar's window, and whether
// a mouse down on the first tab would reach our window
TempStr AppShellFullScreenStateTemp(MainWindow* win) {
    // The style mask changes first. GPUI updates fullScreen from AppKit's
    // windowDidEnterFullScreen / windowDidExitFullScreen notifications.
    bool native = AppShellIsNativeFullScreen(win);
    if (win && win->gpuiWin && win->gpuiWin->fullScreen != native) {
        return str::DupTemp(StrL("transitioning"));
    }
    if (!native) {
        return str::DupTemp(StrL("fullscreen=0"));
    }
    NSWindow* w = NSWindowOf(win);
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    SumatraTitleBarTracker* tracker = TitleBarTracker(w);
    NSRect content = [w convertRectToScreen:[w.contentView convertRect:w.contentView.bounds toView:nil]];
    NSPoint tab = NSMakePoint(NSMinX(content) + kTabProbeX, NSMaxY(content) - kTabProbeY);
    bool tabHit = [NSWindow windowNumberAtPoint:tab belowWindowWithWindowNumber:0] == w.windowNumber;
    NSRect frame = w.contentView.frame;
    NSRect original = tracker ? tracker.originalFrame : frame;
    return fmt("fullscreen=1 titleBarHidden=%d titleBarAlpha=%d tabHit=%d tracking=%d contentDy=%d bottom=%d",
               barWin.contentView.superview.hidden ? 1 : 0, (int)lround(barWin.alphaValue * 100), tabHit ? 1 : 0,
               tracker ? 1 : 0, (int)lround(NSMaxY(original) - NSMaxY(frame)), (int)lround(NSMinY(frame) - NSMinY(original)));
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
