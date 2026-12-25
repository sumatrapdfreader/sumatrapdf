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

// That title bar lands on the tabs, which then cannot be clicked. Hide it for
// as long as full screen lasts; the menu bar still comes down.
static void ShowFullScreenTitleBar(NSWindow* w, bool show) {
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    if (!barWin) {
        return;
    }
    barWin.contentView.superview.hidden = !show;
    barWin.ignoresMouseEvents = !show;
}

static void OnFullScreenChange(NSNotification* note) {
    NSWindow* w = (NSWindow*)note.object;
    for (MainWindow* win : gWindows) {
        if (!w || NSWindowOf(win) != w) {
            continue;
        }
        if ([note.name isEqualToString:NSWindowWillExitFullScreenNotification]) {
            // Hand the title bar back before AppKit moves it into the window.
            ShowFullScreenTitleBar(w, true);
            return;
        }
        if ([note.name isEqualToString:NSWindowDidEnterFullScreenNotification]) {
            ShowFullScreenTitleBar(w, false);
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
    if (op == FullScreenTest::Toggle) {
        [w toggleFullScreen:nil];
    } else if (op != FullScreenTest::State) {
        ShowFullScreenTitleBar(w, op == FullScreenTest::ShowTitleBar);
    }
}

// where the first tab is, from the window's top left
constexpr CGFloat kTabProbeX = 28;
constexpr CGFloat kTabProbeY = 12;

// TestUiState macfullscreen: the full screen title bar's window, and whether
// a mouse down on the first tab would reach our window
TempStr AppShellFullScreenStateTemp(MainWindow* win) {
    if (!AppShellIsNativeFullScreen(win)) {
        return str::DupTemp(StrL("fullscreen=0"));
    }
    NSWindow* w = NSWindowOf(win);
    NSWindow* barWin = FullScreenTitleBarWindow(w);
    NSPoint tab = NSMakePoint(NSMinX(w.frame) + kTabProbeX, NSMaxY(w.frame) - kTabProbeY);
    bool tabHit = [NSWindow windowNumberAtPoint:tab belowWindowWithWindowNumber:0] == w.windowNumber;
    return fmt("fullscreen=1 titleBarHidden=%d titleBarAlpha=%d tabHit=%d", barWin.contentView.superview.hidden ? 1 : 0,
               (int)lround(barWin.alphaValue * 100), tabHit ? 1 : 0);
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
