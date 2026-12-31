/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/WinDynCalls.h"
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/Timer.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "base/AutoWin.h"
#include "base/Http.h"
#include "base/Pixmap.h"
#include "base/GdiPlusUtil.h"
#include "base/GuessFileType.h"

#pragma push_macro("NTDDI_VERSION")
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN8
#include <directmanipulation.h>
#pragma pop_macro("NTDDI_VERSION")
#include <dwmapi.h>
#include <shlobj.h>

#include "gui/UIModels.h"
#include "gui/Gfx.h"
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/win/WinGui.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "Annotation.h"
#include "FormFields.h"
#include "SumatraDialogs.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"

#include "DisplayModel.h"
#include "Theme.h"
#include "AppSettings.h"
#include "RenderCache.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "SumatraConfig.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraPDF.h"
#include "AnnotFilterToolbar.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ComparePdf.h"
#include "SidebarPanel.h"
#include "AnnotPlacement.h"
#include "Menu.h"
#include "uia/Provider.h"
#include "SearchAndDDE.h"
#include "SearchAndDDECommon.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"
#include "MarginGaps.h"
#include "Selection.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"
#include "SelectionToolbar.h"
#include "AnnotEditToolbar.h"
#include "AnnotTextPopup.h"
#include "OleDragDropCommon.h"
#include "DropUrlCommon.h"
#include "CanvasCommon.h"
#include "LaserPointerCursor.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "PageInfoBar.h"
#include "HomePage.h"
#include "Commands.h"
#include "Toolbar.h"
#include "Translations.h"

#include "RefHover.h"
#include "Canvas.h"
#include "HexView.h"
#include "PageGridDialogCommon.h"
#include "MeasurementToolbar.h"
#include "ContentEditCommon.h"
#include "ContentEdit.h"
#include "MouseMode.h"
#include "SumatraLog.h"

// if set instead of trying to render pages we don't have, we simply do nothing
// this reduces the flickering when going quickly through pages but creates
// impression of lag
static bool gNoFlickerRender = true;

void CancelAnnotationResizeRerender(MainWindow* win) {
    if (!win) {
        return;
    }
    if (win->hwndCanvas) {
        KillTimer(win->hwndCanvas, kAnnotationResizeRerenderTimerID);
    }
    win->annotationResizeRerenderTimer = 0;
}

Kind kNotifAnnotation = "notifAnnotation";

constexpr int kRenderDelayShowNotif = 500;

//--- laser pointer (CmdToggleLaserPointer)

// while on, the canvas cursor is the laser dot no matter what is under it:
// links, text and annotations still work, they just don't change the cursor
static bool SetLaserPointerCursor(MainWindow* win) {
    if (!gLaserPointer) {
        return false;
    }
    if (win->InBlankPresentation()) {
        // the presenter blanked the screen on purpose, don't put a dot on it
        return false;
    }
    HCURSOR cur = GetLaserPointerCursor();
    if (!cur) {
        return false;
    }
    SetCursor(cur);
    return true;
}

// canvas code sets its cursor through this instead of SetCursorCached() so
// that the laser pointer can take over
static void SetCanvasCursor(MainWindow* win, LPWSTR cursorId) {
    if (SetLaserPointerCursor(win)) {
        return;
    }
    SetCursorCached(cursorId);
}

static void ClearLaserTrail(MainWindow* win);

void ToggleLaserPointer(MainWindow* win) {
    gLaserPointer = !gLaserPointer;
    if (!gLaserPointer) {
        ClearLaserTrail(win);
    }
    // change the cursor now rather than on the next mouse move
    SendMessageW(win->hwndCanvas, WM_SETCURSOR, 0, 0);
}

//--- laser trail (LaserPointerCursor.h): with the laser pointer on, a drag
// draws a fading line instead of selecting or panning. A press that doesn't
// move is still a click: it follows a link or turns a presentation's page.

constexpr UINT kLaserTrailTickMs = 30;

// set while a still press is replayed as a normal click
static bool gLaserReplayingClick = false;

static void OnMouseLeftButtonDown(MainWindow* win, int x, int y, WPARAM key);
static void OnMouseLeftButtonUp(MainWindow* win, int x, int y, WPARAM key);

static int LaserTrailCoreWidth() {
    return std::max(DpiScale(4), 2);
}

static void InvalidateLaserTrail(MainWindow* win) {
    if (!win->laserTrail) {
        return;
    }
    Rect r = LaserTrailBounds(*win->laserTrail, LaserTrailCoreWidth() * 2);
    if (!r.IsEmpty()) {
        RECT rc = ToRECT(r);
        InvalidateRect(win->hwndCanvas, &rc, FALSE);
    }
}

static void ClearLaserTrail(MainWindow* win) {
    LaserTrail* t = win->laserTrail;
    if (!t) {
        return;
    }
    InvalidateLaserTrail(win);
    LaserTrailClear(*t);
    if (t->pressed) {
        t->pressed = false;
        ReleaseCapture();
    }
    KillTimer(win->hwndCanvas, kLaserTrailTimerID);
}

// true if it cleared a trail the page moved under
static bool SyncLaserTrailView(MainWindow* win, LaserTrail* t) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        bool had = !LaserTrailIsEmpty(*t);
        LaserTrailClear(*t);
        return had;
    }
    return LaserTrailSyncView(*t, win->CurrentTab(), dm->CurrentPageNo(), dm->GetViewPort(), dm->GetZoomVirtual(),
                              dm->GetRotation());
}

static bool LaserTrailOnLeftDown(MainWindow* win, int x, int y) {
    if (gLaserReplayingClick || !gLaserPointer || win->InBlankPresentation() || !win->AsFixed()) {
        return false;
    }
    if (!win->laserTrail) {
        win->laserTrail = new LaserTrail();
    }
    LaserTrail* t = win->laserTrail;
    t->pressed = true;
    t->drawing = false;
    t->downPt = Point{x, y};
    SetCapture(win->hwndCanvas);
    return true;
}

static void EndLaserStroke(MainWindow* win, LaserTrail* t) {
    LaserTrailEndStroke(*t, GetTickCount64());
    InvalidateLaserTrail(win);
    SetTimer(win->hwndCanvas, kLaserTrailTimerID, kLaserTrailTickMs, nullptr);
}

// another window took the mouse mid-press: we won't see the button go up
static void LaserTrailOnCaptureChanged(MainWindow* win, HWND newCapture) {
    LaserTrail* t = win->laserTrail;
    if (!t || !t->pressed || newCapture == win->hwndCanvas) {
        return;
    }
    t->pressed = false;
    if (t->drawing) {
        EndLaserStroke(win, t);
    }
}

static bool LaserTrailOnMouseMove(MainWindow* win, int x, int y) {
    LaserTrail* t = win->laserTrail;
    if (!t || !t->pressed) {
        return false;
    }
    Point pt{x, y};
    if (!t->drawing) {
        if (!IsDragDistance(t->downPt.x, x, t->downPt.y, y)) {
            return true;
        }
        SyncLaserTrailView(win, t);
        LaserTrailBeginStroke(*t, pt);
    } else if (!LaserTrailAddPoint(*t, pt)) {
        return true;
    }
    InvalidateLaserTrail(win);
    return true;
}

static bool LaserTrailOnLeftUp(MainWindow* win, int x, int y, WPARAM key) {
    LaserTrail* t = win->laserTrail;
    if (!t || !t->pressed) {
        return false;
    }
    t->pressed = false;
    ReleaseCapture();
    if (t->drawing) {
        LaserTrailAddPoint(*t, Point{x, y});
        EndLaserStroke(win, t);
        return true;
    }
    // a press that didn't move: do what the click does without the laser
    gLaserReplayingClick = true;
    OnMouseLeftButtonDown(win, x, y, key | MK_LBUTTON);
    OnMouseLeftButtonUp(win, x, y, key);
    gLaserReplayingClick = false;
    return true;
}

static void LaserTrailOnTimer(MainWindow* win) {
    LaserTrail* t = win->laserTrail;
    if (!t) {
        KillTimer(win->hwndCanvas, kLaserTrailTimerID);
        return;
    }
    u64 now = GetTickCount64();
    // repaint only while a stroke fades; a held one looks the same each tick
    bool fading = false;
    for (int i = 0; i < len(t->strokeCounts); i++) {
        if (LaserTrailStrokeAlpha(*t, i, now) < 255) {
            fading = true;
            break;
        }
    }
    if (fading) {
        // before Expire, so the strokes that go are repainted away too
        InvalidateLaserTrail(win);
    }
    if (!LaserTrailExpire(*t, now)) {
        KillTimer(win->hwndCanvas, kLaserTrailTimerID);
    }
}

// a glow, a red core and a white-hot center, like the laser dot
static void PaintLaserTrail(MainWindow* win, HDC hdc) {
    LaserTrail* t = win->laserTrail;
    if (!t || SyncLaserTrailView(win, t) || LaserTrailIsEmpty(*t) || win->InBlankPresentation()) {
        return;
    }
    Gdiplus::Graphics gs(hdc);
    gs.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    float core = (float)LaserTrailCoreWidth();
    struct Layer {
        Color col;
        float width;
        float opacity;
    };
    const Layer layers[] = {
        {kLaserTrailGlowColor, core * 3.f, 0.3f},
        {kLaserTrailCoreColor, core, 1.f},
        {kLaserTrailHotColor, core * 0.4f, 1.f},
    };
    u64 now = GetTickCount64();
    // a temp array, not a Vec: Gdiplus::Point isn't trivially copyable
    Gdiplus::Point* pts = AllocArrayTemp<Gdiplus::Point>(len(t->points));
    int idx = 0;
    for (int s = 0; s < len(t->strokeCounts); s++) {
        int n = t->strokeCounts[s];
        for (int i = 0; i < n; i++) {
            Point p = t->points[idx + i];
            pts[i] = Gdiplus::Point(p.x, p.y);
        }
        idx += n;
        u8 alpha = LaserTrailStrokeAlpha(*t, s, now);
        if (alpha == 0 || n < 2) {
            continue;
        }
        for (const Layer& l : layers) {
            u8 r, g, b;
            UnpackColor(l.col, r, g, b);
            Gdiplus::Pen pen(Gdiplus::Color((BYTE)((float)alpha * l.opacity), r, g, b), l.width);
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            // one polyline per stroke: a translucent glow drawn segment by
            // segment would darken at every vertex
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            gs.DrawLines(&pen, pts, n);
        }
    }
}

static void StartTextDragDrop(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    bool isTextOnly = false;
    TempStr text = GetSelectedTextTemp(tab, StrL("\r\n"), isTextOnly);
    if (len(text) == 0) {
        return;
    }
    TempWStr wtext = ToWStrTemp(text);
    DoCanvasDragDrop(new TextDataObject(wtext));
}

// Longest edge of the proportional drag-out thumbnail (logical px; DPI-scaled).
constexpr int kDragImageThumbnailSize = 220;

// page elements are freed when the page content changes (redaction, image
// replace): a pointer kept across that must not be used
static int ElementsGen(DisplayModel* dm) {
    return dm ? AtomicIntGet(&dm->GetEngine()->elementsGeneration) : 0;
}

static void StartImageDragDrop(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    IPageElement* el = win->imageDragElement;
    if (!el || win->imageDragElementGen != ElementsGen(dm)) {
        return;
    }
    RenderedBitmap* rb = dm->GetEngine()->GetImageForPageElement(el);
    if (!rb) {
        return;
    }
    HBITMAP srcBmp = rb->GetBitmap();
    HGLOBAL hPng = EncodeBitmapToPngGlobal(srcBmp);
    if (!hPng) {
        delete rb;
        return;
    }

    int maxEdge = DpiScale(kDragImageThumbnailSize);
    SIZE size{};
    HBITMAP thumb = CreateProportionalDragThumbnail(srcBmp, maxEdge, size);
    delete rb;
    POINT hot{size.cx / 2, size.cy / 2};
    if (thumb && win->imageDragPageNo > 0) {
        Rect screenRc = dm->CvtToScreen(win->imageDragPageNo, el->GetRect());
        if (screenRc.dx > 0 && screenRc.dy > 0) {
            int relX = limitValue(win->dragStart.x - screenRc.x, 0, screenRc.dx);
            int relY = limitValue(win->dragStart.y - screenRc.y, 0, screenRc.dy);
            hot.x = (int)((i64)relX * size.cx / screenRc.dx);
            hot.y = (int)((i64)relY * size.cy / screenRc.dy);
        }
    }
    TempStr path = EngineImagesGetPageFilePathTemp(dm->GetEngine(), win->imageDragPageNo);
    DoCanvasDragDrop(new ImageDataObject(hPng, path), thumb, size, hot);
}

// these can be global, as the mouse wheel can't affect more than one window at once
static int gDeltaPerLine = 0;
// set when WM_MOUSEWHEEL has been passed on (to prevent recursion)
static bool gWheelMsgRedirect = false;
static bool gInMouseWheelScroll = false;

#if IS_DEBUG
bool Canvas_UnitTestScrollLineAmount() {
    return ScrollLineAmount(16) == 16 && ScrollLineAmount(30) == 30 && ScrollLineAmount(1) == 1 &&
           ScrollLineAmount(0) == 16 && ScrollLineAmount(-1) == 16;
}
#endif

void CanvasSetCapture(MainWindow* win, bool capture) {
    if (!win->hwndCanvas) {
        return;
    }
    if (capture) {
        SetCapture(win->hwndCanvas);
        return;
    }
    if (GetCapture() == win->hwndCanvas) {
        ReleaseCapture();
    }
}

void CanvasStartTimer(MainWindow* win, int id, int ms) {
    SetTimer(win->hwndCanvas, id, ms, nullptr);
}

void CanvasKillTimer(MainWindow* win, int id) {
    KillTimer(win->hwndCanvas, id);
}

void CanvasTrackMouseLeave(MainWindow* win) {
    if (win->hwndCanvas) {
        TrackMouseLeave(win->hwndCanvas);
    }
}

void CanvasRelayoutAutoScroll(MainWindow* win) {
    if (win && win->hwndCanvas) {
        ReadingAutoScrollRelayout(win->hwndCanvas);
    }
}

// the rect's top-left in screen pixels; size unchanged
bool CanvasClientToScreen(MainWindow* win, Rect r, Rect& out) {
    if (!win->hwndCanvas) {
        return false;
    }
    Point p = HwndClientToScreen(win->hwndCanvas, r.TL());
    out = Rect(p.x, p.y, r.dx, r.dy);
    return true;
}

// --- smooth scroll frames ---

// WM_TIMER comes every 15.6 ms at best, whatever was asked for, and out of step
// with the screen: some frames show two steps, others none (#6719). So a thread
// waits for the screen's frames and asks the canvas for one step in each.

// the canvas that scrolls, null to pause
static void* volatile gScrollFrameHwnd = nullptr;
// posted kWmSmoothScrollFrame that wasn't handled yet
static AtomicBool gScrollFramePending = 0;
static HANDLE gScrollFrameWake = nullptr;

static void SmoothScrollFrameThread() {
    for (;;) {
        WaitForSingleObject(gScrollFrameWake, INFINITE);
        while (gScrollFrameHwnd) {
            auto t = TimeGet();
            HRESULT hr = DwmFlush();
            if (FAILED(hr) || TimeSinceInMs(t) < 1) {
                // no composition, or it doesn't wait (the display is off)
                Sleep(10);
            }
            HWND hwnd = (HWND)gScrollFrameHwnd;
            if (hwnd && !AtomicBoolSwap(&gScrollFramePending, true)) {
                PostMessageW(hwnd, kWmSmoothScrollFrame, 0, 0);
            }
        }
    }
}

// the frames go on while the wheel animation or middle-click auto-scroll runs
static void StopScrollFramesIfIdle(MainWindow* win) {
    if (win->scrollAnimActive || win->mouseAction == MouseAction::Scrolling) {
        return;
    }
    KillTimer(win->hwndCanvas, kSmoothScrollTimerID);
    InterlockedCompareExchangePointer(&gScrollFrameHwnd, nullptr, win->hwndCanvas);
}

void StopSmoothScroll(MainWindow* win) {
    if (!win) {
        return;
    }
    win->scrollAnimActive = false;
    StopScrollFramesIfIdle(win);
}

// the timer is for when the frames don't come: another window took them over
constexpr uint kSmoothScrollTimerMs = 50;

void CanvasStartSmoothScrollFrames(MainWindow* win) {
    win->scrollAnimLastTime = TimeGet();
    SetTimer(win->hwndCanvas, kSmoothScrollTimerID, kSmoothScrollTimerMs, nullptr);
    if (!gScrollFrameWake) {
        gScrollFrameWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!gScrollFrameWake) {
            return;
        }
        RunAsync(MkFunc0Void(SmoothScrollFrameThread), StrL("SmoothScrollFrames"));
    }
    // one posted to a window that is gone is never handled
    AtomicBoolSet(&gScrollFramePending, false);
    InterlockedExchangePointer(&gScrollFrameHwnd, win->hwndCanvas);
    SetEvent(gScrollFrameWake);
}

// xScrollSpeed / yScrollSpeed are pixels per this many ms. It is the speed
// middle-click auto-scroll always had: a 20 ms, later 10 ms, WM_TIMER that
// really fired every 15.6 ms, so a step came every ~31 ms or the speed was
// scaled for 10 ms ticks that took 15.6.
constexpr double kAutoScrollSpeedUnitMs = 31.25;

// middle-click auto-scroll, in step with the screen like the wheel (#6719)
static void AutoScrollStep(MainWindow* win, double dtMs) {
    // a frame that came late doesn't jump the page
    float scale = (float)(std::min(dtMs, 100.0) / kAutoScrollSpeedUnitMs);
    win->xScrollAccum += win->xScrollSpeed * scale;
    win->yScrollAccum += win->yScrollSpeed * scale;
    int dx = (int)win->xScrollAccum;
    int dy = (int)win->yScrollAccum;
    win->xScrollAccum -= (float)dx;
    win->yScrollAccum -= (float)dy;
    if (dx != 0 || dy != 0) {
        win->MoveDocBy(dx, dy);
    }
}

static void OnSmoothScrollFrame(MainWindow* win) {
    bool autoScroll = win->mouseAction == MouseAction::Scrolling;
    if (win->scrollAnimActive || autoScroll) {
        double dtMs = TimeSinceInMs(win->scrollAnimLastTime);
        win->scrollAnimLastTime = TimeGet();
        if (autoScroll) {
            AutoScrollStep(win, dtMs);
        }
        if (win->scrollAnimActive && SmoothScrollStep(win, dtMs)) {
            // not on every step: it competes with painting
            ReadAloudOnUserViewChanged(win);
        }
        // WM_PAINT waits for all other messages, which can be a frame or more
        UpdateWindow(win->hwndCanvas);
    } else {
        StopScrollFramesIfIdle(win);
    }
    // last, so that input gets its turn when painting takes longer than a frame
    AtomicBoolSet(&gScrollFramePending, false);
}

void UpdateDeltaPerLine() {
    ULONG ulScrollLines;
    BOOL ok = SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &ulScrollLines, 0);
    if (!ok) {
        return;
    }
    // ulScrollLines usually equals 3 or 0 (for no scrolling) or -1 (for page scrolling)
    // WHEEL_DELTA equals 120, so gDeltaPerLine will be 40
    gDeltaPerLine = 0;
    if (ulScrollLines == (ULONG)-1) {
        gDeltaPerLine = -1;
    } else if (ulScrollLines != 0) {
        gDeltaPerLine = WHEEL_DELTA / ulScrollLines;
    }
    // logf("SPI_GETWHEELSCROLLLINES: ulScrollLines=%d, gDeltaPerLine=%d\n", (int)ulScrollLines, gDeltaPerLine);
}

///// methods needed for FixedPageUI canvases with document loaded /////

static void OnVScroll(MainWindow* win, WPARAM wp) {
    DisplayModel* dm = win->AsFixed();
    if (ReportIf(!dm)) {
        return;
    }

    // Use overlay state whenever overlay mode is on — including SmartInvisible
    // (auto-hidden). Requiring IsOverlayScrollbarVisible() left keyboard scroll
    // updating nPos with redraw=false, so the bar never reappeared (issue #5850).
    bool overlayMode = ScrollbarsUseOverlay();
    bool useOverlay = overlayMode && win->overlayScrollV;
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    if (useOverlay) {
        OverlayScrollbarGetInfo(win->overlayScrollV, &si);
    } else {
        GetScrollInfo(win->hwndCanvas, SB_VERT, &si);
    }

    USHORT msg = LOWORD(wp);
    // for next-file-in-folder tip: scroll intent after handling the action
    bool scrollDown = (msg == SB_LINEDOWN || msg == SB_PAGEDOWN || msg == kSbHalfPageDown || msg == SB_BOTTOM);
    bool scrollUp = (msg == SB_LINEUP || msg == SB_PAGEUP || msg == kSbHalfPageUp || msg == SB_TOP);
    auto* ctrl = win->ctrl;
    int lineHeight = DpiScale(ScrollLineAmount(gSettings->scrollLineAmount));
    bool isFitPage = (kZoomFitPage == ctrl->GetZoomVirtual());
    if (!IsContinuous(ctrl->GetDisplayMode()) && isFitPage) {
        lineHeight = 1;
    }

    if (dm->UsesPageScrollbar()) {
        // In SinglePage mode, scrollbar position directly corresponds to page number
        int targetPage = ctrl->CurrentPageNo();

        switch (msg) {
            case SB_TOP:
                targetPage = 1;
                break;
            case SB_BOTTOM:
                targetPage = ctrl->PageCount();
                break;
            case SB_LINEUP:
                targetPage = std::max(1, targetPage - 1);
                break;
            case SB_LINEDOWN:
                targetPage = std::min(ctrl->PageCount(), targetPage + 1);
                break;
            case kSbHalfPageUp:
                targetPage = std::max(1, targetPage - 1);
                break;
            case kSbHalfPageDown:
                targetPage = std::min(ctrl->PageCount(), targetPage + 1);
                break;
            case SB_PAGEUP:
                targetPage = std::max(1, targetPage - 1);
                break;
            case SB_PAGEDOWN:
                targetPage = std::min(ctrl->PageCount(), targetPage + 1);
                break;
            case SB_THUMBTRACK:
                targetPage = si.nTrackPos + 1;
                break;
        }

        // Navigate to the target page
        if (targetPage != ctrl->CurrentPageNo()) {
            ctrl->GoToPage(targetPage, true);
            ReadAloudOnUserViewChanged(win);
        }
        if (scrollDown || scrollUp) {
            OnDocumentVerticalScrollIntent(win, scrollDown);
        }
        return;
    }

    // Read Columns: line and page steps go column by column; the thumb still
    // drags anywhere
    if (dm && dm->ReadsColumnsNow()) {
        int step = 0;
        int page = (int)si.nPage;
        switch (msg) {
            case SB_LINEUP:
                step = -lineHeight;
                break;
            case SB_LINEDOWN:
                step = lineHeight;
                break;
            case SB_PAGEUP:
                step = -page;
                break;
            case SB_PAGEDOWN:
                step = page;
                break;
            case kSbHalfPageUp:
                step = -page / 2;
                break;
            case kSbHalfPageDown:
                step = page / 2;
                break;
        }
        if (step != 0) {
            dm->ScrollYBy(step, true);
            ReadAloudOnUserViewChanged(win);
            OnDocumentVerticalScrollIntent(win, step > 0);
            return;
        }
    }

    // Page Up/Down follow the rotated stack. Arrow keys stay on this scrollbar.
    if (dm && dm->ScrollFollowsRotation() && msg != SB_LINEUP && msg != SB_LINEDOWN && msg != SB_THUMBTRACK) {
        bool handled = true;
        int span = dm->ContentScrollHorizontal() ? dm->GetViewPort().dx : dm->GetViewPort().dy;
        switch (msg) {
            case SB_TOP:
                dm->ScrollContentToEdge(false);
                break;
            case SB_BOTTOM:
                dm->ScrollContentToEdge(true);
                break;
            case SB_PAGEUP:
                dm->ScrollContentBy(-span, false);
                break;
            case SB_PAGEDOWN:
                dm->ScrollContentBy(span, false);
                break;
            case kSbHalfPageUp:
                dm->ScrollContentBy(-span / 2, false);
                break;
            case kSbHalfPageDown:
                dm->ScrollContentBy(span / 2, false);
                break;
            default:
                handled = false;
                break;
        }
        if (handled) {
            ReadAloudOnUserViewChanged(win);
            if (scrollDown || scrollUp) {
                OnDocumentVerticalScrollIntent(win, scrollDown);
            }
            return;
        }
    }

    // Original logic for other display modes

    // SmoothScroll eases wheel input and arrow-key / scrollbar line steps
    // (issue #4662). Page-up/down and thumb stay instant.
    bool isLineScroll = (msg == SB_LINEUP || msg == SB_LINEDOWN);
    bool useSmoothScroll = gSettings->smoothScroll && (gInMouseWheelScroll || isLineScroll);
    // While a smooth scroll is in flight the animation moves the view a bit at a
    // time, and ScrollYTo -> UpdateScrollbars keeps nPos on that lagging
    // position. Stepping from it discards the distance still to be travelled, so
    // a fast stream of wheel / key-repeat events advances only a fraction of
    // what the same events do with SmoothScroll off (issue #5857). Step from
    // the pending target instead, so they accumulate the same total distance.
    if (useSmoothScroll && win->scrollAnimActive) {
        si.nPos = win->scrollTargetY;
    }

    int currPos = si.nPos;
    int halfPage = (int)si.nPage / 2;
    switch (msg) {
        case SB_TOP:
            si.nPos = si.nMin;
            break;
        case SB_BOTTOM:
            si.nPos = si.nMax;

            break;
        case SB_LINEUP:
            si.nPos -= lineHeight;
            break;
        case SB_LINEDOWN:
            si.nPos += lineHeight;
            break;
        case kSbHalfPageUp:
            si.nPos -= halfPage;
            break;
        case kSbHalfPageDown:
            si.nPos += halfPage;
            break;
        case SB_PAGEUP:
            si.nPos -= (int)si.nPage;
            break;
        case SB_PAGEDOWN:
            si.nPos += (int)si.nPage;
            break;
        case SB_THUMBTRACK:
            si.nPos = si.nTrackPos;
            break;
    }
    // logf("OnVScroll: nPos: %d\n", si.nPos);

    // Set the position and then retrieve it.  Due to adjustments
    // by Windows it may not be the same as the value set.
    si.fMask = SIF_POS;
    bool showScrollbar = !ScrollbarsAreHidden();
    BOOL showWinScrollbar = showScrollbar && !overlayMode;
    BOOL showOverScrollbar = showScrollbar && useOverlay;
    if (useSmoothScroll) {
        // Don't hand the target to the scrollbar: the thumb would jump ahead of
        // the view and be pulled back by the next animation tick (which updates
        // it via ScrollYTo -> UpdateScrollbars as the view actually moves).
        // Clamp the way SetScrollInfo would have, so the target stays in range.
        int maxPos = si.nMax - (int)si.nPage + 1;
        si.nPos = limitValue(si.nPos, si.nMin, std::max(si.nMin, maxPos));
        // Still reveal the thin smart bar on wheel / key input (without moving
        // the thumb to the pending target). Mouse-move tracking alone is not
        // enough when the user scrolls with the wheel while the cursor is still
        // (#5859).
        if (showOverScrollbar) {
            OverlayScrollbarNotifyScroll(win->overlayScrollV);
        }
    } else {
        SetScrollInfo(win->hwndCanvas, SB_VERT, &si, showWinScrollbar);
        GetScrollInfo(win->hwndCanvas, SB_VERT, &si);
        if (showOverScrollbar) {
            OverlayScrollbarSetInfo(win->overlayScrollV, &si, TRUE);
        }
    }

    // If the position has changed or we're dealing with a touchpad scroll event,
    // scroll the window and update it
    if (si.nPos != currPos || msg == SB_THUMBTRACK) {
        if (useSmoothScroll) {
            StartOrUpdateSmoothScrollY(win, si.nPos);
        } else {
            // Page / thumb / programmatic scroll, or SmoothScroll off: apply immediately.
            StopSmoothScroll(win);
            win->AsFixed()->ScrollYTo(si.nPos);
            ReadAloudOnUserViewChanged(win);
        }
    }
    if (scrollDown || scrollUp) {
        OnDocumentVerticalScrollIntent(win, scrollDown);
    }
}

static void OnHScroll(MainWindow* win, WPARAM wp) {
    if (ReportIf(!win->AsFixed())) {
        return;
    }

    bool overlayMode = ScrollbarsUseOverlay();
    bool useOverlay = overlayMode && win->overlayScrollH;
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    if (useOverlay) {
        OverlayScrollbarGetInfo(win->overlayScrollH, &si);
    } else {
        GetScrollInfo(win->hwndCanvas, SB_HORZ, &si);
    }

    int currPos = si.nPos;
    USHORT msg = LOWORD(wp);
    int lineAmount = DpiScale(ScrollLineAmount(gSettings->scrollLineAmount));
    switch (msg) {
        case SB_LEFT:
            si.nPos = si.nMin;
            break;
        case SB_RIGHT:
            si.nPos = si.nMax;
            break;
        case SB_LINELEFT:
            si.nPos -= lineAmount;
            break;
        case SB_LINERIGHT:
            si.nPos += lineAmount;
            break;
        case SB_PAGELEFT:
            si.nPos -= (int)si.nPage;
            break;
        case SB_PAGERIGHT:
            si.nPos += (int)si.nPage;
            break;
        case SB_THUMBTRACK:
            si.nPos = si.nTrackPos;
            break;
    }

    // Set the position and then retrieve it.  Due to adjustments
    // by Windows it may not be the same as the value set.
    si.fMask = SIF_POS;
    SetScrollInfo(win->hwndCanvas, SB_HORZ, &si, !overlayMode);
    GetScrollInfo(win->hwndCanvas, SB_HORZ, &si);
    if (useOverlay) {
        OverlayScrollbarSetInfo(win->overlayScrollH, &si, TRUE);
    }

    // If the position has changed or we're dealing with a touchpad scroll event,
    // scroll the window and update it
    if (si.nPos != currPos || msg == SB_THUMBTRACK) {
        win->AsFixed()->ScrollXTo(si.nPos);
        ReadAloudOnUserViewChanged(win);
    }
}

static void DrawMovePattern(MainWindow* win, Point pt, Size size) {
    HWND hwnd = win->hwndCanvas;
    HDC hdc = GetDC(hwnd);
    auto [x, y] = pt;
    auto [dx, dy] = size;
    x += win->annotationBeingMovedOffset.x;
    y += win->annotationBeingMovedOffset.y;
    SetBrushOrgEx(hdc, x, y, nullptr);
    HBRUSH hbrushOld = (HBRUSH)SelectObject(hdc, win->brMovePattern);
    PatBlt(hdc, x, y, dx, dy, PATINVERT);
    SelectObject(hdc, hbrushOld);
    ReleaseDC(hwnd, hdc);
}

static void StartMouseDrag(MainWindow* win, int x, int y, bool right = false) {
    SetCapture(win->hwndCanvas);
    win->mouseAction = MouseAction::Dragging;
    win->dragRightClick = right;
    win->dragPrevPos = Point(x, y);
    if (GetCursor() && !SetLaserPointerCursor(win) && ShowDragHand(win)) {
        SetCursor(gCursorDrag);
    }
}

// Get the appropriate cursor for a resize handle
static LPWSTR GetCursorForResizeHandle(ResizeHandle handle) {
    switch (handle) {
        case ResizeHandle::TopLeft:
        case ResizeHandle::BottomRight:
            return IDC_SIZENWSE;
        case ResizeHandle::TopRight:
        case ResizeHandle::BottomLeft:
            return IDC_SIZENESW;
        case ResizeHandle::Top:
        case ResizeHandle::Bottom:
            return IDC_SIZENS;
        case ResizeHandle::Left:
        case ResizeHandle::Right:
            return IDC_SIZEWE;
        case ResizeHandle::LineStart:
        case ResizeHandle::LineEnd:
        case ResizeHandle::Vertex:
            return IDC_SIZEALL;
        default:
            return IDC_ARROW;
    }
}

// return true if this was annotation dragging
static bool StopDraggingAnnotation(MainWindow* win, int x, int y, bool aborted) {
    Annotation* annot = win->annotationBeingDragged;
    if (!annot) {
        return false;
    }
    DrawMovePattern(win, win->dragPrevPos, win->annotationBeingMovedSize);

    win->annotationBeingDragged = nullptr;
    if (aborted) {
        return true;
    }

    DisplayModel* dm = win->AsFixed();
    x += win->annotationBeingMovedOffset.x;
    y += win->annotationBeingMovedOffset.y;
    Point pt{x, y};
    int pageNo = dm->GetPageNoByPoint(pt);
    // we can only move annotation within the same page
    if (pageNo == PageNo(annot)) {
        Rect rScreen{x, y, 1, 1};
        RectF r = dm->CvtFromScreen(rScreen, pageNo);
        RectF ar = GetRect(annot);
        r.dx = ar.dx;
        r.dy = ar.dy;
        // logf("prev rect: x=%.2f, y=%.2f, dx=%.2f, dy=%.2f\n", ar.x, ar.y, ar.dx, ar.dy);
        // logf(" new rect: x=%.2f, y=%.2f, dx=%.2f, dy=%.2f\n", r.x, r.y, r.dx, r.dy);
        SetRect(annot, r);
        NotifyAnnotationsChanged(win->CurrentTab());
        MainWindowRerender(win);
        ToolbarUpdateStateForWindow(win, true);
        UpdateAnnotFilterToolbar(win);
    }
    return true;
}

// arrow keys nudge the selected annotation by a pixel, Shift+arrow by 10
bool NudgeSelectedAnnotation(MainWindow* win, WPARAM key) {
    constexpr int kNudgeStep = 1;
    constexpr int kNudgeStepShift = 10;

    Point dir;
    switch (key) {
        case VK_LEFT:
            dir = {-1, 0};
            break;
        case VK_RIGHT:
            dir = {1, 0};
            break;
        case VK_UP:
            dir = {0, -1};
            break;
        case VK_DOWN:
            dir = {0, 1};
            break;
        default:
            return false;
    }

    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    Annotation* annot = EditableSelectedAnnotation(tab);
    if (!dm || !AnnotationIsLive(annot) || win->annotationBeingDragged) {
        return false;
    }
    if (!AnnotationCanBeMoved(annot->type) || annot->type == AnnotationType::Widget) {
        return false;
    }

    // the screen step as a page-space offset (handles zoom and rotation);
    // moving in page space avoids rounding back to the old spot at odd zooms
    int step = DpiScale(IsShiftPressed() ? kNudgeStepShift : kNudgeStep);
    int pageNo = PageNo(annot);
    RectF ar = GetRect(annot);
    Point from = dm->CvtToScreen(pageNo, PointF{ar.x, ar.y});
    Point to{from.x + (dir.x * step), from.y + (dir.y * step)};
    if (dm->GetPageNoByPoint(to) != pageNo) {
        return true;
    }
    PointF pFrom = dm->CvtFromScreen(from, pageNo);
    PointF pTo = dm->CvtFromScreen(to, pageNo);
    RectF r = ar;
    r.x += pTo.x - pFrom.x;
    r.y += pTo.y - pFrom.y;
    SetRect(annot, r);

    // the selection box and edit toolbar follow right away, over the old page
    // bitmap; the page and the rest of the UI update once the keys pause
    HwndInvalidate(win->hwndCanvas);
    RepositionAnnotEditToolbar(win);
    if (win->annotationNudgeTab != tab || win->annotationNudgePageNo != pageNo) {
        FinishAnnotationNudge(win);
    }
    win->annotationNudgeTab = tab;
    win->annotationNudgePageNo = pageNo;
    SetTimer(win->hwndCanvas, kAnnotationNudgeTimerID, kAnnotationNudgeDelayMs, nullptr);
    return true;
}

// the debounced half of NudgeSelectedAnnotation
void FinishAnnotationNudge(MainWindow* win) {
    if (!win || !win->annotationNudgeTab) {
        return;
    }
    KillTimer(win->hwndCanvas, kAnnotationNudgeTimerID);
    WindowTab* tab = win->annotationNudgeTab;
    int pageNo = win->annotationNudgePageNo;
    win->annotationNudgeTab = nullptr;
    win->annotationNudgePageNo = 0;
    // the tab may have been closed meanwhile
    if (!VecContains(win->Tabs(), tab)) {
        return;
    }
    RerenderTabPage(tab, pageNo);
    NotifyAnnotationsChanged(tab);
    ToolbarUpdateStateForWindow(win, true);
}

static void StopAutoScroll(MainWindow* win);

static void StopMouseDrag(MainWindow* win, int x, int y, bool aborted) {
    if (GetCapture() != win->hwndCanvas) {
        return;
    }

    if (GetCursor()) {
        SetCanvasCursor(win, IDC_ARROW);
    }
    ReleaseCapture();

    if (StopDraggingAnnotation(win, x, y, aborted)) {
        return;
    }

    if (aborted) {
        return;
    }

    Size drag(x - win->dragPrevPos.x, y - win->dragPrevPos.y);
    win->MoveDocBy(drag.dx, -2 * drag.dy);
}

static bool StopAnnotationResize(MainWindow* win, bool aborted);

void CancelDrag(MainWindow* win) {
    if (PageGridDragActive()) {
        PageGridDragCancel();
        CanvasSetCapture(win, false);
        SetCanvasCursor(win, IDC_ARROW);
        return;
    }
    if (StopAnnotationResize(win, true)) {
        win->mouseAction = MouseAction::None;
        win->linkOnLastButtonDown = nullptr;
        SetCanvasCursor(win, IDC_ARROW);
        return;
    }
    auto pt = win->dragPrevPos;
    auto [x, y] = pt;
    // as ng: a selection ends as aborted, so a rectangle edit reverts
    bool selecting = win->mouseAction == MouseAction::Selecting || win->mouseAction == MouseAction::SelectingText;
    if (selecting && win->AsFixed()) {
        OnSelectionStop(win, x, y, true);
    } else {
        StopMouseDrag(win, x, y, true);
    }
    win->mouseAction = MouseAction::None;
    // a press on selected text / an image waits for a move to start an OLE
    // drag; without this a later button-less move would start one
    win->dragStartPending = false;
    win->textDragPending = false;
    win->imageDragPending = false;
    win->imageDragElement = nullptr;
    win->imageDragPageNo = -1;
    win->linkOnLastButtonDown = nullptr;
    win->annotationBeingDragged = nullptr;
    win->annotationBeingResized = false;
    SetCanvasCursor(win, IDC_ARROW);
}

bool IsDragDistance(int x1, int x2, int y1, int y2) {
    int dx = abs(x1 - x2);
    int dragDx = GetSystemMetrics(SM_CXDRAG);
    if (dx > dragDx) {
        return true;
    }

    int dy = abs(y1 - y2);
    int dragDy = GetSystemMetrics(SM_CYDRAG);
    return dy > dragDy;
}

// Forward declaration

// --- touch text selection (issue #538) --------------------------------------
// Everything here logs under "touch:" so a session on a real touchscreen can be
// read back from the log (run with -log -log-to-file <path>).

// How long a finger has to hold still before it counts as a long press.
// 500ms is the usual touch long-press (Chrome, Android). 300ms was too easy
// to trip while starting a scroll (issue #6006). The gesture engine only
// reports a contact once it has decided it is a pan, and the finger drifts
// while settling, so the GID_PAN path measures from when it comes to rest
// rather than from touch-down.
constexpr DWORD kTouchLongPressMs = 500;

// How long after a finger leaves the glass mouse moves are still assumed to be
// echoes of that touch rather than someone reaching for the mouse.
constexpr DWORD kTouchMouseTakeoverMs = 1000;

static Str TouchSelHandleName(TouchSelHandle h) {
    switch (h) {
        case TouchSelHandle::Start:
            return StrL("start");
        case TouchSelHandle::End:
            return StrL("end");
        default:
            return StrL("none");
    }
}

// This contact is scrolling, so a later pause must not become a long press
// (issue #6006).
static void MarkTouchPanDidScroll(MainWindow* win) {
    win->touchState.panDidScroll = true;
    KillTimer(win->hwndCanvas, kTouchLongPressTimerID);
}

static void ResetTouchLongPress(MainWindow* win) {
    win->touchState.longPressFired = false;
    win->touchState.panMovedOnce = false;
    win->touchState.panDidScroll = false;
    win->touchLongPressDone = false;
}

// A long press over a word selects it and puts a drag handle under each end.
// Returns true when it handled the press, i.e. the context menu should not
// open. x, y are canvas coordinates.
static bool OnTouchLongPress(MainWindow* win, int x, int y) {
    DisplayModel* dm = win->AsFixed();
    logf("touch: long press at %d,%d, dm=%d\n", x, y, (int)(dm != nullptr));
    if (!dm || !dm->textSelection) {
        return false;
    }
    if (!win->ctrl->ValidPageNo(dm->GetPageNoByPoint(Point(x, y)))) {
        return false;
    }
    // a long press replaces whatever a stray drag may have started
    if (win->mouseAction != MouseAction::None) {
        logf("touch: long press cancelling mouseAction=%d\n", (int)win->mouseAction);
        win->mouseAction = MouseAction::None;
        win->dragStartPending = false;
        win->selectingByWord = false;
        CanvasSetCapture(win, false);
        KillTimer(win->hwndCanvas, kSelectSmoothScrollTimerID);
    }

    return TouchSelectWordAt(win, x, y);
}

// the last left press only deselected an annotation, so a double-click it
// started must not act on the page
static bool gPressOnlyDeselected = false;

// Shift snaps a line end or polyline vertex. Mouse-up applies this too: SetCapture
// posts a move at the real cursor with no key flags, after the last drag sample.
static void UpdateDraggedLineOrVertex(MainWindow* win, DisplayModel* dm, int x, int y, WPARAM key) {
    Annotation* annot = win->annotationBeingDragged;
    if (!annot || !dm) {
        return;
    }
    auto handle = (ResizeHandle)win->resizeHandle;
    bool shift = IsShiftPressed() || bit::IsMaskSet(key, (WPARAM)MK_SHIFT);
    if (IsLineEndpointHandle(handle)) {
        int linePageNo = PageNo(annot);
        Point screenPt{x, y};
        if (shift) {
            Point fixed = handle == ResizeHandle::LineStart
                              ? dm->CvtToScreen(linePageNo, win->annotationOriginalLineEnd)
                              : dm->CvtToScreen(linePageNo, win->annotationOriginalLineStart);
            screenPt = SnapLineEndpoint(fixed, screenPt);
        }
        PointF pagePt = dm->CvtFromScreen(screenPt, linePageNo);
        if (handle == ResizeHandle::LineStart) {
            win->annotationLinePreviewStart = pagePt;
        } else {
            win->annotationLinePreviewEnd = pagePt;
        }
        return;
    }
    if (!IsVertexHandle(handle)) {
        return;
    }
    Vec<PointF>& pts = win->annotationVertexPreview;
    int idx = win->annotationResizeVertexIndex;
    if (idx < 0 || idx >= len(pts)) {
        return;
    }
    Point screenPt{x, y};
    // snap to the segment from the previous vertex (next one for the first)
    int anchor = idx > 0 ? idx - 1 : idx + 1;
    if (shift && anchor < len(pts)) {
        int polyPageNo = PageNo(annot);
        screenPt = SnapLineEndpoint(dm->CvtToScreen(polyPageNo, pts[anchor]), screenPt);
    }
    pts[idx] = dm->CvtFromScreen(screenPt, PageNo(annot));
}

static void OnMouseMove(MainWindow* win, int x, int y, WPARAM key) {
    if (EpubPreviewMove(win, {x, y})) {
        return;
    }
    if (LaserTrailOnMouseMove(win, x, y)) {
        return;
    }
    if (!(key & (MK_RBUTTON | MK_MBUTTON)) && MeasurementOnMove(win, Point{x, y})) {
        return;
    }
    if (ReadingBarOnMouseMove(win, x, y)) {
        return;
    }

    DisplayModel* dm = win->AsFixed();
    // ReportIf(!dm); // can happen if reload fails, we delete DisplayModel
    if (!dm) return;

    if (PageGridDragActive()) {
        PageGridDragMove(dm, x, y);
        SetCursorCached(PageGridCursorAxis(dm, x, y, true) == PageGridAxis::Height ? IDC_SIZENS : IDC_SIZEWE);
        return;
    }

    if (ContentEditOnMouseMove(win, x, y, (key & MK_SHIFT) != 0, (key & MK_LBUTTON) != 0)) {
        return;
    }
    if (AnnotationPlacementOnMouseMove(win, Point{x, y}, key)) {
        return;
    }

    if (win->touchSelDragging != TouchSelHandle::None) {
        DragTouchSelHandle(win, x, y);
        return;
    }
    if (win->lastInputWasTouch) {
        // a finger that wanders isn't holding still, so it isn't a long press
        int slop = DpiScale(10);
        if (abs(x - win->touchDownPos.x) > slop || abs(y - win->touchDownPos.y) > slop) {
            // Only kill the timer. Synthesized mouse moves around a touch can
            // carry a stale position, so this must not mark the contact as a
            // scroll or a still hold would never select.
            KillTimer(win->hwndCanvas, kTouchLongPressTimerID);
        }
    }
    if (win->touchSelHandles && !IsMouseMessageFromTouch()) {
        // A real mouse takes the handles away -- they're finger furniture --
        // while leaving the selection alone (issue #538). Windows also
        // synthesizes moves around a touch, untagged and sometimes carrying a
        // stale position, so anything arriving while a finger is on the glass
        // or has only just left doesn't count as the mouse taking over.
        DWORD sinceTouch = (DWORD)GetTickCount64() - win->touchLastActivityTime;
        if (win->touchPointerId >= 0 || sinceTouch < kTouchMouseTakeoverMs) {
            return;
        }
        logf("touch: mouse moved to %d,%d (%dms after touch), hiding selection handles\n", x, y, (int)sinceTouch);
        HideTouchSelHandles(win);
    }

    if (win->InPresentation()) {
        if (win->InBlankPresentation()) {
            // logf("OnMouseMove: hiding cursor because black screen or white screen\n");
            SetCursor((HCURSOR) nullptr);
            return;
        }

        bool showingCursor = (GetCursor() != nullptr);
        bool sameAsLastPos = win->dragPrevPos.Eq(x, y);
        // logf("OnMouseMove(): win->InPresentation() (%d, %d) showingCursor: %d, same as last pos: %d\n", x,
        // y,
        //     (int)showingCursor, (int)sameAsLastPos);
        if (!sameAsLastPos) {
            // shortly display the cursor if the mouse has moved and the cursor is hidden
            if (!showingCursor) {
                // logf("OnMouseMove: temporary showing cursor\n");
                if (win->mouseAction == MouseAction::None) {
                    SetCanvasCursor(win, IDC_ARROW);
                } else {
                    SendMessageW(win->hwndCanvas, WM_SETCURSOR, 0, 0);
                }
            }
            if (win->hideCursorOnNextMove) {
                win->hideCursorOnNextMove = false;
                SetTimer(win->hwndCanvas, kHideCursorTimerID, 1, nullptr);
            } else {
                // logf("OnMouseMove: starting kHideCursorTimerID\n");
                SetTimer(win->hwndCanvas, kHideCursorTimerID, kHideCursorDelayInMs, nullptr);
            }
        }
    }

    Point pos{x, y};
    int pageNo = dm->GetPageNoByPoint(pos);
    if (dm->ValidPageNo(pageNo)) {
        dm->GetEngine()->RequestTextExtraction(pageNo);
    }

    NotificationWnd* cursorPosNotif = GetNotificationForGroup(win, kNotifCursorPos);

    if (win->textDragPending) {
        if (!IsDragDistance(x, win->dragStart.x, y, win->dragStart.y)) {
            return;
        }
        // threshold met: initiate OLE drag-drop of selected text
        win->textDragPending = false;
        win->dragStartPending = false;
        CanvasSetCapture(win, false);
        StartTextDragDrop(win);
        return;
    }

    if (win->imageDragPending) {
        if (!IsDragDistance(x, win->dragStart.x, y, win->dragStart.y)) {
            return;
        }
        win->imageDragPending = false;
        win->dragStartPending = false;
        CanvasSetCapture(win, false);
        StartImageDragDrop(win);
        win->imageDragElement = nullptr;
        win->imageDragPageNo = -1;
        return;
    }

    if (win->dragStartPending) {
        if (!IsDragDistance(x, win->dragStart.x, y, win->dragStart.y)) {
            return;
        }
        win->dragStartPending = false;
        win->linkOnLastButtonDown = nullptr;
    }

    Point prevPos = win->dragPrevPos;
    switch (win->mouseAction) {
        case MouseAction::None: {
            Annotation* prev = win->annotationUnderCursor;
            // no hover effects for anything but the annotation being edited
            Annotation* locked = AnnotationLockingMouse(win);
            if (locked) {
                bool onLocked = dm->GetAnnotationAtPos(pos, locked) == locked;
                win->annotationUnderCursor = onLocked ? locked : nullptr;
                if (win->annotationUnderCursor != prev) {
                    ScheduleRepaint(win, 0);
                }
                RemoveNotificationsForGroup(win, kNotifAnnotation);
                HideAnnotationHoverOverlay(win);
                break;
            }
            // the highlighter only selects text: annotations get no hover
            bool highlighter = IsPlacingHighlighterAnnotation(win);
            Annotation* annot = highlighter ? nullptr : dm->GetAnnotationAtPos(pos, nullptr);
            bool editPdf = win->pdfAnnotationsToolbarEnabled && !highlighter;
            int srcPageNo = -1;
            IPageElement* el = dm->GetElementAtPos(pos, &srcPageNo);
            if (el && el->Is(kindPageElementDest) && gSettings->disableLinks) {
                el = nullptr;
            }
            int hoverDelayMs = gSettings->citationHoverDelay;
            if (annot != prev) {
                if (editPdf) {
                    ScheduleRepaint(win, 0);
                }
            }
            RemoveNotificationsForGroup(win, kNotifAnnotation);
            win->annotationUnderCursor = annot;
            if (IsCommentHoverTarget(win, annot)) {
                CommentHoverArmTimer(win);
            }
            if (editPdf) {
                UpdateAnnotationHoverOverlay(win, &pos);
            } else {
                HideAnnotationHoverOverlay(win);
            }

            RefHoverOnCanvasMouseMove(win->refHover, win->hwndCanvas, win->ctrl, win->linkHandler, dm, x, y, el,
                                      srcPageNo, hoverDelayMs, AnnotationTakesHover(win));
            break;
        }

        case MouseAction::Scrolling: {
            win->annotationUnderCursor = nullptr;
            HideAnnotationHoverOverlay(win);
            UpdateMiddleClickScrollSpeed(win, Point{x, y});
            break;
        }
        case MouseAction::SelectingText:
            if (GetCursor()) {
                SetCursorCached(IDC_IBEAM);
            }
            [[fallthrough]];
        case MouseAction::Selecting: {
            win->annotationUnderCursor = nullptr;
            HideAnnotationHoverOverlay(win);
            if (win->selectionDragEdge != SelectionDragEdge::None) {
                // move / resize existing rectangular selection
                UpdateRectangularSelectionEdit(win, x, y);
                SetCursorCached(CursorIdForSelectionEdge(win->selectionDragEdge));
            } else {
                // creating a new selection from the start corner
                win->selectionRect.dx = x - win->selectionRect.x;
                win->selectionRect.dy = y - win->selectionRect.y;
                win->selectionMeasure = dm->CvtFromScreen(win->selectionRect).Size();
            }
            OnSelectionEdgeAutoscroll(win, x, y);
            ScheduleRepaint(win, 0);
            break;
        }
        case MouseAction::Dragging: {
            Annotation* annot = win->annotationBeingDragged;
            if (annot) {
                if (win->annotationBeingResized) {
                    // During resize, calculate and apply new rectangle in real-time
                    win->dragPrevPos = pos;
                    // Keep the resize cursor active during resize
                    auto handle = (ResizeHandle)win->resizeHandle;
                    SetCursorCached(GetCursorForResizeHandle(handle));

                    if (IsLineEndpointHandle(handle) || IsVertexHandle(handle)) {
                        // Overlay only: leave the PDF page bitmap alone until the drag ends.
                        UpdateDraggedLineOrVertex(win, dm, x, y, key);
                        ScheduleRepaint(win, 0);
                    } else if (win->annotationResizeOutlineOnly) {
                        // Outline only: writing the annotation re-lays out its
                        // text and re-renders the page, far too slow to do on
                        // every mouse move.
                        win->annotationResizePreviewRect = CalculateResizedRect(win, x, y);
                        ScheduleRepaint(win, 0);
                    } else {
                        RectF newRect = CalculateResizedRect(win, x, y);
                        SetRect(annot, newRect);
                        // Keep the bounds indicator tracking the pointer using the
                        // existing page bitmap. Re-render the PDF only after the
                        // resize has been idle for a moment.
                        ScheduleRepaint(win, 0);
                        win->annotationResizeRerenderTimer = SetTimer(win->hwndCanvas, kAnnotationResizeRerenderTimerID,
                                                                      kAnnotationResizeRerenderDelayMs, nullptr);
                        ReportIf(!win->annotationResizeRerenderTimer);
                    }
                } else {
                    Size size = win->annotationBeingMovedSize;
                    DrawMovePattern(win, prevPos, size);
                    DrawMovePattern(win, pos, size);
                }
            } else {
                win->MoveDocBy(win->dragPrevPos.x - x, win->dragPrevPos.y - y);
            }
            break;
        }
    }
    win->dragPrevPos = pos;

    if (cursorPosNotif) {
        UpdateCursorPositionHelper(win, pos, cursorPosNotif);
    }
}

static void StartAnnotationDrag(MainWindow* win, Annotation* annot, Point& pt) {
    win->annotationBeingDragged = annot;
    DisplayModel* dm = win->AsFixed();
    CreateMovePatternLazy(win);
    RectF r = GetRect(annot);
    int pageNo = PageNo(annot);
    Rect rScreen = dm->CvtToScreen(pageNo, r);
    win->annotationBeingMovedSize = {rScreen.dx, rScreen.dy};
    int offsetX = rScreen.x - pt.x;
    int offsetY = rScreen.y - pt.y;
    win->annotationBeingMovedOffset = Point{offsetX, offsetY};
    DrawMovePattern(win, pt, win->annotationBeingMovedSize);
}

static void StartAnnotationResize(MainWindow* win, Annotation* annot, Point& pt, ResizeHandle handle) {
    CancelAnnotationResizeRerender(win);
    // the drag rewrites the annotation on every mouse move; one undo step
    BeginPdfEditOperation(win, "Resize annotation");
    win->annotationBeingDragged = annot;
    win->annotationBeingResized = true;
    // A completed right-click leaves dragRightClick set. This is a new
    // left-button drag; otherwise its button-up is mistaken for a right drag
    // and the annotation keeps resizing as the unpressed mouse moves (#5933).
    win->dragRightClick = false;
    win->resizeHandle = (int)handle;
    win->dragStart = pt;
    RectF r = GetRect(annot);
    win->annotationOriginalRect = r;
    win->annotationResizePreviewRect = r;
    // free text lays its text out again on every write; keep the drag to the
    // outline and write the annotation once, when the drag ends
    win->annotationResizeOutlineOnly =
        annot->type == AnnotationType::FreeText && !IsLineEndpointHandle(handle) && !IsVertexHandle(handle);
    win->annotationOriginalLineStart = {};
    win->annotationOriginalLineEnd = {};
    win->annotationLinePreviewStart = {};
    win->annotationLinePreviewEnd = {};
    win->annotationResizeVertexIndex = -1;
    VecReset(win->annotationVertexPreview);
    if (annot->type == AnnotationType::Line) {
        GetLinePoints(annot, win->annotationOriginalLineStart, win->annotationOriginalLineEnd);
        win->annotationLinePreviewStart = win->annotationOriginalLineStart;
        win->annotationLinePreviewEnd = win->annotationOriginalLineEnd;
    } else if (IsPolyVertexType(annot->type)) {
        win->annotationVertexPreview = GetVertices(annot);
        win->annotationResizeVertexIndex = GetPolyVertexAt(win->AsFixed(), pt, annot);
    }
    win->annotationResizeAspectRatio = 0;
    if (annot->type == AnnotationType::Stamp && r.dx > 0 && r.dy > 0) {
        // Rubber stamps are regenerated at a fixed aspect ratio by MuPDF;
        // preserving image-stamp aspect also avoids distortion.
        win->annotationResizeAspectRatio = r.dx / r.dy;
    }
    SetCapture(win->hwndCanvas);
    win->mouseAction = MouseAction::Dragging;
    win->dragPrevPos = pt;
}

static bool StopAnnotationResize(MainWindow* win, bool aborted) {
    if (!win->annotationBeingResized) {
        return false;
    }

    Annotation* annot = win->annotationBeingDragged;
    auto handle = (ResizeHandle)win->resizeHandle;
    PointF lineStart = win->annotationLinePreviewStart;
    PointF lineEnd = win->annotationLinePreviewEnd;
    bool outlineOnly = win->annotationResizeOutlineOnly;
    RectF previewRect = win->annotationResizePreviewRect;
    win->annotationBeingResized = false;
    win->annotationResizeOutlineOnly = false;
    win->annotationBeingDragged = nullptr;
    CancelAnnotationResizeRerender(win);

    // Release mouse capture and reset cursor
    CanvasSetCapture(win, false);
    SetCanvasCursor(win, IDC_ARROW);

    // a rectangle resize writes the annotation on every mouse move: put it back
    bool wroteRect = !outlineOnly && !IsLineEndpointHandle(handle) && !IsVertexHandle(handle);
    if (aborted && wroteRect && AnnotationIsLive(annot) && GetRect(annot) != win->annotationOriginalRect) {
        SetRect(annot, win->annotationOriginalRect);
        EndPdfEditOperation(win);
        MainWindowRerender(win);
        return true;
    }
    if (aborted || !annot) {
        EndPdfEditOperation(win);
        ScheduleRepaint(win, 0);
        return true;
    }

    if (IsLineEndpointHandle(handle)) {
        SetLinePoints(annot, lineStart, lineEnd);
    } else if (IsVertexHandle(handle)) {
        SetVertices(annot, win->annotationVertexPreview);
    } else if (outlineOnly) {
        SetRect(annot, previewRect);
    }

    // Other rectangle resizes already wrote the annot during mouse move.
    EndPdfEditOperation(win);
    NotifyAnnotationsChanged(win->CurrentTab());
    MainWindowRerender(win);
    ToolbarUpdateStateForWindow(win, true);
    UpdateAnnotFilterToolbar(win);

    return true;
}

// Windows has no triple-click message, so we detect it ourselves: a left button
// down shortly after (and near) the double-click that selected a word (#694)
static DWORD gLastWordSelectTime = 0;
static Point gLastWordSelectPos;

static bool IsTripleClick(int x, int y) {
    if ((DWORD)GetMessageTime() - gLastWordSelectTime > GetDoubleClickTime()) {
        return false;
    }
    int dx = abs(x - gLastWordSelectPos.x);
    int dy = abs(y - gLastWordSelectPos.y);
    return dx <= GetSystemMetrics(SM_CXDOUBLECLK) && dy <= GetSystemMetrics(SM_CYDOUBLECLK);
}

static bool MouseHasCtrl(WPARAM key) {
    return IsCtrlPressed() || bit::IsMaskSet(key, (WPARAM)MK_CONTROL);
}

static void OpenOrSelectEditAnnotation(WindowTab* tab, Annotation* annot, Point clickPt) {
    if (!tab || !annot) {
        return;
    }
    DisplayModel* dm = tab->win ? tab->win->AsFixed() : nullptr;
    if (dm && AnnotationIsTextMarkup(annot->type)) {
        // the toolbar starts at the click, not at the (maybe multi-line) bounds
        SetAnnotEditToolbarClickPos(annot, dm->CvtFromScreen(clickPt, PageNo(annot)));
    }
    SetSelectedAnnotation(tab, annot);
    HideAnnotationHoverOverlay(tab->win);
}

// MouseMode zoom: the press draws a rectangle, the release zooms (or with
// Ctrl a click zooms out and a drag leaves a rectangle selection)
static void StartMarqueeZoom(MainWindow* win, int x, int y, WPARAM key, bool isCtrl) {
    win->marqueeZoomPending = true;
    win->marqueeZoomCtrl = isCtrl;
    OnSelectionStart(win, x, y, key, true);
}

static void OnMouseLeftButtonDown(MainWindow* win, int x, int y, WPARAM key) {
    if (EpubPreviewDown(win, {x, y})) {
        return;
    }
    if (MeasurementOnClick(win, Point{x, y}, (key & MK_CONTROL) != 0)) {
        return;
    }
    // lf("Left button clicked on %d %d", x, y);
    gPressOnlyDeselected = false;
    win->marqueeZoomPending = false;
    win->marqueeZoomCtrl = false;
    if (IsRightDragging(win)) {
        return;
    }

    HideToolbarHoverDropdown(win);

    if (ReadingBarOnLeftDown(win, x, y)) {
        return;
    }
    if (MarginGapsOnLeftDown(win, x, y)) {
        return;
    }
    if (SigMarksOnLeftDown(win, x, y)) {
        return;
    }

    if (ContentEditOnMouseDown(win, x, y)) {
        return;
    }
    if (AnnotationPlacementOnLeftDown(win, Point{x, y}, key)) {
        return;
    }
    if (LaserTrailOnLeftDown(win, x, y)) {
        return;
    }

    RefHoverOnCanvasLeftButtonDown(win->refHover, win->hwndCanvas);

    if (MouseAction::Scrolling == win->mouseAction) {
        StopAutoScroll(win);
        return;
    }

    if (win->mouseAction != MouseAction::None) {
        // this can be MouseAction::SelectingText (4)
        // can't reproduce it so far
        logf("OnMouseLeftButtonDown: win->mouseAction=%d\n", (int)win->mouseAction);
        // ReportIf(win->mouseAction != MouseAction::Idle);
        win->mouseAction = MouseAction::None;
        return;
    }

    HwndSetFocus(win->hwndFrame);
    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);
    Point pt{x, y};

    // placing a new signature: the next drag draws the box, a click puts a
    // default-size one at the pointer (issue #5967). Consume the press so it
    // doesn't toggle a form field or start a text selection.
    if (IsPlacingSignature(win)) {
        win->dragStartPending = true;
        win->dragStart = pt;
        OnSelectionStart(win, x, y, key, true);
        return;
    }

    // Configure Page Grid is open, or Alt is held: a press on a grid line
    // resizes that cell instead of selecting text.
    if ((IsPageGridDialogOpen() || IsAltPressed()) && PageGridDragStart(dm, x, y)) {
        SetCapture(win->hwndCanvas);
        return;
    }

    // Edit PDF with an annotation selected: a press anywhere but on that
    // annotation or its resize handles only deselects it
    Annotation* locked = AnnotationLockingMouse(win);
    if (locked) {
        bool onHandle =
            AnnotationCanBeResized(locked->type) && GetResizeHandleAt(win, pt, locked) != ResizeHandle::None;
        bool onLocked = dm->GetAnnotationAtPos(pt, locked) == locked;
        if (!onHandle && !onLocked) {
            if (!AnnotContentsEditJustEnded()) {
                SetSelectedAnnotation(win->CurrentTab(), nullptr);
            }
            gPressOnlyDeselected = true;
            return;
        }
        // one that can't be moved has nothing to drag. Text markup is the
        // exception: a press on it still selects the text under it (#6166)
        if (!onHandle && !AnnotationCanBeMoved(locked->type) && !AnnotationIsTextMarkup(locked->type)) {
            return;
        }
    }

    // remember how this sequence started: WM_CONTEXTMENU, which a long press
    // turns into, doesn't say whether a finger or a mouse produced it
    win->lastInputWasTouch = IsMouseMessageFromTouch();
    win->touchDownPos = pt;
    win->touchDownTime = (DWORD)GetMessageTime();
    if (win->lastInputWasTouch) {
        logf("touch: down at %d,%d, handles=%d, mouseAction=%d\n", x, y, (int)win->touchSelHandles,
             (int)win->mouseAction);
        // when touch arrives as mouse messages rather than gestures, this is
        // what turns a held finger into a long press (issue #538). Skip if
        // WM_POINTER is already timing this contact -- a late synthesized
        // mouse-down must not restart the hold or un-mark a scroll.
        if (win->touchPointerId < 0) {
            ResetTouchLongPress(win);
            SetTimer(win->hwndCanvas, kTouchLongPressTimerID, kTouchLongPressMs, nullptr);
        }
    }

    // grabbing a touch selection handle drags that end of the selection rather
    // than starting a new one (issue #538)
    TouchSelHandle handle = locked ? TouchSelHandle::None : HitTestTouchSelHandle(win, x, y);
    if (handle != TouchSelHandle::None) {
        logf("touch: grabbed %s handle at %d,%d\n", TouchSelHandleName(handle), x, y);
        win->touchSelDragging = handle;
        win->mouseAction = MouseAction::None;
        SetCapture(win->hwndCanvas);
        return;
    }

    WindowTab* tab = win->CurrentTab();
    // PDF form filling: clicking a checkbox / radio-button toggles it; clicking a
    // text or choice field starts in-place editing. Widgets are hit-tested on
    // their own list (GetWidgetAtPos), separate from markup annotations. Consume
    // the click in either case so it doesn't start a drag/selection.
    Annotation* widget = locked ? nullptr : dm->GetWidgetAtPos(pt);
    if (ToggleFormButton(widget)) {
        MainWindowRerender(win);
        win->mouseAction = MouseAction::None;
        return;
    }
    if (StartFormFieldEdit(win, widget)) {
        win->mouseAction = MouseAction::None;
        return;
    }
    // an unsigned signature field is there to be signed: open Sign Document on
    // it rather than making the user find the command in a menu (issue #5964)
    if (StartSignatureFieldSigning(win, widget)) {
        win->mouseAction = MouseAction::None;
        return;
    }

    // Resize handles sit outside the selected annotation's rect. Check them
    // before hit-testing other annotations: otherwise an overlapping annot
    // steals the click, selection jumps, and we resize the wrong one (#5818).
    ResizeHandle resizeHandle = ResizeHandle::None;
    Annotation* editable = EditableSelectedAnnotation(tab);
    if (editable && AnnotationCanBeResized(editable->type)) {
        resizeHandle = GetResizeHandleAt(win, pt, editable);
    }
    if (resizeHandle != ResizeHandle::None) {
        StartAnnotationResize(win, editable, pt, resizeHandle);
        win->dragStartPending = true;
        win->dragStart = pt;
        win->textDragPending = false;
        return;
    }

    // the highlighter only selects text: a click never picks an annotation
    Annotation* annot =
        IsPlacingHighlighterAnnotation(win) ? nullptr : dm->GetAnnotationAtPos(pt, tab->selectedAnnotation);
    if (MouseHasCtrl(key) && annot && tab && !win->pdfAnnotationsToolbarEnabled) {
        EnablePdfAnnotationsToolbar(win);
        // showing the Edit PDF toolbar re-lays out the page, so pt no longer
        // points where it did: select only, the next press drags (#6550)
        OpenOrSelectEditAnnotation(tab, annot, pt);
        win->textDragPending = false;
        return;
    }
    bool editPdf = win->pdfAnnotationsToolbarEnabled;
    if (editPdf && annot && !AnnotationCanBeMoved(annot->type)) {
        // highlight / underline / squiggly / strike-out sit on text. A plain
        // click starts a selection (issue #6166); Ctrl+click still selects.
        bool clickThrough = AnnotationIsTextMarkup(annot->type) && !MouseHasCtrl(key);
        if (!clickThrough) {
            OpenOrSelectEditAnnotation(tab, annot, pt);
            win->textDragPending = false;
            return;
        }
    }
    bool isMoveableAnnot = annot && AnnotationCanBeMoved(annot->type) && annot->type != AnnotationType::Widget;
    // Selecting / dragging an annotation is Edit PDF (Ctrl+click turns that
    // on above). A click outside that mode must stay a page click. An
    // annotation already selected (just created) can still be dragged.
    if (isMoveableAnnot && !editPdf && annot != editable) {
        isMoveableAnnot = false;
    }
    if (isMoveableAnnot && annot != tab->selectedAnnotation) {
        // clicking a shape annotation selects it, so it can be moved /
        // resized right away. Only these: the text markup annotations
        // (highlight and friends) lie on top of text, where a click has to
        // stay a click on the text
        SetSelectedAnnotation(tab, annot);
    }

    if (isMoveableAnnot) {
        StartAnnotationDrag(win, annot, pt);
    } else {
        // Clicking empty page while a shape is in size-edit must leave that
        // mode on mouse-down. Mouse-up used to skip deselect when the press
        // moved past SM_CXDRAG and became a page pan (issue #5933).
        if (tab && tab->selectedAnnotation) {
            // a click that ended a contents edit is spent on ending it; the
            // annotation the text was written to stays selected
            bool keepSelected = AnnotContentsEditJustEnded();
            if (!keepSelected) {
                SetSelectedAnnotation(tab, nullptr);
            }
            // over text, keep going so the press can start a selection even
            // if a highlight was selected (issue #6166)
            if (keepSelected || !dm->IsOverText(pt)) {
                return;
            }
        }
        ReportIf(win->linkOnLastButtonDown);
        IPageElement* pageEl = dm->GetElementAtPos(pt, nullptr);
        if (pageEl && pageEl->Is(kindPageElementDest) && !gSettings->disableLinks) {
            win->linkOnLastButtonDown = pageEl;
            win->linkOnLastButtonDownGen = ElementsGen(dm);
        }
    }

    win->dragStartPending = true;
    win->dragStart = pt;
    win->textDragPending = false;

    // - without modifiers, clicking on text starts a text selection
    //   and clicking somewhere else starts a drag
    // - pressing Shift forces dragging
    // - pressing Ctrl forces a rectangular selection
    // - pressing Ctrl+Shift forces text selection
    // - not having CopySelection permission forces dragging
    bool isShift = IsShiftPressed();
    bool isCtrl = IsCtrlPressed();
    bool canCopy = HasPermission(Perm::CopySelection);
    bool isOverText = win->AsFixed()->IsOverText(pt);
    // hand and marquee zoom don't select with a plain press, so they don't
    // drag text or images out either
    MouseMode mouseMode = GetMouseMode();
    bool selectsText = mouseMode == MouseMode::Default || mouseMode == MouseMode::Select;

    // triple-click selects the whole line (issue #694). Must come before the
    // "already selected text" check below, because the 3rd click lands inside
    // the word that the 2nd click (double-click) just selected.
    if (selectsText && canCopy && !isShift && !isCtrl && isOverText && IsTripleClick(x, y)) {
        int pageNo = dm->GetPageNoByPoint(pt);
        if (win->ctrl->ValidPageNo(pageNo)) {
            PointF ptf = dm->CvtFromScreen(pt, pageNo);
            dm->textSelection->SelectLineAt(pageNo, ptf.x, ptf.y);
            UpdateTextSelection(win, false);
            win->selectingByWord = false; // a drag now extends by glyph, not word
            win->showSelection = true;
            win->selectionRect = Rect(x, y, 0, 0);
            win->mouseAction = MouseAction::SelectingText;
            win->dragStartPending = false;
            SetCapture(win->hwndCanvas);
            SetTimer(win->hwndCanvas, kSelectSmoothScrollTimerID, kSelectSmoothScrollDelayInMs, nullptr);
            ScheduleRepaint(win, 0);
            gLastWordSelectTime = 0; // so a 4th click doesn't re-trigger
        }
        return;
    }

    // Move / resize an existing rectangular (Ctrl+drag) selection, like the crop
    // rectangle in the save-crop-resize image dialog. Before the drag-out check
    // below: a rectangle is usually drawn over text, and that check would claim
    // every press inside it, so the rectangle could never be moved or resized.
    // Dragging out has nothing to offer here anyway -- a rectangular selection
    // holds no glyphs (that is what IsRectangularSelection tests).
    if (canCopy && !isShift && !isCtrl && IsRectangularSelection(win)) {
        SelectionDragEdge edge = HitTestRectangularSelection(win, x, y);
        if (edge != SelectionDragEdge::None) {
            if (StartRectangularSelectionEdit(win, x, y, edge)) {
                return;
            }
        }
    }

    // if clicking on already selected text, prepare for drag-out instead of new selection
    if (selectsText && canCopy && !isShift && !isCtrl && isOverText && win->showSelection &&
        IsPointInSelection(win, pt)) {
        win->textDragPending = true;
        win->linkOnLastButtonDown = nullptr;
        SetCapture(win->hwndCanvas);
        return;
    }

    // if clicking on an image, prepare for image drag-out. skip full-page
    // images (e.g. scanned pages), where click-and-drag should pan instead.
    if (selectsText && canCopy && !isShift && !isCtrl && !isOverText) {
        int elPageNo = -1;
        IPageElement* pageEl = dm->GetElementAtPos(pt, &elPageNo);
        if (pageEl && pageEl->Is(kindPageElementImage) && !IsFullPageImage(dm, pageEl, elPageNo)) {
            win->imageDragPending = true;
            win->imageDragElement = pageEl;
            win->imageDragElementGen = ElementsGen(dm);
            win->imageDragPageNo = elPageNo;
            win->linkOnLastButtonDown = nullptr;
            SetCapture(win->hwndCanvas);
            return;
        }
    }

    // A finger doesn't rubber-band: dragging pans the page and a long press
    // selects, so letting touch start a selection here only flashes a
    // rectangle before the gesture takes over (issue #538).
    bool isTouch = win->lastInputWasTouch;
    if (mouseMode == MouseMode::Zoom && !isShift && !isTouch && !isMoveableAnnot) {
        StartMarqueeZoom(win, x, y, key, isCtrl);
        return;
    }
    // select: where there's no text, a drag selects instead of panning (#6444).
    // hand: a drag pans over text too
    bool panOffText = mouseMode != MouseMode::Select;
    bool panAll = mouseMode == MouseMode::Hand;
    bool startDrag = resizeHandle != ResizeHandle::None || isMoveableAnnot || !canCopy || isTouch ||
                     (isShift || panAll || (!isOverText && panOffText)) && !isCtrl;
    if (startDrag) {
        StartMouseDrag(win, x, y);
    } else {
        OnSelectionStart(win, x, y, key);
    }
}

static void OnMouseLeftButtonUp(MainWindow* win, int x, int y, WPARAM key) {
    if (EpubPreviewUp(win, {x, y})) {
        return;
    }
    if (LaserTrailOnLeftUp(win, x, y, key)) {
        return;
    }
    if (win->measurementToolbar) {
        return;
    }
    if (ReadingBarOnLeftUp(win)) {
        return;
    }

    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);

    if (PageGridDragActive()) {
        PageGridDragMove(dm, x, y);
        PageGridDragEnd();
        CanvasSetCapture(win, false);
        return;
    }

    if (ContentEditOnMouseUp(win, x, y, (key & MK_SHIFT) != 0)) {
        return;
    }
    if (AnnotationPlacementOnLeftUp(win, Point{x, y}, key)) {
        return;
    }

    if (win->lastInputWasTouch) {
        DWORD heldMs = (DWORD)GetMessageTime() - win->touchDownTime;
        logf("touch: up at %d,%d after %dms, dragging=%s, mouseAction=%d\n", x, y, (int)heldMs,
             TouchSelHandleName(win->touchSelDragging), (int)win->mouseAction);
    }
    KillTimer(win->hwndCanvas, kTouchLongPressTimerID);
    // let go of a touch selection handle; the handles stay up so the selection
    // can be adjusted again (issue #538)
    if (win->touchSelDragging != TouchSelHandle::None) {
        win->touchSelDragging = TouchSelHandle::None;
        CanvasSetCapture(win, false);
        return;
    }

    // click on selected text without dragging: clear selection
    if (win->textDragPending) {
        win->textDragPending = false;
        win->dragStartPending = false;
        CanvasSetCapture(win, false);
        DeleteOldSelectionInfo(win, true);
        return;
    }

    // A click on an EPUB illustration opens a preview. A drag still exports it.
    if (win->imageDragPending) {
        win->imageDragPending = false;
        win->imageDragElement = nullptr;
        win->imageDragPageNo = -1;
        win->dragStartPending = false;
        CanvasSetCapture(win, false);
        if (!IsDragDistance(x, win->dragStart.x, y, win->dragStart.y)) {
            OpenEpubPreview(win, {x, y});
        }
        return;
    }

    auto ma = win->mouseAction;
    if (MouseAction::None == ma || IsRightDragging(win)) {
        return;
    }

    // Left-up during middle-click / CmdStartAutoScroll mode stops auto-scroll.
    // Also covers the crash-report case of a left-up after the down was lost
    // (different hwnd, focus change, etc.) — just reset cleanly.
    if (MouseAction::Scrolling == ma) {
        StopAutoScroll(win);
        return;
    }

    // Click without move: dragStartPending is still true, so this is a click not a drag.
    bool didDragMouse = !win->dragStartPending || IsDragDistance(x, win->dragStart.x, y, win->dragStart.y);
    if (MouseAction::Dragging == ma) {
        if (win->annotationBeingResized) {
            if (didDragMouse) {
                UpdateDraggedLineOrVertex(win, dm, x, y, key);
            }
            StopAnnotationResize(win, !didDragMouse);
        } else {
            StopMouseDrag(win, x, y, !didDragMouse);
        }
    } else {
        OnSelectionStop(win, x, y, !didDragMouse);
        // a marquee zoom rectangle only says where to zoom. With Ctrl it stays
        // a rectangle selection
        if (win->marqueeZoomPending && didDragMouse && !win->marqueeZoomCtrl) {
            win->marqueeZoomPending = false;
            win->mouseAction = MouseAction::None;
            Rect rc = win->selectionRect;
            DeleteOldSelectionInfo(win, true);
            ZoomToScreenRect(win, rc);
            return;
        }
        if (MouseAction::Selecting == ma && win->showSelection) {
            win->selectionMeasure = dm->CvtFromScreen(win->selectionRect).Size();
        }
        AnnotationPlacementOnSelectionStop(win);
        if (FinishSignaturePlacement(win, x, y, !didDragMouse)) {
            win->mouseAction = MouseAction::None;
            return;
        }
    }

    win->mouseAction = MouseAction::None;

    if (ma == MouseAction::Dragging) {
        SendMessageW(win->hwndCanvas, WM_SETCURSOR, 0, 0);
    }
    Point pt(x, y);
    int pageNo = dm->GetPageNoByPoint(pt);
    PointF ptPage = dm->CvtFromScreen(pt, pageNo);

    IPageElement* link = win->linkOnLastButtonDown;
    if (win->linkOnLastButtonDownGen != ElementsGen(dm)) {
        link = nullptr;
    }
    win->linkOnLastButtonDown = nullptr;

    WindowTab* tab = win->CurrentTab();
    if (didDragMouse) {
        // no-op
        return;
    }

    if (win->InBlankPresentation()) {
        /* return from white/black screens in presentation mode */
        win->ChangePresentationMode(WindowMode::Presentation);
        return;
    }
    // Full-page images pan on drag. A stationary click can still enlarge them.
    if (!link && !win->marqueeZoomPending && !MouseHasCtrl(key) && !(key & MK_SHIFT) && OpenEpubPreview(win, pt)) {
        return;
    }
    DdeNotifyPageClicked(win, pageNo, ptPage);

    // Hit-test the click, not annotationUnderCursor: that is last-move hover
    // and is stale when WM_MOUSEMOVE did not run (or returned early because
    // dragStartPending was still set from the create gesture). Using it
    // re-selected the new stamp when clicking empty page (issue #5933).
    // the highlighter only selects text: a click never picks an annotation
    Annotation* clickedAnnot = IsPlacingHighlighterAnnotation(win)
                                   ? nullptr
                                   : dm->GetAnnotationAtPos(pt, tab ? tab->selectedAnnotation : nullptr);
    if (MouseHasCtrl(key) && clickedAnnot && tab) {
        EnablePdfAnnotationsToolbar(win);
    }
    bool editPdf = win->pdfAnnotationsToolbarEnabled;

    // In Edit PDF mode a click selects the annotation and shows its toolbar.
    // Text markup clicks through on button-down so that a drag still selects
    // the glyphs underneath (issue #6166), but a plain click ends up here.
    if (clickedAnnot && tab && editPdf) {
        OpenOrSelectEditAnnotation(tab, clickedAnnot, pt);
        return;
    }

    IPageDestination* dest = link ? link->AsLink() : nullptr;
    Kind destKind = dest ? dest->GetKind() : nullptr;
    // FileAttachment is also a dest; open it instead of the #4790 comment card.
    bool openEmbedded = destKind == kindDestinationLaunchEmbedded;

    // Outside Edit PDF mode a click on an annotation did nothing. Show its
    // text, so a long comment can be read without the editing UI (issue #4790)
    if (!openEmbedded && clickedAnnot && tab && !MouseHasCtrl(key) && AnnotationHasText(clickedAnnot)) {
        if (ShowAnnotationTextPopup(win, clickedAnnot)) {
            return;
        }
    }

    if (clickedAnnot && tab && clickedAnnot == tab->selectedAnnotation) {
        return;
    }

    // clicking next to a selected annotation deselects it. Without this the
    // resize handles stayed up and the only ways out of "editing its size"
    // were Esc or a right click (issue #5933)
    if (tab && tab->selectedAnnotation && !AnnotContentsEditJustEnded()) {
        SetSelectedAnnotation(tab, nullptr);
    }

    if (link && link->GetRect().Contains(ptPage)) {
        /* follow an active link */
        // highlight the clicked link (as a reminder of the last action once the user returns)
        Kind kind = destKind;
        if (IsLaunchLinkKind(kind)) {
            DeleteOldSelectionInfo(win, true);
            tab->selectionOnPage = SelectionOnPage::FromRectangle(dm, dm->CvtToScreen(pageNo, link->GetRect()));
            win->showSelection = tab->selectionOnPage != nullptr;
            ScheduleRepaint(win, 0);
        }
        SetCanvasCursor(win, IDC_ARROW);

        // Ctrl+click on internal link: open in new tab and navigate there
        bool isInternal = !IsLaunchLinkKind(kind) && kindDestinationJsMenu != kind;
        if (IsCtrlPressed() && dest && isInternal && tab->filePath) {
            LoadArgs args(tab->filePath, win);
            args.showWin = true;
            args.noPlaceWindow = true;
            args.forceReuse = false;
            MainWindow* newWin = LoadDocument(&args);
            if (newWin && newWin->IsDocLoaded()) {
                newWin->linkHandler->ScrollTo(dest);
            }
            return;
        }

        // an EPUB footnote link shows the note in a popup instead of jumping to it
        if (dest && dest->isNoteRef &&
            RefHoverShowNoteRef(win->refHover, win->hwndCanvas, win->ctrl, win->linkHandler, dm, x, y, link)) {
            return;
        }

        if (!FollowSplitLink(win, dest)) {
            win->ctrl->HandleLink(dest, win->linkHandler);
        }
        // win->linkHandler->GotoLink(dest);
        return;
    }

    // marquee zoom: a click that isn't on a link zooms a step in, or out with Ctrl
    if (win->marqueeZoomPending) {
        win->marqueeZoomPending = false;
        ZoomStepAtPoint(win, pt, win->marqueeZoomCtrl);
        return;
    }

    if (win->showSelection) {
        // A click that wasn't a drag, on empty space (clicking text starts a new
        // selection instead): drop the selection, like every other text UI does.
        // This used to go through ClearSearchResult(), which cleared the
        // selection as a side effect until #5737 made find highlights and the
        // selection independent -- leaving Esc as the only way out (issue #5881)
        DeleteOldSelectionInfo(win, true);
        ScheduleRepaint(win, 0);
        return;
    }

    if (win->fwdSearchMark.show && gSettings->forwardSearch.highlightPermanent) {
        /* if there's a permanent forward search mark, hide it */
        win->fwdSearchMark.show = false;
        ScheduleRepaint(win, 0);
        return;
    }

    // Click the left/right fifth of the canvas to turn the page (issue #1203).
    // Presentation mode has its own click-to-turn below. Manga (R2L) reverses
    // the sides so left still advances.
    if (gSettings && gSettings->clickEdgeToTurnPage && tab && tab->ctrl &&
        win->windowMode != WindowMode::Presentation) {
        Rect rc = HwndClientRect(win->hwndCanvas);
        if (rc.dx > 0) {
            int edgeDx = rc.dx / 5;
            bool r2l = dm && dm->GetDisplayR2L();
            bool goPrev = x < edgeDx;
            bool goNext = x >= rc.dx - edgeDx;
            if (r2l) {
                goPrev = x >= rc.dx - edgeDx;
                goNext = x < edgeDx;
            }
            if (goPrev) {
                tab->ctrl->GoToPrevPage();
                ReadAloudOnUserViewChanged(win);
                return;
            }
            if (goNext) {
                tab->ctrl->GoToNextPage();
                ReadAloudOnUserViewChanged(win);
                return;
            }
        }
    }

    if (win->windowMode == WindowMode::Presentation) {
        /* in presentation mode, change pages on left/right-clicks */
        if ((key & MK_SHIFT)) {
            tab->ctrl->GoToPrevPage();
        } else {
            tab->ctrl->GoToNextPage();
        }
        ReadAloudOnUserViewChanged(win);
        return;
    }
}

static void OnMouseLeftButtonDblClk(MainWindow* win, int x, int y, WPARAM key) {
    if (EpubPreviewDown(win, {x, y})) {
        return;
    }
    if (MeasurementOnClick(win, Point{x, y}, (key & MK_CONTROL) != 0)) {
        return;
    }
    // lf("Left button clicked on %d %d", x, y);
    if (ContentEditOnDoubleClick(win, x, y)) {
        return;
    }
    if (AnnotationPlacementOnLeftDblClk(win, Point{x, y})) {
        return;
    }
    if (gPressOnlyDeselected) {
        // the first click deselected another annotation; free text still edits (#6387)
        gPressOnlyDeselected = false;
        if (!IsPlacingHighlighterAnnotation(win)) {
            StartFreeTextInPlaceEditAt(win, Point{x, y});
        }
        return;
    }
    // while an annotation is selected, double-clicking it (to edit free text in
    // place) is the only double-click there is
    Annotation* locked = AnnotationLockingMouse(win);
    if (locked) {
        DisplayModel* dmLocked = win->AsFixed();
        bool onLocked = dmLocked && dmLocked->GetAnnotationAtPos(Point{x, y}, locked) == locked;
        if (onLocked && Type(locked) == AnnotationType::FreeText) {
            StartFreeTextInPlaceEdit(win, locked);
        }
        return;
    }
    // a double-click on free text edits its text where it sits on the page
    if (!IsPlacingHighlighterAnnotation(win) && StartFreeTextInPlaceEditAt(win, Point{x, y})) {
        return;
    }
    auto isLeft = bit::IsMaskSet(key, (WPARAM)MK_LBUTTON);
    if (gSettings->enableTeXEnhancements && !gDisableInteractiveInverseSearch && isLeft) {
        bool dontSelect = OnInverseSearch(win, x, y);
        if (dontSelect) {
            return;
        }
    }

    DisplayModel* dm = win->AsFixed();
    // note: before 3.5 double-click used to turn 2 pages
    // OnMouseLeftButtonDown(win, x, y, key);
    Point mousePos = Point(x, y);
    bool isOverText = dm->IsOverText(mousePos);

    if (isLeft && (win->IsFullScreenOrPresentation())) {
        // in fullscreen we allow to exit by tapping in upper right corner
        constexpr int kCornerSize = 64;
        Rect r = HwndClientRect(win->hwndCanvas);
        if (!isOverText && (x >= (r.dx - kCornerSize)) && (y < kCornerSize)) {
            ExitFullScreen(win);
            return;
        }
    }

    // hand and marquee zoom don't select words: the second click is a press
    // like the first
    MouseMode mouseMode = GetMouseMode();
    if (mouseMode == MouseMode::Hand || mouseMode == MouseMode::Zoom) {
        OnMouseLeftButtonDown(win, x, y, key);
        return;
    }

    int elementPageNo = -1;
    IPageElement* pageEl = dm->GetElementAtPos(mousePos, &elementPageNo);
    if (isOverText) {
        int pageNo = dm->GetPageNoByPoint(mousePos);
        if (win->ctrl->ValidPageNo(pageNo)) {
            PointF pt = dm->CvtFromScreen(mousePos, pageNo);
            // Ctrl+double-click adds the word to what was selected
            if (MouseHasCtrl(key)) {
                RestoreSelectionToAddTo(win);
            }
            dm->textSelection->SelectWordAt(pageNo, pt.x, pt.y);
            UpdateTextSelection(win, false);
            // remember this double-click so a quick 3rd click nearby is detected
            // as a triple-click (line selection, issue #694)
            gLastWordSelectTime = (DWORD)GetMessageTime();
            gLastWordSelectPos = Point(x, y);
            // keep the gesture active so dragging after the double-click extends
            // the selection a word at a time (issue #4761). dragStartPending is
            // cleared so that releasing without dragging keeps the whole word.
            win->selectingByWord = true;
            win->showSelection = true;
            win->selectionRect = Rect(x, y, 0, 0);
            win->mouseAction = MouseAction::SelectingText;
            win->dragStartPending = false;
            SetCapture(win->hwndCanvas);
            SetTimer(win->hwndCanvas, kSelectSmoothScrollTimerID, kSelectSmoothScrollDelayInMs, nullptr);
            ScheduleRepaint(win, 0);
        }
        return;
    }

    if (!pageEl) {
        return;
    }
    if (pageEl->Is(kindPageElementDest)) {
        if (gSettings->disableLinks) {
            return;
        }
        // speed up navigation in a file where navigation links are in a fixed position
        OnMouseLeftButtonDown(win, x, y, key);
    } else if (pageEl->Is(kindPageElementImage)) {
        // select an image that could be copied to the clipboard
        Rect rc = dm->CvtToScreen(elementPageNo, pageEl->GetRect());

        DeleteOldSelectionInfo(win, true);
        win->CurrentTab()->selectionOnPage = SelectionOnPage::FromRectangle(dm, rc);
        win->showSelection = win->CurrentTab()->selectionOnPage != nullptr;
        ScheduleRepaint(win, 0);
    }
}

// every way out of middle-click auto-scroll: the speeds, the timer and the
// cursor go with the mode, or a quick restart scrolls at the old speed
static void StopAutoScroll(MainWindow* win) {
    win->mouseAction = MouseAction::None;
    win->xScrollSpeed = 0;
    win->yScrollSpeed = 0;
    win->xScrollAccum = 0;
    win->yScrollAccum = 0;
    StopScrollFramesIfIdle(win);
    SetCanvasCursor(win, IDC_ARROW);
}

static void OnMouseMiddleButtonDown(MainWindow* win, int x, int y, WPARAM /*key*/) {
    // Handle message by recording placement then moving document as mouse moves.

    if (win->mouseAction == MouseAction::None) {
        win->mouseAction = MouseAction::Scrolling;

        win->dragStartPending = true;
        // record current mouse position, the farther the mouse is moved
        // from this position, the faster we scroll the document
        win->dragStart = Point(x, y);
        SetCanvasCursor(win, IDC_SIZEALL);
    } else if (win->mouseAction == MouseAction::Scrolling) {
        StopAutoScroll(win);
    }
}

// Begin (or, if already active, end) middle-click-style auto-scroll anchored at
// canvas client point (x, y). Shared by the middle mouse button and by
// CmdStartAutoScroll, so auto-scroll can be triggered without a middle button.
static void ToggleAutoScroll(MainWindow* win, int x, int y) {
    win->xScrollAccum = 0;
    win->yScrollAccum = 0;
    OnMouseMiddleButtonDown(win, x, y, 0);
    if (win->mouseAction == MouseAction::Scrolling) {
        CanvasStartSmoothScrollFrames(win);
    }
}

// CmdStartAutoScroll entry point: start/stop auto-scroll anchored at the current
// cursor position, exactly as a middle-click there would. Move the cursor away
// from that point to scroll; invoke again (or middle-click, or change focus) to stop.
void StartAutoScrollAtCursor(MainWindow* win) {
    if (!win || !win->AsFixed()) {
        return;
    }
    ReadingAutoScrollStop(win);
    Point pt = HwndGetCursorPos(win->hwndCanvas);
    ToggleAutoScroll(win, pt.x, pt.y);
}

static void OnMouseMiddleButtonUp(MainWindow* win, WPARAM /*key*/) {
    // a middle-click that started auto-scrolling and then moved is a drag, and
    // releasing it ends the scroll; releasing without moving leaves auto-scroll
    // latched on, which is what dragStartPending still being set means
    if (win->mouseAction == MouseAction::Scrolling && !win->dragStartPending) {
        StopAutoScroll(win);
    }
}

static void OnMouseRightButtonDown(MainWindow* win, int x, int y) {
    // lf("Right button clicked on %d %d", x, y);
    if (AnnotationPlacementOnRightDown(win)) {
        return;
    }
    // while an annotation is selected, only it has a context menu
    Annotation* locked = AnnotationLockingMouse(win);
    if (locked && win->AsFixed() && win->AsFixed()->GetAnnotationAtPos(Point{x, y}, locked) != locked) {
        return;
    }
    if (MouseAction::Scrolling == win->mouseAction) {
        StopAutoScroll(win);
    } else if (win->mouseAction != MouseAction::None) {
        return;
    }
    if (ReportIf(!win->AsFixed())) {
        return;
    }

    HwndSetFocus(win->hwndFrame);

    win->dragStartPending = true;
    win->dragStart = Point(x, y);

    StartMouseDrag(win, x, y, true);
}

static void OnMouseRightButtonUp(MainWindow* win, int x, int y, WPARAM key) {
    if (ReportIf(!win->AsFixed())) {
        return;
    }
    // A held finger is delivered as a right-click, which would open the context
    // menu on top of the word the hold just selected (issue #538)
    if (win->touchSuppressContextMenu) {
        win->touchSuppressContextMenu = false;
        logf("touch: swallowing the right-click that followed the long press\n");
        if (IsRightDragging(win)) {
            StopMouseDrag(win, x, y, true);
            win->mouseAction = MouseAction::None;
        }
        return;
    }
    if (!IsRightDragging(win)) {
        return;
    }

    int isDragXOrY = IsDragDistance(x, win->dragStart.x, y, win->dragStart.y);
    bool didDragMouse = !win->dragStartPending || isDragXOrY;
    StopMouseDrag(win, x, y, !didDragMouse);

    win->mouseAction = MouseAction::None;
    SendMessageW(win->hwndCanvas, WM_SETCURSOR, 0, 0);

    if (didDragMouse) {
        /* pass */;
    } else if (win->windowMode == WindowMode::Presentation) {
        if ((key & MK_CONTROL)) {
            OnWindowContextMenu(win, x, y);
        } else if ((key & MK_SHIFT)) {
            win->ctrl->GoToNextPage();
        } else {
            win->ctrl->GoToPrevPage();
        }
        ReadAloudOnUserViewChanged(win);
    }
    /* return from white/black screens in presentation mode */
    else if (win->InBlankPresentation()) {
        win->ChangePresentationMode(WindowMode::Presentation);
    } else {
        OnWindowContextMenu(win, x, y);
    }
}

static void OnMouseRightButtonDblClick(MainWindow* win, int x, int y, WPARAM key) {
    if (win->InPresentation() && !(key & ~MK_RBUTTON)) {
        // in presentation mode, right clicks turn the page,
        // make two quick right clicks (AKA one double-click) turn two pages
        OnMouseRightButtonDown(win, x, y);
        return;
    }
}

#ifdef DRAW_PAGE_SHADOWS
constexpr int kBorderSize = 1;
constexpr int kShadowOffset = 4;
constexpr COLORREF kColPageShadow = RGB(0x40, 0x40, 0x40);
constexpr COLORREF kColPageFrame = RGB(0x88, 0x88, 0x88);
static void PaintPageFrameAndShadow(HDC hdc, Rect& bounds, Rect& pageRect, bool presentation, Color /*bgCol*/) {
    // Frame info
    Rect frame = bounds;
    frame.Inflate(kBorderSize, kBorderSize);

    // Shadow info
    Rect shadow = frame;
    shadow.Offset(kShadowOffset, kShadowOffset);
    if (frame.x < 0) {
        // the left of the page isn't visible, so start the shadow at the left
        int diff = std::min(-pageRect.x, kShadowOffset);
        shadow.x -= diff;
        shadow.dx += diff;
    }
    if (frame.y < 0) {
        // the top of the page isn't visible, so start the shadow at the top
        int diff = std::min(-pageRect.y, kShadowOffset);
        shadow.y -= diff;
        shadow.dy += diff;
    }

    // Draw shadow
    if (!presentation) {
        AutoDeleteBrush brush = CreateSolidBrush(kColPageShadow);
        HdcFillRect(hdc, shadow, brush);
    }

    // Draw frame
    AutoDeleteGdiObj<HPEN> pe(CreatePen(PS_SOLID, 1, presentation ? TRANSPARENT : kColPageFrame));
    AutoDeleteBrush brush = CreateSolidBrush(gCurrentTheme->window.backgroundColor);
    SelectObject(hdc, pe);
    SelectObject(hdc, brush);
    Rectangle(hdc, frame.x, frame.y, frame.x + frame.dx, frame.y + frame.dy);
}
#else
static void PaintPageFrameAndShadow(HDC hdc, Rect& bounds, Rect& /*pageRect*/, bool /*presentation*/, Color bgCol) {
    AutoDeletePen pen(CreatePen(PS_NULL, 0, 0));
    AutoDeleteBrush brush(CreateSolidBrush(bgCol));
    AutoRestorePen restorePen(hdc, pen);
    AutoRestoreGdiObject restoreBrush(hdc, brush);
    Rectangle(hdc, bounds.x, bounds.y, bounds.x + bounds.dx + 1, bounds.y + bounds.dy + 1);
}
#endif

// CmdTogglePageGrid: dotted graph paper on the page (issue #4398).
// Session-only, not saved. Overlay on top of the page bitmap (normal PDFs
// are opaque, so this cannot sit under glyphs). Fixed-page documents only.
static bool gShowPageGrid = false;

bool ShowPageGrid() {
    return gShowPageGrid;
}

void TogglePageGrid() {
    gShowPageGrid = !gShowPageGrid;
}

void SetShowPageGrid(bool on) {
    gShowPageGrid = on;
}

/* debug code to visualize links and images (can block while rendering) */
static void DebugOutlinePageElements(DisplayModel* dm, HDC hdc, bool images) {
    Rect viewPortRect(Point(), dm->GetViewPort().Size());
    Kind elementKind = images ? kindPageElementImage : kindPageElementDest;

    // blue for links, green for images, so both can be on at once
    Color col = images ? MkRgb(0x00, 0xa0, 0x00) : kColBlue;
    AutoRestoreGdiObject autoPen(hdc, CreatePen(PS_SOLID, 1, col), true);

    for (int pageNo = dm->PageCount(); pageNo >= 1; --pageNo) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || !pi->isShown || 0.0 == pi->visibleRatio) {
            continue;
        }

        // don't block the paint (and the whole UI) behind a busy render thread
        // just to outline links; they get drawn on the next repaint
        Vec<IPageElement*> els;
        dm->GetEngine()->TryGetElements(pageNo, &els);

        for (auto& el : els) {
            if (!el->Is(elementKind)) {
                continue;
            }
            Rect rect = dm->CvtToScreen(pageNo, el->GetRect());
            Rect isect = viewPortRect.Intersect(rect);
            if (!isect.IsEmpty()) {
                isect.Inflate(2, 2);
                HdcDrawRect(hdc, isect);
            }
        }
    }
}

static void DebugShowLinks(DisplayModel* dm, HDC hdc) {
    if (gShowImages) {
        DebugOutlinePageElements(dm, hdc, true);
    }
    if (!gSettings->showLinks) {
        return;
    }
    DebugOutlinePageElements(dm, hdc, false);
}

/* debug code to visualize the area "Fit Content" zoom would fit to, without
   actually switching the zoom. When no content box is detected we outline the
   whole page, which is the same fallback PageSizeAfterRotation() uses */

static uint PdfPageBoxLabelFormat(PdfPageBoxKind kind) {
    switch (kind) {
        case PdfPageBoxKind::Crop:
            return DT_RIGHT | DT_TOP | DT_SINGLELINE;
        case PdfPageBoxKind::Trim:
            return DT_RIGHT | DT_BOTTOM | DT_SINGLELINE;
        case PdfPageBoxKind::Bleed:
            return DT_LEFT | DT_BOTTOM | DT_SINGLELINE;
        case PdfPageBoxKind::Art:
            return DT_CENTER | DT_TOP | DT_SINGLELINE;
        case PdfPageBoxKind::Media:
        default:
            return DT_LEFT | DT_TOP | DT_SINGLELINE;
    }
}

static Rect PdfPageBoxLabelRect(const Rect& box, PdfPageBoxKind kind) {
    Point p = PdfPageBoxLabelPos(box, kind);
    constexpr int kW = 44;
    constexpr int kH = 14;
    switch (kind) {
        case PdfPageBoxKind::Crop:
            return Rect(p.x - kW, p.y, kW, kH);
        case PdfPageBoxKind::Trim:
            // Bottom-right, above p (like Bleed). Drawing below the box clips
            // "trim" off the last/only page (#6005).
            return Rect(p.x - kW, p.y - kH, kW, kH);
        case PdfPageBoxKind::Bleed:
            return Rect(p.x, p.y - kH, kW, kH);
        case PdfPageBoxKind::Art:
            return Rect(p.x - (kW / 2), p.y, kW, kH);
        case PdfPageBoxKind::Media:
        default:
            return Rect(p.x, p.y, kW, kH);
    }
}

// Keep the label fully inside bounds so a box flush with the viewport
// does not clip the last few letters.
static Rect ClampRectTo(const Rect& r, const Rect& bounds) {
    Rect o = r;
    if (o.dx > bounds.dx) {
        o.dx = bounds.dx;
    }
    if (o.dy > bounds.dy) {
        o.dy = bounds.dy;
    }
    if (o.x < bounds.x) {
        o.x = bounds.x;
    }
    if (o.y < bounds.y) {
        o.y = bounds.y;
    }
    if (o.Right() > bounds.Right()) {
        o.x = bounds.Right() - o.dx;
    }
    if (o.Bottom() > bounds.Bottom()) {
        o.y = bounds.Bottom() - o.dy;
    }
    return o;
}

// Drawing limits. Appearance (spacing, color, style) lives in
// FixedPageUI.PageGrid; showing the overlay is session-only.
constexpr int kPageGridMinMinorPx = 6;
constexpr int kPageGridMinMajorPx = 4;
constexpr int kPageGridMaxDots = 8000;
constexpr int kPageGridMaxLines = 800;

static int PageGridScreenDist(Point a, Point b) {
    int dx = a.x - b.x;
    int dy = a.y - b.y;
    if (dx < 0) {
        dx = -dx;
    }
    if (dy < 0) {
        dy = -dy;
    }
    return dx > dy ? dx : dy;
}

static void PageGridStroke(HDC hdc, DisplayModel* dm, int pageNo, PointF a, PointF b) {
    Point sa = dm->CvtToScreen(pageNo, a);
    Point sb = dm->CvtToScreen(pageNo, b);
    MoveToEx(hdc, sa.x, sa.y, nullptr);
    LineTo(hdc, sb.x, sb.y);
}

static void PaintPageGridSlanted(DisplayModel* dm, HDC hdc, int pageNo, const Rect& bounds, const RectF& vis,
                                 const RectF& box, const PageGridDraw& g, HBRUSH br, HPEN penMinor, HPEN penMajor) {
    bool drawMinor = false;
    if (!PageGridSlantVisible(dm, pageNo, g, box, drawMinor)) {
        return;
    }
    Vec<PageGridSeg> segs;
    PageGridSlantedSegs(g, box, vis, drawMinor, segs);
    int saved = SaveDC(hdc);
    IntersectClipRect(hdc, bounds.x, bounds.y, bounds.x + bounds.dx, bounds.y + bounds.dy);
    SetBkMode(hdc, TRANSPARENT);
    for (PageGridSeg& s : segs) {
        if (s.dot) {
            Point pt = dm->CvtToScreen(pageNo, PointF(s.x0, s.y0));
            int sz = s.major ? 3 : 1;
            int o = sz / 2;
            RECT rc = {pt.x - o, pt.y - o, pt.x - o + sz, pt.y - o + sz};
            FillRect(hdc, &rc, br);
            continue;
        }
        SelectObject(hdc, s.major ? penMajor : penMinor);
        PageGridStroke(hdc, dm, pageNo, PointF(s.x0, s.y0), PointF(s.x1, s.y1));
    }
    RestoreDC(hdc, saved);
}

// Graph-paper overlay in page space, clipped to the visible page.
// Style "dots": 1px minor / 3px major at intersections.
// Style "dotted" / "solid": H/V lines (major heavier). Skips comics.
static void PaintPageGrid(DisplayModel* dm, HDC hdc) {
    EngineBase* engine = dm->GetEngine();
    if (!engine || engine->isImageCollection) {
        return;
    }
    PageGridDraw g = GetPageGridDraw();
    float minorX = g.widthPt / (float)g.subdiv;
    float minorY = g.heightPt / (float)g.subdiv;
    if (minorX <= 0.f || minorY <= 0.f) {
        return;
    }
    Rect viewPort(Point(), dm->GetViewPort().Size());
    HBRUSH br = CreateSolidBrush(g.color);
    if (!br) {
        return;
    }
    HPEN penMinor = CreatePen(g.style == PageGridStyleKind::Solid ? PS_SOLID : PS_DOT, 1, g.color);
    int majorWidth = g.style == PageGridStyleKind::Solid ? 2 : 1;
    HPEN penMajor = CreatePen(PS_SOLID, majorWidth, g.color);

    for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || !pi->isShown || 0.0 == pi->visibleRatio) {
            continue;
        }
        Rect bounds = pi->pageOnScreen.Intersect(viewPort);
        if (bounds.IsEmpty()) {
            continue;
        }
        RectF box = engine->PageMediabox(pageNo);
        if (box.IsEmpty()) {
            continue;
        }
        RectF vis = dm->CvtFromScreen(bounds, pageNo).Intersect(box);
        if (vis.IsEmpty()) {
            continue;
        }

        float ox = box.x + g.offsetXPt;
        float oy = box.y + g.offsetYPt;
        if (!PageGridIsUpright(g.slantDeg)) {
            PaintPageGridSlanted(dm, hdc, pageNo, bounds, vis, box, g, br, penMinor, penMajor);
            continue;
        }
        Point p0 = dm->CvtToScreen(pageNo, PointF(ox, oy));
        Point px = dm->CvtToScreen(pageNo, PointF(ox + minorX, oy));
        Point py = dm->CvtToScreen(pageNo, PointF(ox, oy + minorY));
        int cell = std::min(PageGridScreenDist(p0, px), PageGridScreenDist(p0, py));
        if (cell * g.subdiv < kPageGridMinMajorPx) {
            continue;
        }
        bool drawMinor = cell >= kPageGridMinMinorPx;
        float stepX = drawMinor ? minorX : g.widthPt;
        float stepY = drawMinor ? minorY : g.heightPt;

        float x0 = PageGridAlignDown(vis.x, ox, stepX);
        float y0 = PageGridAlignDown(vis.y, oy, stepY);
        float x1 = vis.x + vis.dx;
        float y1 = vis.y + vis.dy;
        int nx = (int)((x1 - x0) / stepX) + 2;
        int ny = (int)((y1 - y0) / stepY) + 2;
        if (drawMinor) {
            bool tooMany = g.style == PageGridStyleKind::Dots ? (nx > 0 && ny > 0 && nx * ny > kPageGridMaxDots)
                                                              : (nx + ny > kPageGridMaxLines);
            if (tooMany) {
                drawMinor = false;
                stepX = g.widthPt;
                stepY = g.heightPt;
                x0 = PageGridAlignDown(vis.x, ox, stepX);
                y0 = PageGridAlignDown(vis.y, oy, stepY);
                nx = (int)((x1 - x0) / stepX) + 2;
                ny = (int)((y1 - y0) / stepY) + 2;
            }
        }

        int saved = SaveDC(hdc);
        IntersectClipRect(hdc, bounds.x, bounds.y, bounds.x + bounds.dx, bounds.y + bounds.dy);
        SetBkMode(hdc, TRANSPARENT);
        if (g.style == PageGridStyleKind::Dots) {
            for (float y = y0; y <= y1 + 0.01f; y += stepY) {
                bool yMajor = !drawMinor || PageGridIsMajor(y, oy, minorY, g.subdiv);
                for (float x = x0; x <= x1 + 0.01f; x += stepX) {
                    Point pt = dm->CvtToScreen(pageNo, PointF(x, y));
                    bool major = !drawMinor || (yMajor && PageGridIsMajor(x, ox, minorX, g.subdiv));
                    int sz = major ? 3 : 1;
                    int o = sz / 2;
                    RECT rc = {pt.x - o, pt.y - o, pt.x - o + sz, pt.y - o + sz};
                    FillRect(hdc, &rc, br);
                }
            }
        } else {
            for (float x = x0; x <= x1 + 0.01f; x += stepX) {
                bool major = !drawMinor || PageGridIsMajor(x, ox, minorX, g.subdiv);
                SelectObject(hdc, major ? penMajor : penMinor);
                PageGridStroke(hdc, dm, pageNo, PointF(x, vis.y), PointF(x, y1));
            }
            for (float y = y0; y <= y1 + 0.01f; y += stepY) {
                bool major = !drawMinor || PageGridIsMajor(y, oy, minorY, g.subdiv);
                SelectObject(hdc, major ? penMajor : penMinor);
                PageGridStroke(hdc, dm, pageNo, PointF(vis.x, y), PointF(x1, y));
            }
        }
        RestoreDC(hdc, saved);
    }
    DeleteObject(penMinor);
    DeleteObject(penMajor);
    DeleteObject(br);
}

// CmdTogglePageBoxes: outline the PDF boxes this page actually declares
// (MediaBox / CropBox / BleedBox / TrimBox / ArtBox) and label them.
static void PaintPdfPageBoxes(DisplayModel* dm, HDC hdc) {
    EngineBase* engine = dm->GetEngine();
    if (!engine) {
        return;
    }
    Rect viewPortRect(Point(), dm->GetViewPort().Size());
    PlatformFont* font = GetDefaultGuiFont(true, false);
    HFONT hfont = font ? font->GetHFont() : nullptr;

    Vec<PdfPageBox> boxes;
    for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || !pi->isShown || 0.0 == pi->visibleRatio) {
            continue;
        }
        engine->GetPdfPageBoxes(pageNo, boxes);
        int n = len(boxes);
        for (int i = 0; i < n; i++) {
            const PdfPageBox& box = boxes[i];
            Rect rect = dm->CvtToScreen(pageNo, box.rect);
            // coincident boxes (crop == media) would paint on top of each
            // other; inset later kinds so every outline stays visible
            rect.Inflate(-(int)box.kind, -(int)box.kind);
            if (rect.dx < 2 || rect.dy < 2) {
                continue;
            }
            Rect vis = viewPortRect.Intersect(rect);
            if (vis.IsEmpty()) {
                continue;
            }
            Color col = ColorForPdfPageBox(box.kind);
            AutoRestoreGdiObject autoPen(hdc, CreatePen(PS_SOLID, 1, col), true);
            HdcDrawRect(hdc, rect);

            Str name = Str(PdfPageBoxName(box.kind));
            // MediaBox often extends past CropBox (the drawn page); pin the
            // label to the on-screen part so it isn't clipped off-canvas
            Rect labelRc = ClampRectTo(PdfPageBoxLabelRect(vis, box.kind), viewPortRect);
            SetBkColor(hdc, RGB(255, 255, 255));
            SetBkMode(hdc, OPAQUE);
            SetTextColor(hdc, col);
            HdcDrawText(hdc, name, labelRc, PdfPageBoxLabelFormat(box.kind), hfont);
        }
    }
}

static void DebugShowFitContentArea(DisplayModel* dm, HDC hdc) {
    if (!gShowFitContentArea) {
        return;
    }
    Rect viewPortRect(Point(), dm->GetViewPort().Size());
    AutoRestoreGdiObject autoPen(hdc, CreatePen(PS_SOLID, 2, kColRed), true);

    for (int pageNo = dm->PageCount(); pageNo >= 1; --pageNo) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || !pi->isShown || 0.0 == pi->visibleRatio) {
            continue;
        }
        // same cache DisplayModel uses for kZoomFitContent, so we don't
        // re-analyze the page on every repaint
        if (pi->contentBox.IsEmpty()) {
            pi->contentBox = dm->GetEngine()->PageContentBox(pageNo);
        }
        RectF box = pi->contentBox;
        if (box.IsEmpty()) {
            box = dm->PageMediaBox(pageNo);
        }
        Rect rect = dm->CvtToScreen(pageNo, box);
        if (!viewPortRect.Intersect(rect).IsEmpty()) {
            HdcDrawRect(hdc, rect);
        }
    }
}

// cf. https://web.archive.org/web/20140201011540/http://forums.fofou.org/sumatrapdf/topic?id=3183580&comments=15
static void GetGradientColor(Color a, Color b, float perc, TRIVERTEX* tv) {
    u8 ar, ag, ab;
    u8 br, bg, bb;
    UnpackColor(a, ar, ag, ab);
    UnpackColor(b, br, bg, bb);

    tv->Red = (COLOR16)(((float)ar + (perc * (float)(br - ar))) * 256);
    tv->Green = (COLOR16)(((float)ag + (perc * (float)(bg - ag))) * 256);
    tv->Blue = (COLOR16)(((float)ab + (perc * (float)(bb - ab))) * 256);
}

// Draw a border around selected annotation
static bool gDrawOldStyleAnnotationRect = false;

// a box per rect, or for several (a highlight's lines) the outline of their
// union (AnnotMarkOutline)
static void DrawMarkRects(Gdiplus::Graphics& gs, Gdiplus::Pen& pen, const Vec<Rect>& rects) {
    Vec<Rect> segs;
    if (!AnnotMarkOutline(rects, segs)) {
        for (Rect r : rects) {
            gs.DrawRectangle(&pen, r.x, r.y, r.dx, r.dy);
        }
        return;
    }
    for (Rect sg : segs) {
        gs.DrawLine(&pen, sg.x, sg.y, sg.x + sg.dx, sg.y + sg.dy);
    }
}

static void PaintHoveredAnnotationMark(MainWindow* win, HDC hdc, DisplayModel* dm) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    Annotation* annot = win ? win->annotationUnderCursor : nullptr;
    if (!win || !win->pdfAnnotationsToolbarEnabled || !tab || !annot || annot == tab->selectedAnnotation) {
        return;
    }
    int pageNo = annot->pageNo;
    if (!dm->PageVisible(pageNo)) {
        return;
    }
    // text markup: its lines, else its rect
    Vec<Rect> rects;
    AnnotMarkRects(dm, annot, rects);
    Gdiplus::Graphics gs(hdc);
    Gdiplus::Color blue(200, 0, 80, 200);
    Gdiplus::Pen pen(blue, 2);
    pen.SetDashStyle(Gdiplus::DashStyleDot);
    DrawMarkRects(gs, pen, rects);
}

NO_INLINE static void PaintCurrentEditAnnotationMark(WindowTab* tab, HDC hdc, DisplayModel* dm) {
    if (!tab) {
        return;
    }
    Annotation* annot = tab->selectedAnnotation;
    if (!annot) {
        return;
    }
    int pageNo = annot->pageNo;
    if (!dm->PageVisible(pageNo)) {
        // CvtToScreen() might not work if page is not visible because
        // it might not have zoom etc. calculated yet
        return;
    }
    bool canResize = EditableSelectedAnnotation(tab) && AnnotationCanBeResized(annot->type);
    MainWindow* win = tab->win;
    bool draggingLine = win && win->annotationBeingResized && IsLineEndpointHandle((ResizeHandle)win->resizeHandle) &&
                        annot->type == AnnotationType::Line;
    bool draggingVertices = win && win->annotationBeingResized && IsVertexHandle((ResizeHandle)win->resizeHandle) &&
                            IsPolyVertexType(annot->type);
    // an outline-only resize hasn't touched the annotation yet, so the marker
    // and its handles come from the preview rect instead
    bool draggingOutline =
        win && win->annotationBeingResized && win->annotationResizeOutlineOnly && win->annotationBeingDragged == annot;

    Rect rect = dm->CvtToScreen(pageNo, draggingOutline ? win->annotationResizePreviewRect : GetRect(annot));
    if (!tab->didScrollToSelectedAnnotation) {
        dm->ScrollScreenToRect(pageNo, rect);
        tab->didScrollToSelectedAnnotation = true;
    }
    rect.Inflate(DisplayModel::kAnnotMarkPadding, DisplayModel::kAnnotMarkPadding);

    Gdiplus::Graphics gs(hdc);

    Gdiplus::SolidBrush handleBrush(Gdiplus::Color(255, 255, 255, 255)); // White
    Gdiplus::Pen handlePen(Gdiplus::Color(255, 0, 0, 0), 1);             // Black
    int hs = 6;                                                          // handle size
    int hh = hs / 2;                                                     // half handle

    auto drawHandle = [&](int x, int y) {
        gs.FillRectangle(&handleBrush, x, y, hs, hs);
        gs.DrawRectangle(&handlePen, x, y, hs, hs);
    };

    auto drawVertexHandles = [&](const Vec<PointF>& pts) {
        for (int i = 0; i < len(pts); i++) {
            Point p = dm->CvtToScreen(pageNo, pts[i]);
            drawHandle(p.x - hh, p.y - hh);
        }
    };

    auto drawVertexPath = [&](const Vec<PointF>& pts, bool closed) {
        int n = len(pts);
        if (n == 0) {
            return;
        }
        gs.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Color blue(255, 0, 80, 200);
        Gdiplus::Pen pen(blue, (Gdiplus::REAL)std::max(DpiScale(2), 1));
        Point prev = dm->CvtToScreen(pageNo, pts[0]);
        for (int i = 1; i < n; i++) {
            Point cur = dm->CvtToScreen(pageNo, pts[i]);
            gs.DrawLine(&pen, prev.x, prev.y, cur.x, cur.y);
            prev = cur;
        }
        if (closed && n >= 2) {
            Point first = dm->CvtToScreen(pageNo, pts[0]);
            gs.DrawLine(&pen, prev.x, prev.y, first.x, first.y);
        }
    };

    if (draggingLine) {
        Point startPt = dm->CvtToScreen(pageNo, win->annotationLinePreviewStart);
        Point endPt = dm->CvtToScreen(pageNo, win->annotationLinePreviewEnd);
        gs.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Color blue(255, 0, 80, 200);
        Gdiplus::Pen pen(blue, (Gdiplus::REAL)std::max(DpiScale(2), 1));
        gs.DrawLine(&pen, startPt.x, startPt.y, endPt.x, endPt.y);
        drawHandle(startPt.x - hh, startPt.y - hh);
        drawHandle(endPt.x - hh, endPt.y - hh);
        return;
    }

    if (draggingVertices) {
        bool closed = annot->type == AnnotationType::Polygon;
        drawVertexPath(win->annotationVertexPreview, closed);
        drawVertexHandles(win->annotationVertexPreview);
        return;
    }

    // a highlight (underline, ...) has no handles; its marker hugs its lines
    if (AnnotationIsTextMarkup(annot->type) && !draggingOutline && !gDrawOldStyleAnnotationRect) {
        Vec<Rect> lines;
        AnnotMarkRects(dm, annot, lines);
        Gdiplus::Pen pen(Gdiplus::Color(255, 0, 80, 200), 2);
        pen.SetDashStyle(Gdiplus::DashStyleDot);
        DrawMarkRects(gs, pen, lines);
        return;
    }

    if (gDrawOldStyleAnnotationRect) {
        Gdiplus::Color col = GdiRgbFromColor(0xff3333); // blue
        Gdiplus::Color colHatch2((Gdiplus::ARGB)Gdiplus::Color::Yellow);
        Gdiplus::HatchBrush br(Gdiplus::HatchStyleCross, colHatch2, col);
        Gdiplus::Pen pen(&br, 4);
        gs.DrawRectangle(&pen, rect.x, rect.y, rect.dx, rect.dy);
    } else {
        Gdiplus::Color blue(255, 0, 80, 200);
        Gdiplus::Pen pen(blue, 2);
        pen.SetDashStyle(Gdiplus::DashStyleDot);
        gs.DrawRectangle(&pen, rect.x, rect.y, rect.dx, rect.dy);
    }

    if (!canResize) {
        return;
    }

    PointF lineStart, lineEnd;
    if (annot->type == AnnotationType::Line && GetLinePoints(annot, lineStart, lineEnd)) {
        Point startPt = dm->CvtToScreen(pageNo, lineStart);
        Point endPt = dm->CvtToScreen(pageNo, lineEnd);
        drawHandle(startPt.x - hh, startPt.y - hh);
        drawHandle(endPt.x - hh, endPt.y - hh);
        return;
    }

    if (IsPolyVertexType(annot->type)) {
        drawVertexHandles(GetVertices(annot));
        return;
    }

    if (annot->type == AnnotationType::Redact && len(GetQuadPointsAsRect(annot)) > 0) {
        return;
    }

    int left = rect.x - hh;
    int midX = rect.x + (rect.dx / 2) - hh;
    int right = rect.x + rect.dx - hh;
    int top = rect.y - hh;
    int midY = rect.y + (rect.dy / 2) - hh;
    int bottom = rect.y + rect.dy - hh;

    // corners
    drawHandle(left, top);
    drawHandle(right, top);
    drawHandle(right, bottom);
    drawHandle(left, bottom);
    // edges
    drawHandle(midX, top);
    drawHandle(right, midY);
    drawHandle(midX, bottom);
    drawHandle(left, midY);
}

// CmdToggleMirror (#6221): the part of the page that shows in bounds once
// flipped is painted as usual into a bitmap, then copied in mirrored. What is
// already there (the page background, for transparent pages) goes into the
// bitmap first, so compositing sees it
static int PaintPageBitmap(HDC hdc, Rect bounds, DisplayModel* dm, int pageNo, PageInfo* pi, bool* outOfDateCue) {
    if (!dm->GetMirror() || bounds.IsEmpty()) {
        return gRenderCache->Paint(hdc, bounds, dm, pageNo, pi, outOfDateCue);
    }
    Rect page = pi->pageOnScreen;
    Rect src = bounds;
    src.x = (2 * page.x) + page.dx - (bounds.x + bounds.dx);

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, src.dx, src.dy);
    if (!memDC || !bmp) {
        DeleteObject(bmp);
        DeleteDC(memDC);
        return gRenderCache->Paint(hdc, bounds, dm, pageNo, pi, outOfDateCue);
    }
    HGDIOBJ prevBmp = SelectObject(memDC, bmp);
    StretchBlt(memDC, src.dx - 1, 0, -src.dx, src.dy, hdc, bounds.x, bounds.y, bounds.dx, bounds.dy, SRCCOPY);
    SetViewportOrgEx(memDC, -src.x, -src.y, nullptr);
    int res = gRenderCache->Paint(memDC, src, dm, pageNo, pi, outOfDateCue);
    SetViewportOrgEx(memDC, 0, 0, nullptr);
    StretchBlt(hdc, bounds.x + bounds.dx - 1, bounds.y, -bounds.dx, bounds.dy, memDC, 0, 0, src.dx, src.dy, SRCCOPY);
    SelectObject(memDC, prevBmp);
    DeleteObject(bmp);
    DeleteDC(memDC);
    return res;
}

// the chevron badges in the gaps between trimmed pages (MarginGaps.cpp)
static void PaintMarginGaps(MainWindow* win, Gfx* gfx) {
    Vec<MarginGap> gaps;
    CollectMarginGaps(win, gaps);
    if (len(gaps) == 0) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    for (const MarginGap& g : gaps) {
        MarginGapStyle st;
        MarginGapGetStyle(g.badge, MarginGapOpen(dm, g), &st);
        gfx->FillRoundedRect(g.badge, st.radius, st.fill, st.border);
        gfx->DrawLineAA(st.pts[0], st.pts[1], st.chevron, st.thickness);
        gfx->DrawLineAA(st.pts[1], st.pts[2], st.chevron, st.thickness);
    }
}

static bool DrawDocument(MainWindow* win, HDC hdc, Rect rcArea, DisplayModel* preview = nullptr) {
    if (ReportIf(!win->AsFixed())) {
        return false;
    }
    DisplayModel* dm = preview ? preview : win->AsFixed();
    // logf("DrawDocument RenderCache:\n");

    auto* engine = dm->GetEngine();
    bool isImage = engine->isImageCollection;
    // draw comic books and single images on a black background
    // (without frame and shadow)
    bool paintOnBlackWithoutShadow = win->InPresentation() || isImage;
    Color colDocBg;
    Color colDocTxt = ThemeDocumentColors(colDocBg);
    if (isImage) {
        // images default to black
        colDocBg = 0x0;
        colDocTxt = 0xffffff;
    }
    ParsedColor* bgOverride = GetPrefsColor(CanvasBgColSetting(engine));
    if (bgOverride->parsedOk) {
        colDocBg = bgOverride->col;
    }

    // per-document background color from FileState overrides everything
    WindowTab* curTab = preview && !preview->splitPreview ? SplitPeer(win) : win->CurrentTab();
    if (curTab && curTab->bgColorCheckered) {
        colDocBg = kColorUnset;
    } else if (curTab && curTab->bgColor != kColorUnset) {
        colDocBg = curTab->bgColor;
    }

    // placeholder painted where a page's bitmap isn't rendered yet; normally
    // the page render background so an incoming page doesn't flash a
    // different color
    Color colPlaceholder;
    ThemeDocumentColors(colPlaceholder);
    // until the first page of this tab has been painted, use the theme's
    // window background instead: e.g. restoring a session into a maximized
    // window can take a while to render the first page. Only for the page: the
    // paint that shows the first page can be the last one, and the canvas around
    // it would keep the wrong color
    bool firstDocPaint = curTab && !curTab->everPaintedPage && !isImage;
    if (firstDocPaint) {
        colDocTxt = ThemeWindowTextColor();
        colPlaceholder = ThemeMainWindowBackgroundColor();
    }

    // At startup and during the final fullscreen redraw there is no valid
    // previous frame to keep while tiles render. Flush the placeholders too.
    bool shouldPaint = win->suppressFrameRedraw || (gIsStartup && curTab && !curTab->everPaintedPage);
    auto* gcols = gSettings->fixedPageUI.gradientColors;
    auto nGCols = len(*gcols);
    auto paintBgOrCheckerboard = [&](Color col, Rect rc) {
        if (col == kColorUnset) {
            HdcPaintCheckerboard(hdc, rc.x, rc.y, rc.dx, rc.dy);
        } else {
            AutoDeleteBrush brush = CreateSolidBrush(col);
            HdcFillRect(hdc, rc, brush);
        }
    };

    // every visible page paints its own rect (placeholder, then bitmap), so the
    // background only needs the space around them; an image collection has no
    // placeholder under a page not rendered yet
    int savedDC = 0;
    if (!isImage) {
        savedDC = SaveDC(hdc);
        Rect visible(Point(), dm->GetViewPort().Size());
        for (int pageNo = 1; pageNo <= dm->PageCount(); ++pageNo) {
            PageInfo* pi = dm->GetPageInfo(pageNo);
            if (!pi || 0.0F == pi->visibleRatio || !pi->isShown) {
                continue;
            }
            Rect b = pi->pageOnScreen.Intersect(visible);
            ExcludeClipRect(hdc, b.x, b.y, b.x + b.dx, b.y + b.dy);
        }
    }

    if (paintOnBlackWithoutShadow || colDocBg == kColorUnset) {
        paintBgOrCheckerboard(colDocBg, rcArea);
    } else if (0 == nGCols) {
        AutoDeleteBrush brush = CreateSolidBrush(colDocBg);
        HdcFillRect(hdc, rcArea, brush);
    } else {
        Color colors[3];
        colors[0] = ParseColor((*gcols)[0], kColWhite);
        if (nGCols == 1) {
            colors[1] = colors[2] = colors[0];
        } else if (nGCols == 2) {
            colors[2] = ParseColor((*gcols)[1], kColWhite);
            colors[1] =
                MkRgb((GetRed(colors[0]) + GetRed(colors[2])) / 2, (GetGreen(colors[0]) + GetGreen(colors[2])) / 2,
                      (GetBlue(colors[0]) + GetBlue(colors[2])) / 2);
        } else {
            colors[1] = ParseColor((*gcols)[1], kColWhite);
            colors[2] = ParseColor((*gcols)[2], kColWhite);
        }
        Size size = dm->GetCanvasSize();
        float percTop = 1.0F * (float)dm->GetViewPort().y / (float)size.dy;
        float percBot = 1.0F * (float)dm->GetViewPort().BR().y / (float)size.dy;
        if (!IsContinuous(dm->GetDisplayMode())) {
            percTop += (float)dm->CurrentPageNo() - 1;
            percTop /= (float)dm->PageCount();
            percBot += (float)dm->CurrentPageNo() - 1;
            percBot /= (float)dm->PageCount();
        }
        Size vp = dm->GetViewPort().Size();
        TRIVERTEX tv[4] = {{0, 0}, {vp.dx, vp.dy / 2}, {0, vp.dy / 2}, {vp.dx, vp.dy}};
        GRADIENT_RECT gr[2] = {{0, 1}, {2, 3}};

        Color col0 = colors[0];
        Color col1 = colors[1];
        Color col2 = colors[2];
        if (percTop < 0.5F) {
            GetGradientColor(col0, col1, 2 * percTop, &tv[0]);
        } else {
            GetGradientColor(col1, col2, 2 * (percTop - 0.5F), &tv[0]);
        }

        if (percBot < 0.5f) {
            GetGradientColor(col0, col1, 2 * percBot, &tv[3]);
        } else {
            GetGradientColor(col1, col2, 2 * (percBot - 0.5F), &tv[3]);
        }

        bool needCenter = percTop < 0.5F && percBot > 0.5F;
        if (needCenter) {
            GetGradientColor(col1, col1, 0, &tv[1]);
            GetGradientColor(col1, col1, 0, &tv[2]);
            tv[1].y = tv[2].y = (LONG)((0.5F - percTop) / (percBot - percTop) * (float)vp.dy);
        } else {
            gr[0].LowerRight = 3;
        }
        ULONG nMesh = 1;
        if (needCenter) {
            nMesh = 2;
        }
        GradientFill(hdc, tv, dimof(tv), gr, nMesh, GRADIENT_FILL_RECT_V);
    }
    if (savedDC) {
        RestoreDC(hdc, savedDC);
    }

    bool rendering = false;
    Rect screen(Point(), dm->GetViewPort().Size());
    bool anyPageVisible = false;

    bool isRtl = IsUIRtl();
    for (int pageNo = 1; pageNo <= dm->PageCount(); ++pageNo) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || 0.0F == pi->visibleRatio) {
            continue;
        }
        anyPageVisible = true;
        ReportIf(!pi->isShown);
        if (!pi->isShown) {
            continue;
        }

        Rect bounds = pi->pageOnScreen.Intersect(screen);
        // don't paint the frame background for images
        if (!dm->GetEngine()->isImageCollection) {
            if (ShowTransparencyGrid()) {
                HdcPaintCheckerboard(hdc, bounds.x, bounds.y, bounds.dx, bounds.dy);
            } else {
                Rect r = pi->pageOnScreen;
                auto presMode = win->InPresentation();
                PaintPageFrameAndShadow(hdc, bounds, r, presMode, colPlaceholder);
            }
        }

        // check if this page is known to have failed rendering
        if (pi->failedToRender) {
            shouldPaint = true;
            PlatformFont* fontRightTxt = HdcCreateSimpleFont(hdc, StrL("MS Shell Dlg"), 14);
            HGDIOBJ hPrevFont = SelectObject(hdc, fontRightTxt->GetHFont());
            auto prevCol = SetTextColor(hdc, colDocTxt);
            TempStr msg = fmt(Tr("Couldn't render page %d").s, pageNo);
            HdcDrawCenteredText(hdc, bounds, msg, isRtl);
            SetTextColor(hdc, prevCol);
            SelectObject(hdc, hPrevFont);
            continue;
        }

        bool renderOutOfDateCue = false;
        int renderDelay = PaintPageBitmap(hdc, bounds, dm, pageNo, pi, &renderOutOfDateCue);
        if (renderDelay == 0) {
            shouldPaint = true;
            static bool loggedFirstPage = false;
            if (!loggedFirstPage && !renderOutOfDateCue && !bounds.IsEmpty() && HwndIsVisible(win->hwndCanvas) &&
                !IsIconic(win->hwndFrame)) {
                loggedFirstPage = true;
                LogFirstPageBitmap();
            }
            if (curTab) {
                curTab->everPaintedPage = true;
            }
        }
        if (renderDelay != 0) {
            PlatformFont* fontRightTxt = HdcCreateSimpleFont(hdc, StrL("MS Shell Dlg"), 14);
            HGDIOBJ hPrevFont = SelectObject(hdc, fontRightTxt->GetHFont());
            if (renderDelay != kRenderDelayFailed) {
                if (renderDelay < kRenderDelayShowNotif) {
                    ScheduleRepaint(win, kRenderDelayShowNotif - renderDelay);
                } else {
                    // the page is taking a while to render: tell the user about it.
                    // Also force a buffer flush (shouldPaint) so the notification is
                    // actually shown. Without this, in non-continuous mode the stale
                    // previous page would keep showing because no rendered page would
                    // set shouldPaint and gNoFlickerRender skips flushing the buffer.
                    shouldPaint = true;
                    SetTextColor(hdc, colDocTxt);
                    TempStr msg = fmt(Tr("Rendering page %d...").s, pageNo);
                    HdcDrawCenteredText(hdc, bounds, msg, isRtl);
                }
                rendering = true;
            } else {
                shouldPaint = true;
                auto prevCol = SetTextColor(hdc, colDocTxt);
                TempStr msg = fmt(Tr("Couldn't render page %d").s, pageNo);
                HdcDrawCenteredText(hdc, bounds, msg, isRtl);
                SetTextColor(hdc, prevCol);
            }
            SelectObject(hdc, hPrevFont);
            continue;
        }

        if (!renderOutOfDateCue) {
            continue;
        }

        HDC bmpDC = CreateCompatibleDC(hdc);
        if (!bmpDC) {
            continue;
        }
        HGDIOBJ prevBmp = SelectObject(bmpDC, gBitmapReloadingCue);
        int size = DpiScale(16);
        int cx = std::min(bounds.dx, 2 * size);
        int cy = std::min(bounds.dy, 2 * size);
        int x = bounds.x + bounds.dx - std::min((cx + size) / 2, cx);
        int y = bounds.y + std::max((cy - size) / 2, 0);
        int dxDest = std::min(cx, size);
        int dyDest = std::min(cy, size);
        StretchBlt(hdc, x, y, dxDest, dyDest, bmpDC, 0, 0, 16, 16, SRCCOPY);
        SelectObject(bmpDC, prevBmp);
        DeleteDC(bmpDC);
    }

    if (dm->comparison) {
        ComparePaint paint;
        GetComparisonPaint(win, dm, paint);
        Gdiplus::Graphics gs(hdc);
        if (paint.overlay) {
            // Borrow the cached pixels for this paint. The comparison owns them.
            Pixmap* px = paint.overlay;
            Gdiplus::Bitmap image(px->width, px->height, px->stride, PixelFormat32bppRGB, px->data);
            Rect r = paint.bounds;
            gs.DrawImage(&image, r.x, r.y, r.dx, r.dy);
            shouldPaint = true;
        }
        for (auto& mark : paint.marks) {
            Rect r = mark.rect;
            Color col = mark.color;
            Gdiplus::Color color(mark.current ? 72 : 40, GetRValue(col), GetGValue(col), GetBValue(col));
            Gdiplus::SolidBrush fill(color);
            gs.FillRectangle(&fill, r.x, r.y, r.dx, r.dy);
            if (mark.current) {
                color.SetFromCOLORREF(col);
                Gdiplus::Pen outline(color, 2.f);
                gs.DrawRectangle(&outline, r.x, r.y, r.dx, r.dy);
            }
        }
    }

    if (preview) {
        return shouldPaint;
    }
    WindowTab* tab = win->CurrentTab();
    PaintAnnotationPlacement(win, hdc, dm);
    PaintContentEditOverlay(win, hdc);
    PaintHoveredAnnotationMark(win, hdc, dm);
    RepositionAnnotationHoverOverlay(win);
    RepositionAnnotationTextPopup(win);
    RepositionAnnotEditToolbar(win);
    RepositionFreeTextInPlaceEdit(win);
    PaintCurrentEditAnnotationMark(tab, hdc, dm);
    if (ShowPageGrid() && !win->InPresentation()) {
        PaintPageGrid(dm, hdc);
    }
    GfxHdc gfx(hdc);

    // empty form fields, under find/selection so those stay visible
    PaintFormFieldHighlights(win, &gfx);

    // draw highlight rectangle around element under cursor during context menu
    if (win->contextMenuHighlightPageNo > 0 && dm->PageVisible(win->contextMenuHighlightPageNo)) {
        Vec<Rect> rects;
        // a highlight's comment: its lines, padded like its hover marker
        AnnotMarkRects(dm, win->contextMenuHighlightAnnot, rects);
        if (len(rects) == 0) {
            VecAppend(rects, dm->CvtToScreen(win->contextMenuHighlightPageNo, win->contextMenuHighlightRect));
        }
        Gdiplus::Graphics gs(hdc);
        Gdiplus::Color col(128, 0, 100, 255);
        Gdiplus::Pen pen(col, 2);
        DrawMarkRects(gs, pen, rects);
    }

    // find-match highlighting and text selection are independent: paint both.
    // (when a find match is the current selection it's cleared in GoToFindMatch
    // so it isn't drawn twice; PaintAllFindMatches no-ops unless actively
    // searching). Using "else if" here hid the normal selection highlight
    // when all-match painting was on (issue #5737).
    PaintAllFindMatches(win, &gfx);
    if (win->showSelection) {
        PaintSelection(win, &gfx);
    }
    // keep the floating selection toolbar aligned with the selection while
    // scrolling/zooming; hides itself when the selection is gone or off-screen
    UpdateSelectionToolbarPosition(win);

    PaintReadAloudHighlight(win, &gfx);
    ReadingBarPaint(win, &gfx);
    PaintSignatureMarks(win, &gfx);
    PaintMarginGaps(win, &gfx);
    PaintMeasurement(win, &gfx);

    if (win->fwdSearchMark.show) {
        PaintForwardSearchMark(win, &gfx);
    }
    PaintFindFlash(win, &gfx);

    PaintKeyboardLinkTargets(win, &gfx);
    PaintKeyboardTextCaret(win, &gfx);
    ProgressBarPaint(win, &gfx);

    if (!rendering) {
        DebugShowLinks(dm, hdc);
        DebugShowFitContentArea(dm, hdc);
        if (win->showPageBoxes) {
            PaintPdfPageBoxes(dm, hdc);
        }
    }
    if (TempStr msg = FolderLoadingMessageTemp(curTab)) {
        PlatformFont* font = GetUserGuiFont(StrL("MS Shell Dlg"), DpiScale(14));
        Size text = PlatformFontMeasureText(font, msg);
        int pad = DpiScale(8);
        int dx = std::min(screen.dx, text.dx + 2 * pad);
        int dy = std::min(screen.dy, text.dy + 2 * pad);
        Rect box((screen.dx - dx) / 2, (screen.dy - dy) / 2, dx, dy);
        gfx.FillRect(box, ThemeMainWindowBackgroundColor());
        Rect label = box;
        label.Inflate(-std::min(pad, dx / 2), 0);
        u32 flags = gfxTextCenter | gfxTextVCenter | gfxTextEllipsis | (isRtl ? gfxTextRtl : 0);
        gfx.DrawText(msg, label, flags, font, ThemeWindowTextColor());
        shouldPaint = true;
    }
    if (TempStr msg = SlideshowProgressTemp(win)) {
        PlatformFont* font = GetUserGuiFont(StrL("MS Shell Dlg"), DpiScale(14));
        Size text = PlatformFontMeasureText(font, msg);
        Rect box = SlideshowProgressRect(win, Size(screen.dx, screen.dy), text, DpiScale(10));
        Color bg = MkRgb(32, 32, 32);
        gfx.FillRoundedRect(box, DpiScale(4), bg, bg);
        gfx.DrawText(msg, box, gfxTextCenter | gfxTextVCenter | gfxTextEllipsis, font, kColWhite);
        shouldPaint = true;
    }
    // on top of everything: the presenter is pointing at it
    PaintLaserTrail(win, hdc);
    // Empty viewport (narrow page on a canvas sized by a wider one): the last
    // frame is stale after a reload or jump. Flush the background. Issue #6136.
    if (!anyPageVisible) {
        shouldPaint = true;
    }
    return shouldPaint;
}

// Document keyboard focus lives on hwndFrame: AdvanceFocus() includes the frame
// as the "document" tab target, and canvas clicks call HwndSetFocus(hwndFrame)
// so arrow keys reach the frame. Optional focus ring is gated by
// ShowDocumentFocusIndicator (default off; #4644).
static bool CanvasShouldShowKeyboardFocus(MainWindow* win) {
    if (!win || !win->hwndFrame || !win->hwndCanvas) {
        return false;
    }
    if (!gSettings || !gSettings->showDocumentFocusIndicator) {
        return false;
    }
    if (win->IsFullScreenOrPresentation()) {
        return false;
    }
    return GetFocus() == win->hwndFrame;
}

// Draw a keyboard-focus ring on the canvas when document focus is on the frame
// (AdvanceFocus tab target). Call after painting the canvas client area (#4644).
void DrawCanvasKeyboardFocusIfNeeded(MainWindow* win, HDC hdc) {
    if (!hdc || !CanvasShouldShowKeyboardFocus(win)) {
        return;
    }
    Rect rc = HwndClientRect(win->hwndCanvas);
    // inset so the dashed rect is fully inside the client area
    rc.Inflate(-1, -1);
    if (!rc.IsEmpty()) {
        RECT nativeRect = ToRECT(rc);
        DrawFocusRect(hdc, &nativeRect);
    }
}

// Invalidate the canvas so the focus ring is shown/hidden after focus changes.
void InvalidateCanvasKeyboardFocus(MainWindow* win) {
    if (!win || !win->hwndCanvas) {
        return;
    }
    // Still invalidate when the setting is on so the ring appears/disappears
    // with focus; when off, skip the repaint cost.
    if (!gSettings || !gSettings->showDocumentFocusIndicator) {
        return;
    }
    HwndInvalidate(win->hwndCanvas);
}

static SplitRects CanvasPanes(MainWindow* win) {
    return LayoutSplit(win, win->splitFullRc, DpiScale(kSplitGap));
}

static LRESULT CALLBACK WndProcSplit(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* win = (MainWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!win || !IsMainWindowValid(win) || !SplitOther(win)) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    auto panes = CanvasPanes(win);
    auto* dm = win->AsFixed();
    bool stacked = dm->splitStacked;
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            Rect r = HwndClientRect(hwnd);
            if (!r.IsEmpty()) {
                DoubleBuffer buffer(hwnd, r);
                HDC hdc = buffer.GetDC();
                Rect bar = panes.divider;
                bar.x = dm->splitSecond ? panes.other.dx : 0;
                bar.y = dm->splitSecond ? panes.other.dy : 0;
                if (stacked) {
                    bar.x = 0;
                } else {
                    bar.y = 0;
                }
                HdcFillRect(hdc, bar, GetSysColorBrush(COLOR_3DFACE));
                int edge = DpiScale(2);
                if (stacked) {
                    bar.y += dm->splitSecond ? bar.dy - edge : 0;
                    bar.dy = edge;
                } else {
                    bar.x += dm->splitSecond ? bar.dx - edge : 0;
                    bar.dx = edge;
                }
                HdcFillRect(hdc, bar, GetSysColorBrush(COLOR_HIGHLIGHT));
                int x = !stacked && !dm->splitSecond ? panes.divider.dx : 0;
                int y = stacked && !dm->splitSecond ? panes.divider.dy : 0;
                int saved = SaveDC(hdc);
                SetViewportOrgEx(hdc, x, y, nullptr);
                IntersectClipRect(hdc, 0, 0, panes.other.dx, panes.other.dy);
                DrawDocument(win, hdc, Rect(0, 0, panes.other.dx, panes.other.dy), SplitOther(win));
                RestoreDC(hdc, saved);
                buffer.Flush(dc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SETCURSOR:
            if (panes.divider.Contains(HwndGetCursorPos(win->hwndFrame))) {
                SetCursor(LoadCursorW(nullptr, stacked ? IDC_SIZENS : IDC_SIZEWE));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            if (panes.divider.Contains(
                    HwndMapWindowPoint(hwnd, win->hwndFrame, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}))) {
                win->draggingSplit = true;
                SetCapture(hwnd);
            } else {
                Point pt = HwndMapWindowPoint(hwnd, win->hwndFrame, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
                pt.x -= panes.other.x;
                pt.y -= panes.other.y;
                if (!AlignComparisonClick(win, SplitOther(win), pt)) {
                    PostMessageW(win->hwndFrame, WM_COMMAND, CmdSwitchSplitPane, 0);
                }
            }
            return 0;
        case WM_MOUSEMOVE:
            if (win->draggingSplit) {
                ResizeSplit(win, HwndMapWindowPoint(hwnd, win->hwndFrame, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}));
            }
            return 0;
        case WM_LBUTTONUP:
            if (win->draggingSplit) {
                ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED:
            win->draggingSplit = false;
            return 0;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            int amount = DpiScale(ScrollLineAmount(gSettings->scrollLineAmount)) * 3;
            int delta = MulDiv(GET_WHEEL_DELTA_WPARAM(wp), amount, WHEEL_DELTA);
            ScrollSplit(win, msg == WM_MOUSEWHEEL ? -delta : delta, (wp & MK_CONTROL) != 0,
                        msg == WM_MOUSEHWHEEL || (wp & MK_SHIFT));
            HwndInvalidate(hwnd);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

Rect LayoutSplitCanvas(MainWindow* win, Rect full) {
    auto* other = SplitOther(win);
    if (!other) {
        if (win->hwndSplit) {
            ShowWindow(win->hwndSplit, SW_HIDE);
        }
        return full;
    }
    if (!win->hwndSplit) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = WndProcSplit;
        wc.lpszClassName = L"SUMATRA_PDF_SPLIT";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        win->hwndSplit = CreateWindowExW(0, wc.lpszClassName, nullptr, WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0,
                                         win->hwndFrame, nullptr, wc.hInstance, nullptr);
        SetWindowLongPtrW(win->hwndSplit, GWLP_USERDATA, (LONG_PTR)win);
    }
    win->splitFullRc = full;
    auto panes = CanvasPanes(win);
    PrepareSplitPane(win, other, panes.other);
    Rect r = panes.other.Union(panes.divider);
    SetWindowPos(win->hwndSplit, HWND_BOTTOM, r.x, r.y, r.dx, r.dy, SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
    HwndInvalidate(win->hwndSplit);
    return panes.active;
}

static void OnPaintDocument(MainWindow* win) {
    if (win->hwndSplit && SplitOther(win)) {
        HwndInvalidate(win->hwndSplit);
    }
    auto t = TimeGet();
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(win->hwndCanvas, &ps);
    // page is never mirrored, even when the frame is RTL (issue #5326)
    SetLayout(hdc, 0);

    if (win->windowMode == WindowMode::PresentationBlack) {
        HdcFillRect(hdc, ToRect(ps.rcPaint), GetStockBrush(BLACK_BRUSH));
    } else if (win->windowMode == WindowMode::PresentationWhite) {
        HdcFillRect(hdc, ToRect(ps.rcPaint), GetStockBrush(WHITE_BRUSH));
    } else if (auto* tab = win->CurrentTab(); tab && tab->preview.image) {
        Rect canvas = HwndClientRect(win->hwndCanvas);
        HDC buffer = win->buffer->GetDC();
        HdcFillRect(buffer, canvas, kColBlack);
        BlitPixmap(tab->preview.image, buffer, tab->preview.Bounds(canvas.Size()));
        win->buffer->Flush(hdc);
    } else {
        bool shouldPaint = DrawDocument(win, win->buffer->GetDC(), ToRect(ps.rcPaint));
        // the in-place free text box shows the page under it
        FreeTextInPlaceEditCanvasPainted(win);
        // Flush when the focus ring is needed so DrawFocusRect is not XOR'd
        // on top of a stale frame that already had a ring.
        bool showFocus = CanvasShouldShowKeyboardFocus(win);
        if (!gNoFlickerRender || shouldPaint || showFocus) {
            win->buffer->Flush(hdc);
        }
    }
    DrawCanvasKeyboardFocusIfNeeded(win, hdc);

    EndPaint(win->hwndCanvas, &ps);
    win->ShowFrameRateDur(TimeSinceInMs(t));
}

// the cursor over the page where nothing (link, annotation, form field)
// wants its own. MouseMode says what a drag does, and so what it shows.
static void SetPageCursor(DisplayModel* dm, Point pt, int pageNo) {
    switch (GetPageCursor(dm, pt, pageNo)) {
        case PageCursor::OpenHand:
            if (HCURSOR cur = GetOpenHandCursor()) {
                SetCursor(cur);
                return;
            }
            break;
        case PageCursor::Zoom:
            if (HCURSOR cur = GetMagnifierCursor()) {
                SetCursor(cur);
                return;
            }
            break;
        case PageCursor::Text:
            SetCursorCached(IDC_IBEAM);
            return;
        case PageCursor::Arrow:
            break;
    }
    SetCursorCached(IDC_ARROW);
}

// TODO: this gets called way too often
static LRESULT OnSetCursorMouseNone(MainWindow* win, HWND hwnd) {
    DisplayModel* dm = win->AsFixed();
    Point pt = HwndGetCursorPos(hwnd);
    if (!dm || !GetCursor() || pt.IsEmpty()) {
        win->DeleteToolTip();
        return FALSE;
    }
    if (GetNotificationForGroup(win, kNotifCursorPos)) {
        SetCursorCached(IDC_CROSS);
        return TRUE;
    }

    WindowTab* tab = win->CurrentTab();
    Annotation* selected = EditableSelectedAnnotation(tab);

    // Check if hovering over resize handle of selected annotation
    if (selected && AnnotationCanBeResized(selected->type)) {
        ResizeHandle handle = GetResizeHandleAt(win, pt, selected);
        if (handle != ResizeHandle::None) {
            SetCursorCached(GetCursorForResizeHandle(handle));
            return TRUE;
        }
    }

    // an annotation being edited: no hover cursors or tooltips for anything else
    if (AnnotationLockingMouse(win)) {
        win->DeleteToolTip();
        bool onSelected = dm->GetAnnotationAtPos(pt, selected) == selected;
        SetCursorCached(onSelected ? IDC_HAND : IDC_ARROW);
        return TRUE;
    }

    // PDF form fields: I-beam over text/choice, hand over checkbox/radio
    {
        WidgetCursorKind kind = GetWidgetCursorKind(dm->GetWidgetAtPos(pt));
        if (kind == WidgetCursorKind::Text) {
            SetCursorCached(IDC_IBEAM);
            return TRUE;
        }
        if (kind == WidgetCursorKind::Button) {
            SetCursorCached(IDC_HAND);
            return TRUE;
        }
    }

    Annotation* annot = IsPlacingHighlighterAnnotation(win) ? nullptr : dm->GetAnnotationAtPos(pt, selected);
    bool annotEditHover = annot && (win->pdfAnnotationsToolbarEnabled || selected);

    int pageNo = 0;
    IPageElement* pageEl = dm->GetElementAtPos(pt, &pageNo);
    if (pageEl && pageEl->Is(kindPageElementDest) && gSettings->disableLinks) {
        pageEl = nullptr;
    }
    if (!pageEl) {
        if (annotEditHover) {
            SetCursorCached(IDC_HAND);
        } else {
            SetPageCursor(dm, pt, pageNo);
        }
        win->DeleteToolTip();
        return TRUE;
    }
    // The Edit PDF hover card and the text popup have the annotation's contents.
    // Do not put the old one-line comment tooltip on top of them.
    bool annotCardShown = win->pdfAnnotationsToolbarEnabled || IsAnnotationTextPopupShownFor(win, annot) ||
                          IsCommentHoverTarget(win, annot);
    if (annotCardShown && annot && pageEl->Is(kindPageElementComment)) {
        win->DeleteToolTip();
        SetCursorCached(IDC_HAND);
        return TRUE;
    }
    Str text = pageEl->GetValue();
    if (!dm->ValidPageNo(pageNo)) {
        Kind kind = pageEl->GetKind();
        logf("OnSetCursorMouseIdle: page element '%s' of kind '%s' on invalid page %d\n", Str(text), Str(kind), pageNo);
        ReportIf(true);
        return TRUE;
    }
    auto r = pageEl->GetRect();
    Rect rc = dm->CvtToScreen(pageNo, r);
    win->ShowToolTip(text, rc, true);

    // keep the hand cursor while editing an annotation, but still show the
    // comment tooltip (issue #5329)
    if (annotEditHover || pageEl->Is(kindPageElementDest)) {
        SetCursorCached(IDC_HAND);
    } else {
        SetPageCursor(dm, pt, pageNo);
    }
    return TRUE;
}

static LRESULT OnSetCursor(MainWindow* win, HWND hwnd) {
    if (win->measurementToolbar && win->mouseAction == MouseAction::None) {
        SetCanvasCursor(win, IDC_CROSS);
        return TRUE;
    }
    ReportIf(win->hwndCanvas != hwnd);
    if (MarginGapAtPoint(win, HwndGetCursorPos(hwnd))) {
        SetCursorCached(IDC_HAND);
        return TRUE;
    }
    if (SigMarksOnSetCursor(win)) {
        return TRUE;
    }
    if (ReadingBarOnSetCursor(win)) {
        win->DeleteToolTip();
        return TRUE;
    }
    if (DisplayModel* dm = win->AsFixed()) {
        Point pt = HwndGetCursorPos(hwnd);
        bool allow = PageGridDragActive() || IsPageGridDialogOpen() || IsAltPressed();
        PageGridAxis axis = PageGridCursorAxis(dm, pt.x, pt.y, allow);
        if (axis != PageGridAxis::None) {
            SetCursorCached(axis == PageGridAxis::Height ? IDC_SIZENS : IDC_SIZEWE);
            win->DeleteToolTip();
            return TRUE;
        }
    }
    if (win->mouseAction != MouseAction::None) {
        win->DeleteToolTip();
    }

    if (win->mouseAction == MouseAction::None && IsContentEditOn(win)) {
        Point ptCursor = HwndGetCursorPos(hwnd);
        if (ContentEditSetCursor(win, ptCursor.x, ptCursor.y)) {
            win->DeleteToolTip();
            return TRUE;
        }
    }
    if (AnnotationPlacementOnSetCursor(win)) {
        win->DeleteToolTip();
        return TRUE;
    }

    // the laser dot replaces every other cursor, and while pointing at the page
    // during a talk a link tooltip popping up is just in the way
    if (SetLaserPointerCursor(win)) {
        win->DeleteToolTip();
        return TRUE;
    }

    if (IsPlacingSignature(win)) {
        SetCursorCached(IDC_CROSS);
        win->DeleteToolTip();
        return TRUE;
    }

    switch (win->mouseAction) {
        case MouseAction::Dragging:
            if (win->annotationBeingResized) {
                SetCursorCached(GetCursorForResizeHandle((ResizeHandle)win->resizeHandle));
            } else if (ShowDragHand(win)) {
                SetCursor(gCursorDrag);
            } else {
                SetCursorCached(IDC_ARROW);
            }
            return TRUE;
        case MouseAction::Scrolling:
            SetCursorCached(IDC_SIZEALL);
            return TRUE;
        case MouseAction::SelectingText:
            SetCursorCached(IDC_IBEAM);
            return TRUE;
        case MouseAction::Selecting:
            if (win->selectionDragEdge != SelectionDragEdge::None) {
                SetCursorCached(CursorIdForSelectionEdge(win->selectionDragEdge));
                return TRUE;
            }
            break;
        case MouseAction::None: {
            // resize / move cursors over an existing rectangular selection
            if (IsRectangularSelection(win)) {
                Point pt = HwndGetCursorPos(hwnd);
                SelectionDragEdge edge = HitTestRectangularSelection(win, pt.x, pt.y);
                if (edge != SelectionDragEdge::None) {
                    SetCursorCached(CursorIdForSelectionEdge(edge));
                    win->DeleteToolTip();
                    return TRUE;
                }
            }
            return OnSetCursorMouseNone(win, hwnd);
        }
    }
    return win->InPresentation() ? TRUE : FALSE;
}

static float ScaleZoomBy(MainWindow* win, float factor) {
    auto zoomVirt = win->ctrl->GetZoomVirtual(true);
    return factor * zoomVirt;
}

// Where the view is headed vertically. A smooth wheel scroll moves the view on
// a timer and OnVScroll deliberately doesn't hand the pending position to the
// scrollbar (the thumb would run ahead of the view), so GetScrollPos() still
// reads the old value right after WM_VSCROLL returns. Callers that ask "did
// that scroll do anything" have to compare the target instead, or they see no
// movement on every wheel event.
static int WheelScrollPosOrTarget(MainWindow* win) {
    if (gSettings->smoothScroll && win->scrollAnimActive) {
        return win->scrollTargetY;
    }
    return GetScrollPos(win->hwndCanvas, SB_VERT);
}

// a fractional delta keeps the wheel "fine" this long, so the odd whole notch
// in a touchpad swipe doesn't turn a page by itself
constexpr double kWheelFineDeltaMs = 500;

// A mouse wheel reports whole notches (WHEEL_DELTA). A precision touchpad
// reports finger travel in fractions of a notch and a swipe adds up to many
// notches, so a page per notch races through a document (#3755)
static bool IsFineWheel(MainWindow* win, int delta) {
    if (delta % WHEEL_DELTA != 0) {
        win->wheelFineDeltaTime = TimeGet();
        return true;
    }
    return win->wheelFineDeltaTime.QuadPart != 0 && TimeSinceInMs(win->wheelFineDeltaTime) < kWheelFineDeltaMs;
}

// the wheel travel that turns a page: a notch, or for a fine wheel as much as
// scrolling a window's height takes in continuous mode
static int WheelPageTurnDelta(MainWindow* win, int delta) {
    if (!IsFineWheel(win, delta)) {
        return WHEEL_DELTA;
    }
    int perLine = gDeltaPerLine > 0 ? gDeltaPerLine : WHEEL_DELTA / 3;
    int lineHeight = std::max(DpiScale(ScrollLineAmount(gSettings->scrollLineAmount)), 1);
    int lines = win->canvasRc.dy / lineHeight;
    return std::max(WHEEL_DELTA, lines * perLine);
}

static void WheelTurnPage(MainWindow* win, int dir) {
    if (dir == 0) {
        return;
    }
    if (dir > 0) {
        win->ctrl->GoToPrevPage();
    } else {
        win->ctrl->GoToNextPage();
    }
    StopSmoothScroll(win);
    win->wheelAccumDelta = 0;
    ReadAloudOnUserViewChanged(win);
}

// Fit Content used to turn the mouse wheel into page flipping in every view mode.
// That is right when a whole page is on screen - there is nothing to scroll to -
// but in the continuous modes it silently replaced continuous scrolling with
// discrete page jumps, which is not something the user asked for by picking a
// zoom level. Flip to true to get the old behavior back for comparison; it is a
// plain global (not a setting) so it can also be toggled in the debugger.
bool gFitContentWheelFlipsPageInContinuous = false;

// whether a wheel notch in Fit Content should flip a whole page instead of
// scrolling. Always in the non-continuous modes; in continuous only if asked for
static bool FitContentWheelFlipsPage(DisplayModel* dm) {
    if (!dm || dm->GetZoomVirtual() != kZoomFitContent) {
        return false;
    }
    if (IsContinuous(dm->GetDisplayMode())) {
        return gFitContentWheelFlipsPageInContinuous;
    }
    return true;
}

// When scrolling off the edge of a zoomed-in comic, queued notches can skip
// unread pages (#6144). Wait for the new page to render and for a short gap.
constexpr double kWheelPageTurnGapMs = 250;

static bool WheelMayTurnAtEdge(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->GetEngine() || !dm->GetEngine()->isImageCollection) {
        return true;
    }
    if (win->wheelPageTurnTime.QuadPart != 0 && TimeSinceInMs(win->wheelPageTurnTime) < kWheelPageTurnGapMs) {
        return false;
    }
    if (gRenderCache && !gRenderCache->Exists(dm, dm->CurrentPageNo(), dm->PageRotation(dm->CurrentPageNo()))) {
        return false;
    }
    return true;
}

// Mouse-wheel on the citation-hover popup (cursor still on the citation
// link that opened it; on the popup itself, the popup gets the wheel).
//   shift+wheel → scroll popup content (rolls over to prev/next page)
//   ctrl+wheel  → zoom popup content
//   plain wheel → falls through to scroll the main document, as if the
//                 popup weren't there (modifier-less wheel scrolling a
//                 document shouldn't get hijacked by the hover popup)
//   horizontal wheel → scroll popup content: mouse software often sends
//                 shift+wheel as one (issue #6252)
static bool RefHoverTakesWheel(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    RefHoverState* s = win->refHover;
    if (!s || !s->hwndPopup || !HwndIsVisible(s->hwndPopup)) {
        return false;
    }
    bool isCtrl = (LOWORD(wp) & MK_CONTROL) || IsCtrlPressed();
    bool isShift = (LOWORD(wp) & MK_SHIFT) || IsShiftPressed();
    if (msg == WM_MOUSEWHEEL && !isCtrl && !isShift) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    int srcPage = s->displayed.srcPage;
    if (!dm || !dm->ValidPageNo(srcPage)) {
        return false;
    }
    // Is the wheel (lp, screen coordinates) on the link that opened the popup?
    // Test its kept rect: the engine's link lookup fails while the popup
    // renders, which sent the next wheel notches to the document.
    Point pt = HwndScreenToClient(win->hwndCanvas, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
    PointF pagePt = dm->CvtFromScreen(pt, srcPage);
    if (!s->displayed.srcRect.Contains(pagePt)) {
        return false;
    }
    RefHoverOnWheel(s, dm->GetEngine(), msg, wp, lp, RefHoverWheelAt::Link);
    return true;
}

// InvertMouseWheel (#6493): the wheel delta with its sign flipped
static WPARAM MaybeInvertWheel(WPARAM wp) {
    if (!gSettings->invertMouseWheel) {
        return wp;
    }
    int delta = -(int)GET_WHEEL_DELTA_WPARAM(wp);
    delta = std::min(delta, (int)SHRT_MAX);
    return MAKEWPARAM(LOWORD(wp), (WORD)(short)delta);
}

static LRESULT CanvasOnMouseWheel(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    if (win->hwndSplit && SplitOther(win) && HwndIsCursorOverWindow(win->hwndSplit)) {
        return SendMessageW(win->hwndSplit, msg, wp, lp);
    }
    // Scroll the ToC sidebar, if it's visible and the cursor is in it
    if (IsSidebarViewShown(win, SidebarView::Bookmarks) && HwndIsCursorOverWindow(win->tocTreeView->hwnd) &&
        !gWheelMsgRedirect) {
        // Note: hwndTocTree's window procedure doesn't always handle
        //       WM_MOUSEWHEEL and when it's bubbling up, we'd return
        //       here recursively - prevent that
        gWheelMsgRedirect = true;
        LRESULT res = SendMessageW(win->tocTreeView->hwnd, msg, wp, lp);
        gWheelMsgRedirect = false;
        return res;
    }

    bool wasInMouseWheelScroll = gInMouseWheelScroll;
    gInMouseWheelScroll = true;
    defer {
        gInMouseWheelScroll = wasInMouseWheelScroll;
    };

    if (EpubPreviewWheel(win, HwndScreenToClient(win->hwndCanvas, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)}),
                         GET_WHEEL_DELTA_WPARAM(wp))) {
        return 0;
    }

    if (RefHoverTakesWheel(win, msg, wp, lp)) {
        return 0;
    }

    // ignore wheel events while middle-button drag-scrolling is active
    if (MouseAction::Scrolling == win->mouseAction) {
        return 0;
    }

    DisplayModel* dm = win->AsFixed();

    // Note: not all mouse drivers correctly report the Ctrl / right-button
    // state on WM_MOUSEWHEEL. isCtrl is also set if this is a pinch gesture
    // from a touchpad (on a ThinkPad X1 at least).
    bool isCtrl = (LOWORD(wp) & MK_CONTROL) || IsCtrlPressed();
    bool isAlt = (LOWORD(wp) & MK_ALT) || IsAltPressed();
    bool isRightButton = (LOWORD(wp) & MK_RBUTTON) || IsRightButtonPressed();
    bool isZooming = isCtrl || isRightButton;
    if (isZooming) {
        ZoomByMouseWheel(win, GET_WHEEL_DELTA_WPARAM(wp), HwndGetCursorPos(win->hwndCanvas));
        return 0;
    }
    wp = MaybeInvertWheel(wp);

    bool hScroll = (LOWORD(wp) & MK_SHIFT) || IsShiftPressed();
    bool vScroll = !hScroll;
    bool isCont = IsContinuous(win->ctrl->GetDisplayMode());

    // logf("delta: %d, accumDelta: %d, hscroll: %d, continuous: %d, gDeltaPerLine: %d\n", (int)delta,
    // win->wheelAccumDelta,
    //      (int)hScroll, (int)isCont, gDeltaPerLine);

    // Alt speeds up scrolling but also triggers showing menu
    // this will suppress next menu trigger to avoid accidental triggering of menu
    if (isAlt) {
        gSupressNextAltMenuTrigger = true;
    }

    short delta = GET_WHEEL_DELTA_WPARAM(wp);

    if (vScroll && !isAlt && ParagraphFocusWheel(win, delta)) {
        return 0;
    }

    // run next-file-in-folder tip after any vertical wheel handling on this path
    struct VerticalScrollIntentGuard {
        MainWindow* win = nullptr;
        bool down = false;
        bool armed = false;
        ~VerticalScrollIntentGuard() {
            if (armed && win) {
                OnDocumentVerticalScrollIntent(win, down);
            }
        }
    } scrollIntent;
    if (vScroll) {
        scrollIntent.win = win;
        scrollIntent.down = delta < 0;
        scrollIntent.armed = true;
    }

    // MouseWheelTurnsPage: a wheel notch is a page turn, not a scroll, even when
    // the page is zoomed past the window. Pairs with RememberViewOffsetOnPageTurn
    // for reading zoomed-in pages (sheet music, scans with wide margins) without
    // the keyboard. Alt + wheel still scrolls, so the rest of the page is
    // reachable; Shift + wheel and Ctrl + wheel are unchanged
    if (vScroll && !isAlt && gSettings->mouseWheelTurnsPage) {
        WheelTurnPage(win, WheelPageTurnDir(win, delta, WheelPageTurnDelta(win, delta)));
        return 0;
    }

    // fit content: flip page on wheel, regardless of scrollbar state (in the
    // continuous views only if gFitContentWheelFlipsPageInContinuous)
    if (vScroll && dm && FitContentWheelFlipsPage(dm)) {
        WheelTurnPage(win, WheelPageTurnDir(win, delta, WheelPageTurnDelta(win, delta)));
        return 0;
    }

    bool pageScrollbar = dm && dm->UsesPageScrollbar();
    if (pageScrollbar && vScroll && !dm->NeedVScroll()) {
        WheelTurnPage(win, WheelPageTurnDir(win, delta, WheelPageTurnDelta(win, delta)));
        return 0;
    }

    if (vScroll && !isCont && !pageScrollbar) {
        // in fit content we might show vert scrollbar but we want to flip the whole page on mouse wheel
        bool flipPage = FitContentWheelFlipsPage(dm);
        if (dm && !dm->NeedVScroll()) {
            // if page/pages fully fit in window, flip the whole page
            // logf("  flipping page because !dm->NeedVScroll()\n");
            flipPage = true;
        }
        // Note: pre 3.6 didn't care about horizontallScroll and kZoomFitPage was handled below
        if (flipPage) {
            WheelTurnPage(win, WheelPageTurnDir(win, delta, WheelPageTurnDelta(win, delta)));
            return 0;
        }
    }

    if (gDeltaPerLine == 0) {
        return 0;
    }

    // For SinglePage mode with zoomed content, use continuous scrolling with page transitions
    if (pageScrollbar && vScroll) {
        if (dm->NeedVScroll()) {
            // Use continuous scrolling that handles page transitions at boundaries
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_PAGE;
            GetScrollInfo(win->hwndCanvas, hScroll ? SB_HORZ : SB_VERT, &si);
            int scrollBy = -MulDiv((int)si.nPage, delta * 30, WHEEL_DELTA);
            // on sensitive touchpads delta can be very small
            if (scrollBy == 0) {
                return 0;
            }
            if (hScroll) {
                dm->ScrollXBy(scrollBy);
            } else {
                dm->ScrollYBy(scrollBy, gSettings->scrollEdgeTurnsPage);
            }
            // ScrollYBy updates the thumb via UpdateScrollbars; also force the
            // thin smart bar to appear for wheel-only reading (#5859).
            if (ScrollbarsUseOverlay()) {
                OverlayScrollbarNotifyScroll(hScroll ? win->overlayScrollH : win->overlayScrollV);
            }
            ReadAloudOnUserViewChanged(win);
            return 0;
        }
    }

    if (gDeltaPerLine < 0 && dm) {
        // scroll by (fraction of a) page
        SCROLLINFO si{};
        si.cbSize = sizeof(si);
        si.fMask = SIF_PAGE;
        GetScrollInfo(win->hwndCanvas, hScroll ? SB_HORZ : SB_VERT, &si);
        int scrollBy = -MulDiv((int)si.nPage, delta, WHEEL_DELTA);
        // on sensitive touchpads delta can be very small
        if (scrollBy == 0) {
            return 0;
        }
        if (dm->ScrollFollowsRotation()) {
            if (hScroll && dm->ContentScrollHorizontal()) {
                dm->ScrollYBy(scrollBy, false);
            } else if (hScroll) {
                dm->ScrollXBy(scrollBy);
            } else {
                dm->ScrollContentBy(scrollBy, gSettings->scrollEdgeTurnsPage);
            }
        } else if (hScroll) {
            dm->ScrollXBy(scrollBy);
        } else {
            dm->ScrollYBy(scrollBy, gSettings->scrollEdgeTurnsPage);
        }
        if (ScrollbarsUseOverlay()) {
            bool notifyH = hScroll;
            if (dm->ScrollFollowsRotation() && dm->ContentScrollHorizontal()) {
                notifyH = !hScroll;
            }
            OverlayScrollbarNotifyScroll(notifyH ? win->overlayScrollH : win->overlayScrollV);
        }
        ReadAloudOnUserViewChanged(win);
        return 0;
    }

    // alt while scrolling will scroll by half a page per tick
    // usefull for browsing long files
    if (isAlt) {
        wp = (delta > 0) ? kSbHalfPageUp : kSbHalfPageDown;
        SendMessageW(win->hwndCanvas, WM_VSCROLL, wp, 0);
        return 0;
    }

    if (gSettings->fastScrollOverScrollbar) {
        // scroll faster if the cursor is over the scroll bar
        if (HwndIsCursorOverWindow(win->hwndCanvas)) {
            Point pt = HwndGetCursorPos(win->hwndCanvas);
            if (pt.x < 0 || pt.x >= win->canvasRc.dx) {
                wp = (delta > 0) ? kSbHalfPageUp : kSbHalfPageDown;
                SendMessageW(win->hwndCanvas, WM_VSCROLL, wp, 0);
                return 0;
            }
        }
    }

    win->wheelAccumDelta += delta;
    // Unshifted wheel follows the rotated stack. Shift+wheel stays the other axis.
    if (dm && dm->ScrollFollowsRotation() && (!hScroll || dm->ContentScrollHorizontal())) {
        int line = DpiScale(ScrollLineAmount(gSettings->scrollLineAmount));
        bool crossY = hScroll && dm->ContentScrollHorizontal();
        if (win->wheelAccumDelta < 0) {
            while (win->wheelAccumDelta <= -gDeltaPerLine) {
                if (crossY) {
                    dm->ScrollYBy(line, false);
                } else {
                    dm->ScrollContentBy(line, false);
                }
                win->wheelAccumDelta += gDeltaPerLine;
            }
        } else {
            while (win->wheelAccumDelta >= gDeltaPerLine) {
                if (crossY) {
                    dm->ScrollYBy(-line, false);
                } else {
                    dm->ScrollContentBy(-line, false);
                }
                win->wheelAccumDelta -= gDeltaPerLine;
            }
        }
        if (ScrollbarsUseOverlay()) {
            bool contentH = dm->ContentScrollHorizontal() && !crossY;
            OverlayScrollbarNotifyScroll(contentH ? win->overlayScrollH : win->overlayScrollV);
        }
        ReadAloudOnUserViewChanged(win);
        return 0;
    }
    int prevScrollPos = WheelScrollPosOrTarget(win);

    UINT scrollMsg = hScroll ? WM_HSCROLL : WM_VSCROLL;
    bool didScrollByLine = false;
    if (win->wheelAccumDelta < 0) {
        // SB_LINERIGHT == SB_LINEDOWN, but spell out which axis we mean
        WPARAM scrollWp = hScroll ? SB_LINERIGHT : SB_LINEDOWN; // NOLINT(bugprone-branch-clone)
        while (win->wheelAccumDelta <= -gDeltaPerLine) {
            SendMessageW(win->hwndCanvas, scrollMsg, scrollWp, 0);
            win->wheelAccumDelta += gDeltaPerLine;
            // logf("  line down\n");
            didScrollByLine = true;
        }
    } else {
        // SB_LINELEFT == SB_LINEUP, but spell out which axis we mean
        WPARAM scrollWp = hScroll ? SB_LINELEFT : SB_LINEUP; // NOLINT(bugprone-branch-clone)
        while (win->wheelAccumDelta >= gDeltaPerLine) {
            SendMessageW(win->hwndCanvas, scrollMsg, scrollWp, 0);
            win->wheelAccumDelta -= gDeltaPerLine;
            // logf("  line up\n");
            didScrollByLine = true;
        }
    }
    // in non-continuous mode flip page if necessary (ScrollEdgeTurnsPage off:
    // stay on this page, it is changed by keyboard / toolbar / scrollbar only)
    if (!vScroll || isCont || !gSettings->scrollEdgeTurnsPage) {
        return 0;
    }
    bool didScroll = WheelScrollPosOrTarget(win) != prevScrollPos;
    if (didScroll) {
        // we don't flip a page if we did scroll by line
        win->wheelEdgeAccumDelta = 0;
        return 0;
    }
    // at an edge: a notch that moved nothing turns the page; a fine wheel
    // turns it after a window's height of travel, like a page that fits
    win->wheelEdgeAccumDelta += delta;
    if (IsFineWheel(win, delta)) {
        if (std::abs(win->wheelEdgeAccumDelta) < WheelPageTurnDelta(win, delta)) {
            return 0;
        }
    } else if (!didScrollByLine) {
        // we haven't reached accumulated delta to scroll by line
        return 0;
    }
    win->wheelEdgeAccumDelta = 0;
    if (!WheelMayTurnAtEdge(win)) {
        win->wheelAccumDelta = 0;
        return 0;
    }
    // logf("  flip page: delta: %d, accumDelta: %d\n", (int)delta, (int)win->wheelAccumDelta);
    if (delta > 0) {
        win->ctrl->GoToPrevPage(true);
    } else if (dm) {
        // this page turn continues a scroll, so start the new page at its top
        // even with RememberViewOffsetOnPageTurn on - we're at the bottom of the
        // old page only because we scrolled there (see GoToNextPage(bool))
        dm->GoToNextPage(false);
    } else {
        win->ctrl->GoToNextPage();
    }
    StopSmoothScroll(win);
    win->wheelAccumDelta = 0;
    win->wheelPageTurnTime = TimeGet();
    ReadAloudOnUserViewChanged(win);

    return 0;
}

static LRESULT CanvasOnMouseHWheel(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    if (win->hwndSplit && SplitOther(win) && HwndIsCursorOverWindow(win->hwndSplit)) {
        return SendMessageW(win->hwndSplit, msg, wp, lp);
    }
    // Scroll the ToC sidebar, if it's visible and the cursor is in it
    if (IsSidebarViewShown(win, SidebarView::Bookmarks) && HwndIsCursorOverWindow(win->tocTreeView->hwnd) &&
        !gWheelMsgRedirect) {
        // Note: hwndTocTree's window procedure doesn't always handle
        //       WM_MOUSEHWHEEL and when it's bubbling up, we'd return
        //       here recursively - prevent that
        gWheelMsgRedirect = true;
        LRESULT res = SendMessageW(win->tocTreeView->hwnd, msg, wp, lp);
        gWheelMsgRedirect = false;
        return res;
    }

    if (RefHoverTakesWheel(win, msg, wp, lp)) {
        return 0;
    }

    wp = MaybeInvertWheel(wp);
    short delta = GET_WHEEL_DELTA_WPARAM(wp);
    win->wheelAccumDelta += delta;

    while (win->wheelAccumDelta >= gDeltaPerLine) {
        SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_LINERIGHT, 0);
        win->wheelAccumDelta -= gDeltaPerLine;
    }
    while (win->wheelAccumDelta <= -gDeltaPerLine) {
        SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_LINELEFT, 0);
        win->wheelAccumDelta += gDeltaPerLine;
    }

    return TRUE;
}

static u32 LowerU64(ULONGLONG v) {
    u32 res = (u32)v;
    return res;
}

static LRESULT OnGesture(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return DefWindowProc(win->hwndFrame, msg, wp, lp);
    }

    HGESTUREINFO hgi = (HGESTUREINFO)lp;
    GESTUREINFO gi{};
    gi.cbSize = sizeof(GESTUREINFO);
    TouchState& touchState = win->touchState;

    BOOL ok = GetGestureInfo(hgi, &gi);
    if (!ok) {
        CloseGestureInfoHandle(hgi);
        return 0;
    }

    switch (gi.dwID) {
        case GID_ZOOM: {
            auto curr = (float)LowerU64(gi.ullArguments);
            bool isBegin = gi.dwFlags & GF_BEGIN;
            if (!isBegin) {
                auto prev = touchState.zoomIntermediate;
                float factor = curr / prev;
                Point pt = HwndScreenToClient(win->hwndCanvas, Point(gi.ptsLocation.x, gi.ptsLocation.y));
                float newZoom = ScaleZoomBy(win, factor);
                SmartZoom(win, newZoom, &pt, false);
            }
            touchState.zoomIntermediate = curr;
            break;
        }

        case GID_PAN: {
            // A single finger on the glass is a pan as far as Windows is
            // concerned, whether it moves or not, so a long press and a
            // selection-handle drag both have to be recognized from this
            // stream (issue #538).
            Point cpt = HwndScreenToClient(win->hwndCanvas, Point(gi.ptsLocation.x, gi.ptsLocation.y));
            if (gi.dwFlags & GF_BEGIN) {
                touchState.pressRestPos = gi.ptsLocation;
                touchState.pressRestTime = (DWORD)GetMessageTime();
                touchState.longPressFired = false;
                touchState.panMovedOnce = false;
                // POINTERDOWN already reset these for this contact. Don't
                // clear panDidScroll here: the finger may have started
                // scrolling before the gesture engine sent GF_BEGIN.
                if (win->touchPointerId < 0) {
                    touchState.panDidScroll = false;
                    win->touchLongPressDone = false;
                }
                TouchSelHandle h = HitTestTouchSelHandle(win, cpt.x, cpt.y);
                if (h != TouchSelHandle::None) {
                    // this finger is here to move the selection, not the page
                    logf("touch: gesture grabbed %s handle at %d,%d\n", TouchSelHandleName(h), cpt.x, cpt.y);
                    win->touchSelDragging = h;
                }
            }
            if (win->touchSelDragging != TouchSelHandle::None) {
                if (!(gi.dwFlags & GF_BEGIN)) {
                    DragTouchSelHandle(win, cpt.x, cpt.y);
                }
                if (gi.dwFlags & GF_END) {
                    logf("touch: released %s handle\n", TouchSelHandleName(win->touchSelDragging));
                    win->touchSelDragging = TouchSelHandle::None;
                }
                break;
            }
            if (!(gi.dwFlags & GF_BEGIN)) {
                int slop = DpiScale(10);
                int dx = abs((int)gi.ptsLocation.x - (int)touchState.pressRestPos.x);
                int dy = abs((int)gi.ptsLocation.y - (int)touchState.pressRestPos.y);
                DWORD now = (DWORD)GetMessageTime();
                DWORD restMs = now - touchState.pressRestTime;
                if (dx > slop || dy > slop) {
                    // The first jump is the gesture engine deciding this is a
                    // pan; further movement is the user scrolling, and a pause
                    // after that must not select (issue #6006).
                    if (touchState.panMovedOnce) {
                        MarkTouchPanDidScroll(win);
                    }
                    touchState.panMovedOnce = true;
                    touchState.pressRestPos = gi.ptsLocation;
                    touchState.pressRestTime = now;
                    restMs = 0;
                }
                if (!touchState.panDidScroll && !touchState.longPressFired && !win->touchLongPressDone &&
                    restMs >= kTouchLongPressMs) {
                    touchState.longPressFired = true;
                    logf("touch: finger at rest for %dms at %d,%d -> long press\n", (int)restMs, cpt.x, cpt.y);
                    if (OnTouchLongPress(win, cpt.x, cpt.y)) {
                        // the page must not scroll out from under the selection
                        touchState.panStarted = false;
                        win->touchLongPressDone = true;
                        win->touchSuppressContextMenu = true;
                        break;
                    }
                }
            }
            // Flicking left or right changes the page,
            // panning moves the document in the scroll window
            if (gi.dwFlags == GF_BEGIN) {
                touchState.panStarted = true;
                touchState.panPos = gi.ptsLocation;
                touchState.panScrollOrigX = GetScrollPos(win->hwndCanvas, SB_HORZ);
                // logf("OnGesture: GID_PAN, GF_BEGIN, scrollX: %d\n", touchState.panScrollOrigX);
            } else if (touchState.panStarted) {
                int deltaX = touchState.panPos.x - gi.ptsLocation.x;
                int deltaY = touchState.panPos.y - gi.ptsLocation.y;
                touchState.panPos = gi.ptsLocation;

                // on left / right flick, go to next / prev page
                // unless we can pan/scroll the document
                bool isFlickX = (gi.dwFlags & GF_INERTIA) && (abs(deltaX) > abs(deltaY)) && (abs(deltaX) > 26);
                bool flipPage = false;
                if (!dm->NeedHScroll()) {
                    // if the page is fully visible
                    flipPage = true;
                    // logf("flipPage because !dm->NeedHScroll()");
                }
                if (deltaX > 0 && !dm->CanScrollRight()) {
                    flipPage = true;
                    // logf("flipPage because deltaX > 0 && !dm->CanScrollRight()");
                }
                if (deltaX < 0 && !dm->CanScrollLeft()) {
                    flipPage = true;
                    // logf("flipPage because deltaX < 0 && !dm->CanScrollLeft()");
                }

                if (isFlickX && flipPage) {
                    // deltaX < 0: finger moved left (content follows) → leftward spatial nav
                    // In manga (R2L) mode, left advances (issue #3964)
                    if (deltaX < 0) {
                        bool goNext = dm->GetDisplayR2L();
                        dm->GoToPageHorizontal(false);
                        // show the right-hand part of the page we land on
                        int x = dm->canvasSize.dx - dm->viewPort.dx;
                        // logf("x: %d\n");
                        dm->ScrollXTo(x);
                        OnDocumentVerticalScrollIntent(win, goNext);
                    } else if (deltaX > 0) {
                        bool goNext = !dm->GetDisplayR2L();
                        dm->GoToPageHorizontal(true);
                        dm->ScrollXTo(0);
                        OnDocumentVerticalScrollIntent(win, goNext);
                    }
                    ReadAloudOnUserViewChanged(win);
                    // When we switch pages prevent further pan movement
                    // caused by the inertia
                    touchState.panStarted = false;
                } else {
                    // pan / scroll
                    bool canScrollRightBefore = dm->CanScrollRight();
                    bool canScrollLeftBefore = dm->CanScrollLeft();
                    win->MoveDocBy(deltaX, deltaY);

                    // if pan to the rigth edge, we want to "sticK" to it
                    // and only flip page on the next flick motion
                    bool stopPanning = false;
                    if (canScrollRightBefore != dm->CanScrollRight()) {
                        stopPanning = true;
                        // logf("stopPanning because canScrollRightBefore != dm->CanScrollRight()\n");
                    }
                    if (canScrollLeftBefore != dm->CanScrollLeft()) {
                        stopPanning = true;
                        // logf("stopPanning because canScrollLeftBefore != dm->CanScrollLeft()\n");
                    }
                    if (stopPanning) {
                        touchState.panStarted = false;
                    }
                }
            }
            break;
        }

        case GID_ROTATE:
            // Rotate the PDF 90 degrees in one direction
            if (gi.dwFlags == GF_END && dm) {
                // This is in radians
                double rads = GID_ROTATE_ANGLE_FROM_ARGUMENT(LowerU64(gi.ullArguments));
                // The angle from the rotate is the opposite of the Sumatra rotate, thus the negative
                double degrees = -rads * 180 / M_PI;

                // Playing with the app, I found that I often didn't go quit a full 90 or 180
                // degrees. Allowing rotate without a full finger rotate seemed more natural.
                if (degrees < -120 || degrees > 120) {
                    dm->RotateBy(180);
                } else if (degrees < -45) {
                    dm->RotateBy(-90);
                } else if (degrees > 45) {
                    dm->RotateBy(90);
                }
            }
            break;

        case GID_TWOFINGERTAP:
            // Two-finger tap toggles fullscreen mode
            ToggleFullScreen(win);
            break;

        case GID_PRESSANDTAP:
            // Toggle between Fit Page, Fit Width and Fit Content (same as 'z')
            if (gi.dwFlags == GF_BEGIN) {
                win->ToggleZoom();
            }
            break;

        default:
            // A gesture was not recognized
            break;
    }

    CloseGestureInfoHandle(hgi);
    return 0;
}

// WM_POINTER message support for pen/stylus input
#ifndef WM_POINTERDOWN
constexpr UINT WM_POINTERDOWN = 0x0246;
constexpr UINT WM_POINTERUP = 0x0247;
constexpr UINT WM_POINTERUPDATE = 0x0245;
#endif
#ifndef DM_POINTERHITTEST
constexpr UINT DM_POINTERHITTEST = 0x0250;
#endif

// POINTER_INPUT_TYPE values
constexpr int kSumatraPtTouch = 2;
constexpr int kSumatraPtPen = 3;
constexpr int kSumatraPtTouchpad = 5;

// pointer message flags (in HIWORD of wParam)
constexpr int kSumatraPointerMessageFlagInContact = 0x0004;

// dynamically loaded pointer API (Windows 8+)
// Local ABI declarations keep the Windows 7 build target while using Win8 APIs.
struct SumatraPointerInfo {
    DWORD pointerType;
    UINT32 pointerId;
    UINT32 frameId;
    UINT32 pointerFlags;
    HANDLE sourceDevice;
    HWND hwndTarget;
    POINT ptPixelLocation;
    POINT ptHimetricLocation;
    POINT ptPixelLocationRaw;
    POINT ptHimetricLocationRaw;
    DWORD time;
    UINT32 historyCount;
    INT32 inputData;
    DWORD keyStates;
    UINT64 performanceCount;
    DWORD buttonChangeType;
};

struct SumatraPointerPenInfo {
    SumatraPointerInfo pointerInfo;
    UINT32 penFlags;
    UINT32 penMask;
    UINT32 pressure;
    UINT32 rotation;
    INT32 tiltX;
    INT32 tiltY;
};

constexpr UINT32 kSumatraPenFlagInverted = 0x0002;
constexpr UINT32 kSumatraPenFlagEraser = 0x0004;

typedef BOOL(WINAPI* Sig_GetPointerType)(UINT32 pointerId, DWORD* pointerType);
typedef BOOL(WINAPI* Sig_GetPointerPenInfo)(UINT32 pointerId, SumatraPointerPenInfo* penInfo);
static Sig_GetPointerType DynGetPointerType = nullptr;
static Sig_GetPointerPenInfo DynGetPointerPenInfo = nullptr;
static bool triedLoadPointerApi = false;

static void EnsurePointerApiLoaded() {
    if (triedLoadPointerApi) {
        return;
    }
    triedLoadPointerApi = true;
    HMODULE h = GetModuleHandleW(L"user32.dll");
    if (h) {
        DynGetPointerType = (Sig_GetPointerType)GetProcAddress(h, "GetPointerType");
        DynGetPointerPenInfo = (Sig_GetPointerPenInfo)GetProcAddress(h, "GetPointerPenInfo");
    }
}

// A finger's contact, watched through WM_POINTER* purely to time it. Whether
// the contact later turns into a pan gesture or into a synthesized click, the
// hold is recognized here (issue #538).
static void OnTouchPointer(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Point pt = HwndScreenToClient(hwnd, Point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
    DWORD now = (DWORD)GetTickCount64();
    win->touchLastActivityTime = now;
    if (msg == WM_POINTERDOWN) {
        win->touchDownPos = pt;
        win->touchDownTime = now;
        win->touchPointerId = LOWORD(wp);
        ResetTouchLongPress(win);
        logf("touch: pointer down at %d,%d\n", pt.x, pt.y);
        SetTimer(hwnd, kTouchLongPressTimerID, kTouchLongPressMs, nullptr);
        return;
    }
    if ((int)LOWORD(wp) != win->touchPointerId) {
        // a second finger: that's a gesture, not a press
        KillTimer(hwnd, kTouchLongPressTimerID);
        return;
    }
    if (msg == WM_POINTERUPDATE) {
        if (win->touchLongPressDone) {
            if (win->touchSelDragging != TouchSelHandle::None) {
                DragTouchSelHandle(win, pt.x, pt.y);
            }
            return;
        }
        int slop = DpiScale(10);
        if (abs(pt.x - win->touchDownPos.x) > slop || abs(pt.y - win->touchDownPos.y) > slop) {
            // the finger itself moved: this contact is a scroll, not a press
            MarkTouchPanDidScroll(win);
        }
        return;
    }
    if (msg == WM_POINTERUP) {
        logf("touch: pointer up at %d,%d after %dms, longPressDone=%d\n", pt.x, pt.y, (int)(now - win->touchDownTime),
             (int)win->touchLongPressDone);
        KillTimer(hwnd, kTouchLongPressTimerID);
        if (win->touchSelDragging != TouchSelHandle::None) {
            logf("touch: released %s handle\n", TouchSelHandleName(win->touchSelDragging));
            win->touchSelDragging = TouchSelHandle::None;
        }
        win->touchPointerId = -1;
    }
}

// handle WM_POINTER* messages for pen input by translating to mouse handlers
// pen input on Windows 8+ generates WM_POINTER* instead of WM_LBUTTON*
// and gesture configuration can prevent automatic promotion to mouse messages
static bool OnPointerMessage(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    EnsurePointerApiLoaded();
    if (!DynGetPointerType) {
        return false;
    }

    UINT32 pointerId = LOWORD(wp);
    DWORD pointerType = 0;
    if (!DynGetPointerType(pointerId, &pointerType)) {
        return false;
    }
    if (pointerType == kSumatraPtTouch) {
        // Watch the raw contact but don't consume it: gestures (panning,
        // zooming) still have to come out of DefWindowProc. This is the only
        // place a finger's true timing shows up -- the gesture engine reports a
        // hold as a pan, and if it doesn't claim the contact at all the mouse
        // messages arrive as a single down+up pair at lift, both stamped with
        // the same time (issue #538).
        OnTouchPointer(win, hwnd, msg, wp, lp);
        return false;
    }
    // only handle pen input; let mouse and touch go through normal paths
    if (pointerType != kSumatraPtPen) {
        return false;
    }

    // WM_POINTER* lp contains screen coordinates
    Point pt = HwndScreenToClient(hwnd, Point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
    int x = pt.x;
    int y = pt.y;

    SumatraPointerPenInfo penInfo{};
    bool eraser = DynGetPointerPenInfo && DynGetPointerPenInfo(pointerId, &penInfo) &&
                  (penInfo.penFlags & (kSumatraPenFlagInverted | kSumatraPenFlagEraser)) != 0;
    if (eraser && (IsPlacingInkAnnotation(win) || IsPlacingEraser(win))) {
        WORD flags = HIWORD(wp);
        bool inContact = (flags & kSumatraPointerMessageFlagInContact) != 0;
        if (msg == WM_POINTERDOWN || (msg == WM_POINTERUPDATE && inContact)) {
            AnnotationPlacementEraseDown(win, pt);
        } else {
            AnnotationPlacementEraseEnd(win);
        }
        return true;
    }

    // pointer message flags are in HIWORD(wParam)
    WORD flags = HIWORD(wp);
    WPARAM mouseWp = 0;

    if (msg == WM_POINTERDOWN) {
        mouseWp = MK_LBUTTON;
        OnMouseLeftButtonDown(win, x, y, mouseWp);
        return true;
    }
    if (msg == WM_POINTERUPDATE) {
        bool inContact = (flags & kSumatraPointerMessageFlagInContact) != 0;
        if (inContact) {
            mouseWp = MK_LBUTTON;
        }
        OnMouseMove(win, x, y, mouseWp);
        return true;
    }
    if (msg == WM_POINTERUP) {
        OnMouseLeftButtonUp(win, x, y, mouseWp);
        return true;
    }
    return false;
}

static constexpr UINT_PTR kTouchpadTimerId = 20;
// Request the shortest interval rather than rounding past a system timer tick.
static constexpr UINT kTouchpadFrameMs = USER_TIMER_MINIMUM;
static constexpr u64 kTouchpadIdleTimeoutMs = 500;
static constexpr WCHAR kTouchpadProp[] = L"SumatraPDF.CanvasTouchpad";

static DisplayModel* TouchpadModel(MainWindow* win) {
    DisplayModel* dm = win && !win->isBeingClosed ? win->AsFixed() : nullptr;
    if (!dm || win->InPresentation() || gSettings->mouseWheelTurnsPage || !IsContinuous(dm->GetDisplayMode())) {
        return nullptr;
    }
    return dm;
}

void ScrollCanvasFromTouchpad(MainWindow* win, Point delta) {
    DisplayModel* dm = TouchpadModel(win);
    if (!dm || (delta.x == 0 && delta.y == 0)) {
        return;
    }
    StopSmoothScroll(win);
    ReadingAutoScrollStop(win);
    if (delta.x != 0 && dm->NeedHScroll()) {
        dm->ScrollXBy(delta.x);
    }
    if (delta.y != 0) {
        if (dm->NeedVScroll()) {
            dm->ScrollYBy(delta.y, false);
        }
        OnDocumentVerticalScrollIntent(win, delta.y > 0);
    }
    win->scrollTargetY = dm->yOffset();
    ReadAloudOnUserViewChanged(win);
}

struct TouchpadGesture {
    TouchpadScroll scroll;
    bool inertia = false;
    bool manipulating = false;
    u64 lastContactMs = 0;

    bool ShouldEnd(DIRECTMANIPULATION_STATUS status, u64 now) {
        if (status == DIRECTMANIPULATION_RUNNING || status == DIRECTMANIPULATION_INERTIA) {
            manipulating = true;
            return false;
        }
        if (status == DIRECTMANIPULATION_DISABLED) {
            return true;
        }
        if (manipulating) {
            return status == DIRECTMANIPULATION_READY;
        }
        // An unrecognized contact, such as a tap, may leave the viewport idle.
        bool idle = status == DIRECTMANIPULATION_ENABLED || status == DIRECTMANIPULATION_READY;
        return idle && now - lastContactMs >= kTouchpadIdleTimeoutMs;
    }
};

#if IS_DEBUG
bool TouchpadGesture_UnitTest() {
    TouchpadScroll scroll;
    if (!scroll.Filter({1, 0}, false).IsEmpty() || !scroll.Filter({0, 2}, false).IsEmpty() ||
        !scroll.Filter({1, 2}, false).Eq(0, 4) || !scroll.Filter({3, 5}, false).Eq(0, 5) ||
        !scroll.Filter({15, 1}, false, true).Eq(0, 1) || !scroll.Filter({}, true).IsEmpty()) {
        return false;
    }
    // A wobble, then a sustained turn with a timer tick between samples.
    if (!scroll.Filter({-8, 2}, false).Eq(-8, 0) || !scroll.Filter({1, 6}, false).Eq(1, 0) ||
        !scroll.Filter({4, 2}, false).Eq(4, 0) || !scroll.Filter({0, -6}, false).IsEmpty() ||
        !scroll.Filter({}, false).IsEmpty() || !scroll.Filter({0, -5}, false).Eq(0, -11) ||
        !scroll.Filter({2, -3}, true).Eq(0, -3)) {
        return false;
    }
    if (!scroll.Filter({3, 5}, false).Eq(3, 5) || !scroll.Filter({1, 8}, true).Eq(1, 8) ||
        !scroll.Filter({0, 2}, true).Eq(0, 2)) {
        return false;
    }
    TouchpadGesture gesture;
    if (gesture.ShouldEnd(DIRECTMANIPULATION_ENABLED, 490)) {
        return false;
    }
    gesture.lastContactMs = 490;
    if (gesture.ShouldEnd(DIRECTMANIPULATION_READY, 510) || !gesture.ShouldEnd(DIRECTMANIPULATION_READY, 990)) {
        return false;
    }
    return !gesture.ShouldEnd(DIRECTMANIPULATION_RUNNING, 995) &&
           !gesture.ShouldEnd(DIRECTMANIPULATION_SUSPENDED, 1000) &&
           !gesture.ShouldEnd(DIRECTMANIPULATION_INERTIA, 1010) && gesture.ShouldEnd(DIRECTMANIPULATION_READY, 1020);
}
#endif

struct CanvasTouchpad {
    HWND hwnd;
    AutoReleaseComPtr<IDirectManipulationManager> manager;
    AutoReleaseComPtr<IDirectManipulationUpdateManager> updater;
    AutoReleaseComPtr<IDirectManipulationViewport> viewport;
    AutoReleaseComPtr<IDirectManipulationContent> content;
    bool activated = false;
    bool ticking = false;
    RECT bounds{};
    u64 tabId = 0;
    DisplayModel* model = nullptr;
    PointF appliedOffset;
    float lastScale = 1.f;
    bool pinching = false;
    TouchpadGesture gesture;

    explicit CanvasTouchpad(HWND hwnd) : hwnd(hwnd) {}
    ~CanvasTouchpad();
    bool Open();
    bool Begin(DisplayModel* dm, u64 currentTabId, UINT32 id);
    void Tick(MainWindow* win);
    void End();
};

CanvasTouchpad::~CanvasTouchpad() {
    KillTimer(hwnd, kTouchpadTimerId);
    if (viewport) {
        viewport->Abandon();
    }
    if (activated) {
        manager->Deactivate(hwnd);
    }
}

bool CanvasTouchpad::Open() {
    auto config = (DIRECTMANIPULATION_CONFIGURATION)(DIRECTMANIPULATION_CONFIGURATION_INTERACTION |
                                                     DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_X |
                                                     DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_Y |
                                                     DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_INERTIA |
                                                     DIRECTMANIPULATION_CONFIGURATION_RAILS_X |
                                                     DIRECTMANIPULATION_CONFIGURATION_RAILS_Y |
                                                     DIRECTMANIPULATION_CONFIGURATION_SCALING);
    auto options = (DIRECTMANIPULATION_VIEWPORT_OPTIONS)(DIRECTMANIPULATION_VIEWPORT_OPTIONS_MANUALUPDATE |
                                                         DIRECTMANIPULATION_VIEWPORT_OPTIONS_DISABLEPIXELSNAPPING);
    if (!manager.Create(__uuidof(DirectManipulationManager)) ||
        FAILED(manager->GetUpdateManager(IID_PPV_ARGS(&updater))) ||
        FAILED(manager->CreateViewport(nullptr, hwnd, IID_PPV_ARGS(&viewport))) ||
        FAILED(viewport->GetPrimaryContent(IID_PPV_ARGS(&content))) ||
        FAILED(viewport->ActivateConfiguration(config)) || FAILED(viewport->SetViewportOptions(options)) ||
        FAILED(manager->Activate(hwnd))) {
        return false;
    }
    activated = true;
    return true;
}

bool CanvasTouchpad::Begin(DisplayModel* dm, u64 currentTabId, UINT32 id) {
    if (ticking && (model != dm || tabId != currentTabId)) {
        End();
    }
    if (!ticking &&
        (!GetClientRect(hwnd, &bounds) || IsRectEmpty(&bounds) || FAILED(viewport->SetViewportRect(&bounds)) ||
         FAILED(viewport->Enable()) || FAILED(updater->Update(nullptr)) ||
         !SetTimer(hwnd, kTouchpadTimerId, kTouchpadFrameMs, nullptr))) {
        return false;
    }
    if (FAILED(viewport->SetContact(id))) {
        if (!ticking) {
            KillTimer(hwnd, kTouchpadTimerId);
        }
        return false;
    }
    gesture.lastContactMs = GetTickCount64();
    ticking = true;
    model = dm;
    tabId = currentTabId;
    return true;
}

void CanvasTouchpad::End() {
    KillTimer(hwnd, kTouchpadTimerId);
    ticking = false;
    model = nullptr;
    gesture = {};
    viewport->ReleaseAllContacts();
    viewport->Stop();
    viewport->ZoomToRect(0.f, 0.f, (float)bounds.right, (float)bounds.bottom, FALSE);
    appliedOffset = {};
    lastScale = 1.f;
    pinching = false;
}

void CanvasTouchpad::Tick(MainWindow* win) {
    if (!ticking) {
        return;
    }
    DisplayModel* dm = TouchpadModel(win);
    DIRECTMANIPULATION_STATUS status;
    float transform[6];
    WindowTab* tab = dm ? win->CurrentTab() : nullptr;
    if (!tab || dm != model || tab->lifetimeId != tabId || FAILED(updater->Update(nullptr)) ||
        FAILED(viewport->GetStatus(&status)) || FAILED(content->GetContentTransform(transform, dimofi(transform)))) {
        End();
        return;
    }

    float scale = transform[0];
    PointF offset = {transform[4], transform[5]};
    Point delta{};
    float zoom = 0.f;
    if (scale > 0.f && fabsf(scale - lastScale) > 0.00001f) {
        pinching = true;
        zoom = limitValue(dm->GetZoomVirtual(true) * scale / lastScale, kZoomMin, kZoomMax);
        lastScale = scale;
    } else if (!pinching) {
        // Keep fractional movement until enough has accumulated for a pixel.
        delta = Point((int)(appliedOffset.x - offset.x), (int)(appliedOffset.y - offset.y));
        appliedOffset.x -= (float)delta.x;
        appliedOffset.y -= (float)delta.y;
    }

    // The viewport reports when a gesture and its inertia have finished.
    bool ending = gesture.ShouldEnd(status, GetTickCount64());
    if (gesture.inertia && status == DIRECTMANIPULATION_RUNNING) {
        gesture.scroll = {};
    }
    gesture.inertia = status == DIRECTMANIPULATION_INERTIA;
    if (!pinching && dm->NeedHScroll() && dm->NeedVScroll()) {
        PointF move = gesture.scroll.Filter(PointF((float)delta.x, (float)delta.y), ending, gesture.inertia);
        delta = Point((int)move.x, (int)move.y);
    }
    if (ending) {
        End();
    }
    if (zoom > 0.f && zoom != dm->GetZoomVirtual(true)) {
        StopSmoothScroll(win);
        Point anchor = HwndGetCursorPos(hwnd);
        SmartZoom(win, zoom, &anchor, false);
        return;
    }
    ScrollCanvasFromTouchpad(win, delta);
}

// Direct Manipulation only sends DM_POINTERHITTEST to a window it has been activated for, so it's
// created and activated together with the canvas window (WM_CREATE), not on the first contact
static CanvasTouchpad* GetOrCreateCanvasTouchpad(HWND hwnd) {
    auto* touchpad = (CanvasTouchpad*)GetPropW(hwnd, kTouchpadProp);
    if (!touchpad) {
        touchpad = new CanvasTouchpad(hwnd);
        if (!touchpad->Open() || !SetPropW(hwnd, kTouchpadProp, touchpad)) {
            delete touchpad;
            return nullptr;
        }
    }
    return touchpad;
}

static bool HandleTouchpadContact(MainWindow* win, HWND hwnd, WPARAM wp) {
    DisplayModel* dm = TouchpadModel(win);
    WindowTab* tab = dm ? win->CurrentTab() : nullptr;
    if (!tab) {
        return false;
    }
    EnsurePointerApiLoaded();
    UINT32 id = LOWORD(wp);
    DWORD type = 0;
    if (!DynGetPointerType || !DynGetPointerType(id, &type) || type != kSumatraPtTouchpad) {
        return false;
    }

    u64 tabId = tab->lifetimeId;
    auto* touchpad = GetOrCreateCanvasTouchpad(hwnd);
    if (!touchpad) {
        return false;
    }
    return touchpad->Begin(dm, tabId, id);
}

static LRESULT WndProcCanvasFixedPageUI(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // DbgLogMsg("canvas:", hwnd, msg, wp, lp);

    if (!IsMainWindowValid(win)) {
        bool hwndValid = IsWindow(hwnd);
        logf("WndProcCanvasFixedPageUI: MainWindow win: 0x%p is no longer valid, msg: %d, hwnd valid: %d\n", win,
             (int)msg, (int)hwndValid);
        ReportIf(true);
        return 0;
    }

    int x = GET_X_LPARAM(lp);
    int y = GET_Y_LPARAM(lp);
    switch (msg) {
        case WM_PAINT:
            if (gRedrawLog) {
                RECT urc;
                GetUpdateRect(hwnd, &urc, FALSE);
                logf("redraw: WM_PAINT hwnd=0x%p (canvas-fixed) rc=(%d,%d,%d,%d)\n", hwnd, urc.left, urc.top, urc.right,
                     urc.bottom);
            }
            OnPaintDocument(win);
            return 0;

        case WM_MOUSEMOVE:
            if (TabHasSignatures(win->CurrentTab())) {
                int idx = SignatureAtPoint(win, {x, y});
                SetHoveredSignature(win, idx);
                if (idx >= 0) {
                    CanvasTrackMouseLeave(win);
                }
            }
            OnMouseMove(win, x, y, wp);
            return 0;

        case WM_MOUSELEAVE:
            win->annotationUnderCursor = nullptr;
            // the link tip is topmost and doesn't hide itself: a window that
            // comes up under the pointer would leave it on top (#6687)
            win->DeleteToolTip();
            HideAnnotationHoverOverlay(win);
            ReadingBarOnMouseLeave(win);
            SetHoveredSignature(win, -1);
            ScheduleRepaint(win, 0);
            RefHoverOnCanvasMouseLeave(win->refHover, win->hwndCanvas, gSettings->citationHoverDelay);
            return 0;

        case WM_LBUTTONDOWN:
            if (!AlignComparisonClick(win, win->AsFixed(), Point(x, y))) {
                OnMouseLeftButtonDown(win, x, y, wp);
            }
            return 0;

        case WM_LBUTTONUP:
            OnMouseLeftButtonUp(win, x, y, wp);
            return 0;

        case WM_CAPTURECHANGED:
            ReadingBarCancelDrag(win);
            LaserTrailOnCaptureChanged(win, (HWND)lp);
            ContentEditOnCaptureChanged(win);
            AnnotationPlacementEraseEnd(win);
            return 0;

        case WM_LBUTTONDBLCLK:
            OnMouseLeftButtonDblClk(win, x, y, wp);
            return 0;

        case WM_MBUTTONDOWN:
            // drive auto-scroll from a high-frequency timer (with fractional-pixel
            // accumulation in the handler) so it's smooth, not choppy (issue #2693)
            // TODO: Create window that shows location of initial click for reference
            // no auto-scroll while an annotation is selected; a running one can still be stopped
            if (AnnotationLockingMouse(win) && win->mouseAction != MouseAction::Scrolling) {
                return 0;
            }
            ReadingAutoScrollStop(win);
            ToggleAutoScroll(win, x, y);
            return 0;

        case WM_MBUTTONUP:
            OnMouseMiddleButtonUp(win, wp);
            return 0;

        case WM_RBUTTONDOWN:
            OnMouseRightButtonDown(win, x, y);
            return 0;

        case WM_RBUTTONUP:
            OnMouseRightButtonUp(win, x, y, wp);
            return 0;

        case WM_RBUTTONDBLCLK:
            OnMouseRightButtonDblClick(win, x, y, wp);
            return 0;

        case WM_VSCROLL:
            OnVScroll(win, wp);
            return 0;

        case WM_HSCROLL:
            OnHScroll(win, wp);
            return 0;

        case WM_MOUSEWHEEL:
            return CanvasOnMouseWheel(win, msg, wp, lp);

        case WM_MOUSEHWHEEL:
            return CanvasOnMouseHWheel(win, msg, wp, lp);

        case WM_SETCURSOR:
            if (OnSetCursor(win, hwnd)) {
                return TRUE;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_CONTEXTMENU: {
            bool fromKeyboard = (x == -1 || y == -1);
            if (fromKeyboard) {
                // if invoked with a keyboard (shift-F10) use current mouse position
                Point pt = HwndGetCursorPos(hwnd);
                x = pt.x;
                y = pt.y;
            } else {
                // lParam is in screen coordinates for a real context-menu click
                Point pt = HwndScreenToClient(hwnd, Point(x, y));
                x = pt.x;
                y = pt.y;
            }
            // super defensive
            x = std::max(x, 0);
            y = std::max(y, 0);
            // Windows turns a held finger into a context menu of its own, which
            // arrives after we've already selected the word. Swallow that one
            // menu -- and only that one, so a later right-click still opens it
            // (issue #538).
            if (!fromKeyboard && win->touchSuppressContextMenu) {
                win->touchSuppressContextMenu = false;
                logf("touch: swallowing the context menu that followed the long press\n");
                return 0;
            }
            // A long press with a finger arrives as WM_CONTEXTMENU. Over text
            // that means "select this word" the way a phone browser does, so
            // the menu is suppressed there; everywhere else it still opens
            // (issue #538).
            // On a device where a hold does arrive as WM_CONTEXTMENU (a pen,
            // or touch with panning off) treat it as a long press too; the
            // gesture path above has usually handled it already.
            if (!fromKeyboard && !win->touchState.panDidScroll &&
                (win->lastInputWasTouch || IsMouseMessageFromTouch()) && OnTouchLongPress(win, x, y)) {
                return 0;
            }
            OnWindowContextMenu(win, x, y);
            return 0;
        }

        case WM_GESTURE:
            return OnGesture(win, msg, wp, lp);

        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP:
            if (OnPointerMessage(win, hwnd, msg, wp, lp)) {
                return 0;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case kWmTabletQuerySystemGestureStatus:
            if (PlacementPenDraws(win)) {
                return kTabletDrawingGestureStatus;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_NCPAINT:
            // Do not call ShowScrollBar here. Visibility is owned by
            // UpdateScrollbars; ShowScrollBar mid-NCPAINT re-enters uxtheme /
            // comctl32 while the themed native scrollbar is already painting
            // and can AV (null + 8) under dark themes (crash 8c1831c15000001).
            // Overlay/hidden modes strip WS_*SCROLL in WM_NCCALCSIZE instead.
            goto def;
    }
def:
    return DefWindowProc(hwnd, msg, wp, lp);
}

///// methods needed for ChmUI canvases (should be subclassed by HtmlHwnd) /////

// Wipe leftover pixels from a previous tab (the canvas HWND is shared). Without
// this, resize / WM_SETREDRAW flashes the last PDF/CBR paint around WebView2.
void FillCanvasThemeBackground(HWND hwndCanvas) {
    if (!hwndCanvas) {
        return;
    }
    HDC hdc = GetDC(hwndCanvas);
    HdcFillRect(hdc, HwndClientRect(hwndCanvas), ThemeMainWindowBackgroundColor());
    ReleaseDC(hwndCanvas, hdc);
}

static LRESULT WndProcCanvasChmUI(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            HdcFillRect(hdc, ToRect(ps.rcPaint), ThemeMainWindowBackgroundColor());
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            win->DeleteToolTip();
            return DefWindowProc(hwnd, msg, wp, lp);

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
}

///// methods needed for FixedPageUI canvases with loading error /////

// "Error loading <name>" with the file name in bold, centered in r. The
// translation decides where the name sits in the sentence, so split its format
// string around the %s instead of assuming the name comes last. Falls back to
// one plain run for RTL, where laying runs out left to right would be wrong.
static void DrawLoadErrorLine(Gfx* gfx, Rect r, Str name, PlatformFont* font, Color textColor) {
    Str tmpl = Tr("Error loading %s");
    int at = str::IndexOf(tmpl, StrL("%s"));
    if (at < 0 || IsUIRtl()) {
        u32 flags = gfxTextCenter | gfxTextVCenter | (IsUIRtl() ? gfxTextRtl : 0);
        gfx->DrawText(fmt(tmpl.s, name), r, flags, font, textColor);
        return;
    }
    Str prefix = Str(tmpl.s, at);
    Str suffix = Str(tmpl.s + at + 2, tmpl.len - at - 2);

    PlatformFont* boldFont = GetBoldPlatformFont(font);
    Size szName = gfx->MeasureText(name, boldFont);
    int dxPrefix = len(prefix) > 0 ? gfx->MeasureText(prefix, font).dx : 0;
    int dxSuffix = len(suffix) > 0 ? gfx->MeasureText(suffix, font).dx : 0;
    int x = r.x + ((r.dx - (dxPrefix + szName.dx + dxSuffix)) / 2);
    int y = r.y + ((r.dy - szName.dy) / 2);

    u32 flags = gfxTextSingleLine | gfxTextNoClip;
    if (len(prefix) > 0) {
        gfx->DrawTextAt(prefix, {x, y}, flags, font, textColor);
        x += dxPrefix;
    }
    gfx->DrawTextAt(name, {x, y}, flags, boldFont, textColor);
    x += szName.dx;
    if (len(suffix) > 0) {
        gfx->DrawTextAt(suffix, {x, y}, flags, font, textColor);
    }
}

// a red that stays readable on both a light and a dark canvas background
static Color LoadErrorTextColor() {
    if (IsLightColor(ThemeMainWindowBackgroundColor())) {
        return MkRgb(0xc6, 0x28, 0x28);
    }
    return MkRgb(0xef, 0x9a, 0x9a);
}

// "Open in hex view" under the error, unless the file is gone
static void DrawLoadErrorHexLink(MainWindow* win, Gfx* gfx, Rect rc, bool hasReason, PlatformFont* font) {
    WindowTab* tab = win->CurrentTab();
    if (!file::Exists(tab->filePath) || !CanAccessDisk()) {
        return;
    }
    Str txt = Tr("Open in hex view");
    Size sz = gfx->MeasureText(txt, font);
    int lineDy = PlatformFontMeasureText(font, txt).dy;
    // the error line's y, then past it (and the reason) with a blank line's gap
    int nameY = rc.y + (rc.dy - (hasReason ? lineDy : 0) - lineDy) / 2;
    int y = nameY + lineDy * (hasReason ? 2 : 1) + lineDy / 2;
    Rect r(rc.x + (rc.dx - sz.dx) / 2, y, sz.dx, sz.dy);
    gfx->DrawTextAt(txt, r.TL(), gfxTextSingleLine | gfxTextNoClip, font, ThemeWindowLinkColor());
    win->loadErrorHexLinkRc = r;
}

static void OnPaintDocumentStatus(MainWindow* win) {
    win->loadErrorHexLinkRc = {};
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(win->hwndCanvas, &ps);
    SetLayout(hdc, 0);

    Gfx* gfx = GfxCreate(hdc);
    PlatformFont* fontRightTxt = GetUserGuiFont(StrL("MS Shell Dlg"), DpiScale(14));
    auto bgCol = ThemeMainWindowBackgroundColor();
    gfx->FillRect(ToRect(ps.rcPaint), bgCol);
    auto* tab = win->CurrentTab();
    Str filePath = tab->filePath;
    if (filePath) {
        TempStr msg;
        if (tab->loadState == WindowTab::LoadState::Loading || tab->loadState == WindowTab::LoadState::LoadedPending) {
            // the 1s loading timer re-reads the copy progress and elapsed time
            msg = LoadingMessageTemp(tab);
            u32 flags = gfxTextCenter | gfxTextVCenter | (IsUIRtl() ? gfxTextRtl : 0);
            gfx->DrawText(msg, HwndClientRect(win->hwndCanvas), flags, fontRightTxt, ThemeWindowTextColor());
        } else {
            // red, with the file name in bold and the reason (file gone, no
            // permission, locked by another program) on a second line: a bare
            // "Error loading foo.pdf" left the user with nothing to act on
            SetTextColor(hdc, LoadErrorTextColor());
            TempStr name = path::GetBaseNameTemp(filePath);
            Rect rc = HwndClientRect(win->hwndCanvas);
            Str reason = tab->loadErrorReason;
            Rect top = rc;
            if (len(reason) > 0) {
                int lineDy = PlatformFontMeasureText(fontRightTxt, name).dy;
                top.dy -= lineDy;
                Rect bottom = rc;
                bottom.y += lineDy;
                bottom.dy -= lineDy;
                u32 flags = gfxTextCenter | gfxTextVCenter | (IsUIRtl() ? gfxTextRtl : 0);
                gfx->DrawText(reason, bottom, flags, fontRightTxt, LoadErrorTextColor());
            }
            DrawLoadErrorLine(gfx, top, name, fontRightTxt, LoadErrorTextColor());
            DrawLoadErrorHexLink(win, gfx, rc, len(reason) > 0, fontRightTxt);
        }
    }
    delete gfx;
    DrawCanvasKeyboardFocusIfNeeded(win, hdc);

    EndPaint(win->hwndCanvas, &ps);
}

static LRESULT WndProcCanvasLoadError(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_PAINT:
            if (gRedrawLog) {
                logf("redraw: WM_PAINT hwnd=0x%p (canvas-error)\n", hwnd);
            }
            OnPaintDocumentStatus(win);
            return 0;

        case WM_SETCURSOR:
            win->DeleteToolTip();
            if (win->loadErrorHexLinkRc.Contains(HwndGetCursorPos(hwnd))) {
                SetCursorCached(IDC_HAND);
                return TRUE;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_LBUTTONUP:
            if (win->loadErrorHexLinkRc.Contains(Point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)))) {
                HwndSendCommand(win->hwndFrame, CmdViewAsHex);
                return 0;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
}

///// methods needed for all types of canvas /////

struct RepaintTaskData {
    MainWindow* win = nullptr;
    int delayInMs = 0;
};

static void RepaintTask(RepaintTaskData* d) {
    AutoDelete delData(d);

    auto* win = d->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (!d->delayInMs) {
        WndProcCanvas(win->hwndCanvas, WM_TIMER, kRepaintTimerID, 0);
    } else if (!win->delayedRepaintTimer) {
        win->delayedRepaintTimer = SetTimer(win->hwndCanvas, kRepaintTimerID, (uint)d->delayInMs, nullptr);
    }
}

void ScheduleRepaint(MainWindow* win, int delayInMs) {
    if (gRedrawLog) {
        logf("redraw: ScheduleRepaint delayMs=%d canvas=0x%p\n", delayInMs, win->hwndCanvas);
    }
    auto* data = new RepaintTaskData;
    data->win = win;
    data->delayInMs = delayInMs;
    auto fn = MkFunc0<RepaintTaskData>(RepaintTask, data);
    // even though RepaintAsync is mostly called from the UI thread,
    // we depend on the repaint message to happen asynchronously
    uitask::Post(fn, "Repaint");
}

static void OnTimer(MainWindow* win, HWND hwnd, WPARAM timerId) {
    Point pt;

    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }

    switch (timerId) {
        case kRepaintTimerID:
            win->delayedRepaintTimer = 0;
            KillTimer(hwnd, kRepaintTimerID);
            // Only the canvas needs a document repaint (scroll, page render,
            // selection, etc.). RedrawAllIncludingNonClient() repaints the
            // entire frame and all children, so the toolbar "Page:" label and
            // page-number edit flash on every scroll even when the page is
            // unchanged (very visible with tall comic pages).
            HwndInvalidate(hwnd);
            break;

        case kAnnotationResizeRerenderTimerID:
            CancelAnnotationResizeRerender(win);
            MainWindowRerender(win);
            break;

        case kAnnotationNudgeTimerID:
            FinishAnnotationNudge(win);
            break;

        case kSidebarOverlayTimerID:
            UpdateSidebarOverlay(win, SidebarOverlayUpdate::Mouse);
            break;

        case kCommentHoverTimerID:
            CommentHoverOnTimer(win);
            break;

        case kInkHoldTimerID:
            KillTimer(hwnd, kInkHoldTimerID);
            AnnotationPlacementInkHoldElapsed(win);
            break;

        case kTouchLongPressTimerID: {
            KillTimer(hwnd, kTouchLongPressTimerID);
            if (win->touchState.panDidScroll || win->touchState.longPressFired) {
                logf("touch: long press timer ignored (already panned or fired)\n");
                break;
            }
            Point dp = win->touchDownPos;
            logf("touch: long press timer fired at %d,%d, mouseAction=%d\n", dp.x, dp.y, (int)win->mouseAction);
            win->touchLongPressDone = true;
            win->touchState.longPressFired = true;
            if (OnTouchLongPress(win, dp.x, dp.y)) {
                // The press selects the word and stops there. Carrying straight
                // on into a drag looks like a good idea but the finger is never
                // quite still, so the selection creeps into the lines below
                // before it is even lifted; extending is what the handles are
                // for (issue #538).
                // Windows will raise its own press-and-hold menu next
                win->touchSuppressContextMenu = true;
            }
            break;
        }

        case kSelectSmoothScrollTimerID:
            if (MouseAction::Selecting == win->mouseAction || MouseAction::SelectingText == win->mouseAction) {
                pt = HwndGetCursorPos(win->hwndCanvas);
                if (NeedsSelectionEdgeAutoscroll(win, pt.x, pt.y)) {
                    OnMouseMove(win, pt.x, pt.y, MK_CONTROL);
                }
            } else {
                KillTimer(hwnd, kSelectSmoothScrollTimerID);
            }
            break;

        case kSlideshowTimerID:
            SlideshowTick(win);
            break;

        case kReadingAutoScrollTimerID:
            ReadingAutoScrollTick(win);
            break;

        case kLaserTrailTimerID:
            LaserTrailOnTimer(win);
            break;

        case kHideCursorTimerID:
            // logf("got kHideCursorTimerID\n");
            KillTimer(hwnd, kHideCursorTimerID);
            // a laser pointer that disappears when you stop moving it would be
            // useless, so it opts out of the presentation-mode cursor hiding
            if (win->InPresentation() && !IsLaserPointerActive()) {
                // logf("hiding cursor because win->presentations\n");
                SetCursor((HCURSOR) nullptr);
            }
            break;

        case kRefHoverTimerID:
        case kRefHoverHideTimerID:
            RefHoverOnCanvasTimer(win->refHover, hwnd, win->AsFixed(), timerId);
            break;

        case kLinkFollowTimerID:
            // scrolling settled: relabel the links that are on screen now
            KillTimer(hwnd, kLinkFollowTimerID);
            KeyboardLinkFollowingRecompute(win);
            ScheduleRepaint(win, 0);
            break;

        case kTextSelectCaretTimerID:
            SelectTextWithKeyboardBlinkCaret(win);
            break;

        case kSelectionToolbarShowTimerID:
            // the selection settled: pop up the floating selection toolbar
            SelectionToolbarOnShowTimer(win);
            break;

        case kHideFwdSearchMarkTimerID:
            win->fwdSearchMark.hideStep++;
            if (1 == win->fwdSearchMark.hideStep) {
                SetTimer(hwnd, kHideFwdSearchMarkTimerID, kHideFwdSearchMarkDecayIntervalInMs, nullptr);
            } else if (win->fwdSearchMark.hideStep >= kHideFwdSearchMarkSteps) {
                KillTimer(hwnd, kHideFwdSearchMarkTimerID);
                win->fwdSearchMark.show = false;
                ScheduleRepaint(win, 0);
            } else {
                ScheduleRepaint(win, 0);
            }
            break;

        case kFindFlashTimerID:
            if (!FindFlashStep(win)) {
                KillTimer(hwnd, kFindFlashTimerID);
            }
            ScheduleRepaint(win, 0);
            break;

        case kReadAloudHighlightTimerID:
            if (ReadAloudNarrationTick(win)) {
                break;
            }
            if (GetReadAloudSourceTab()) {
                TtsProcessEvents();
                ReadAloudAfterTtsEvents();
                int pos = TtsGetSpokenPosUtf8();
                static int sLastTtsPos = -999;
                if (pos != sLastTtsPos) {
                    sLastTtsPos = pos;
                    DBG_TTS(dbgtts("tick pos=%d speaking=%d\n", pos, (int)TtsIsSpeaking()));
                    ReadAloudUpdateAutoScroll(win);
                    HwndInvalidate(hwnd);
                }
                ReadAloudPlaybackBarTick(win);
            } else {
                ReadAloudHighlightTimerStop(win);
            }
            break;

        case kAutoReloadTimerID: {
            KillTimer(hwnd, kAutoReloadTimerID);
            auto trigger = IsThreadInMenuMode() ? AutoReloadTrigger::TimerInMenu : AutoReloadTrigger::Timer;
            auto action = DecideAutoReload(win->CurrentTab(), trigger);
            if (action == AutoReloadAction::Retry) {
                SetTimer(hwnd, kAutoReloadTimerID, kAutoReloadDelayInMs, nullptr);
            } else if (action == AutoReloadAction::Reload) {
                // A timer must never ask for a password (#3493).
                AutoReloadDocument(win, false);
            }
            break;
        }

        case kSmoothScrollTimerID:
            if (TimeSinceInMs(win->scrollAnimLastTime) >= kSmoothScrollTimerMs) {
                OnSmoothScrollFrame(win);
            }
            break;
    }
}

static void GetDropFilesResolved(HDROP hDrop, bool dragFinish, StrVec& files) {
    int nFiles = DragQueryFile(hDrop, DRAGQUERY_NUMFILES, nullptr, 0);
    for (int i = 0; i < nFiles; i++) {
        Str path = DragQueryFileTemp(hDrop, i);
        if (len(path) == 0) {
            continue;
        }
        if (str::EndsWithI(path, StrL(".lnk"))) {
            TempStr resolved = ResolveLnkTemp(path);
            if (resolved) {
                path = resolved;
            }
        }
        files.Append(path);
    }
    if (dragFinish) {
        DragFinish(hDrop);
    }
}

static void OnDropFiles(MainWindow* win, HDROP hDrop, bool dragFinish) {
    StrVec files;
    bool isShift = IsShiftPressed();

    GetDropFilesResolved(hDrop, dragFinish, files);
    if (isShift && !win) {
        win = CreateAndShowMainWindow(nullptr);
    }
    StartLoadDocuments(files, win);
}

void OpenDownloadedPath(Str* path) {
    MainWindow* win = FindMainWindowByHwnd(GetForegroundWindow());
    if (!win && len(gWindows) > 0) {
        win = gWindows[0];
    }
    if (win) {
        LoadArgs args(*path, win);
        StartLoadDocument(&args);
    }
    str::Free(*path);
    delete path;
}

class CanvasDropTarget : public IDropTarget {
    AtomicInt refCount = 1;
    HWND hwnd = nullptr;
    DWORD effect = DROPEFFECT_NONE; // for the drag that is over the canvas

  public:
    explicit CanvasDropTarget(HWND h) : hwnd(h) {}

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return AtomicIntInc(&refCount); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG r = InterlockedDecrement(&refCount);
        if (r == 0) {
            delete this;
        }
        return r;
    }

    STDMETHODIMP DragEnter(IDataObject* dataObj, __unused DWORD grfKeyState, __unused POINTL pt,
                           DWORD* pdwEffect) override {
        // an image dragged out of a canvas is a file too: letting it go over a
        // canvas must not open that file
        bool isOwnImage = gInCanvasDragDrop && DataObjectHasFiles(dataObj);
        effect = isOwnImage ? DROPEFFECT_NONE : DROPEFFECT_COPY;
        if (DataObjectHasFiles(dataObj) || DataObjectHasUrl(dataObj)) {
            *pdwEffect = effect;
        } else {
            *pdwEffect = DROPEFFECT_NONE;
        }
        return S_OK;
    }

    STDMETHODIMP DragOver(__unused DWORD grfKeyState, __unused POINTL pt, DWORD* pdwEffect) override {
        *pdwEffect = effect;
        return S_OK;
    }

    STDMETHODIMP DragLeave() override { return S_OK; }

    STDMETHODIMP Drop(IDataObject* dataObj, DWORD /*grfKeyState*/, __unused POINTL pt, DWORD* pdwEffect) override {
        *pdwEffect = effect;
        if (effect == DROPEFFECT_NONE) {
            return S_OK;
        }

        // first try file drops (CF_HDROP)
        FORMATETC fmtHDrop = {CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        HRESULT hr = dataObj->GetData(&fmtHDrop, &medium);
        if (SUCCEEDED(hr) && medium.hGlobal) {
            HDROP hDrop = (HDROP)medium.hGlobal;
            MainWindow* win = FindMainWindowByHwnd(hwnd);
            if (win) {
                OnDropFiles(win, hDrop, false);
            }
            ReleaseStgMedium(&medium);
            return S_OK;
        }

        // try URL drop
        TempStr url = GetUrlFromDataObject(dataObj);
        if (len(url) == 0) {
            // fall back to plain text
            TempStr text = GetTextFromDataObject(dataObj);
            if (text && (str::StartsWithI(text, StrL("http://")) || str::StartsWithI(text, StrL("https://")))) {
                url = text;
            }
        }

        if (url) {
            auto* data = new DownloadAndOpenUrlData();
            data->url = str::Dup(url);
            auto fn = MkFunc0<DownloadAndOpenUrlData>(DownloadAndOpenUrl, data);
            RunAsync(fn, StrL("DownloadAndOpenUrl"));
        }

        return S_OK;
    }
};

void RegisterCanvasDropTarget(HWND hwndCanvas) {
    auto* dt = new CanvasDropTarget(hwndCanvas);
    RegisterDragDrop(hwndCanvas, dt);
    dt->Release(); // RegisterDragDrop AddRef'd it
}

void RevokeCanvasDropTarget(HWND hwndCanvas) {
    RevokeDragDrop(hwndCanvas);
}

// The vertical bar marks where the search matches are. Everything that moves
// them (a search, the current match, zoom, a page change, another tab) repaints
// the canvas, so each paint brings them up to date (they're cached).
static void SyncFindScrollMarkers(MainWindow* win) {
    if (!win->overlayScrollV) {
        return;
    }
    Vec<float> markers;
    float current = -1;
    FindScrollMarkers(win, markers, &current);
    OverlayScrollbarSetFindMarkers(win->overlayScrollV, markers, current, kFindOtherMatchColor,
                                   FindCurrentMatchColor());
}

LRESULT CALLBACK WndProcCanvas(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DpiScope dpiScope(hwnd);
    // messages that don't require win

    if (msg == WM_CREATE) {
        GetOrCreateCanvasTouchpad(hwnd);
    }
    if (msg == WM_NCDESTROY) {
        delete (CanvasTouchpad*)RemovePropW(hwnd, kTouchpadProp);
        // the child windows are gone already, and so may be the frame's WM_DESTROY
        return DefWindowProc(hwnd, msg, wp, lp);
    }

    if (msg == WM_NCCALCSIZE && wp == TRUE) {
        // When overlay/hidden scrollbars are active, SetScrollInfo still adds
        // WS_VSCROLL/WS_HSCROLL styles. Handle WM_NCCALCSIZE to prevent Windows
        // from reserving non-client space for native scrollbars.
        if (ScrollbarsAreHidden() || ScrollbarsUseOverlay()) {
            // strip scroll styles that SetScrollInfo may have added
            DWORD style = GetWindowLong(hwnd, GWL_STYLE);
            if (style & (WS_VSCROLL | WS_HSCROLL)) {
                SetWindowLong(hwnd, GWL_STYLE, (LONG)style & ~(WS_VSCROLL | WS_HSCROLL));
            }
            // let DefWindowProc calculate NC size without scroll styles
            return DefWindowProc(hwnd, msg, wp, lp);
        }
    }

    if (msg == WM_CTLCOLOREDIT) {
        HBRUSH br = FreeTextInPlaceEditCtlColor((HWND)lp, (HDC)wp);
        if (br) {
            return (LRESULT)br;
        }
    }

    // the canvas hosts wingui controls (the home page's search box); this hands
    // them their own messages (WM_CTLCOLOR*, ...) so they color themselves
    LRESULT res = TryReflectMessages(hwnd, msg, wp, lp);
    if (res) {
        return res;
    }

    MainWindow* win = FindMainWindowByHwnd(hwnd);
    switch (msg) {
        case WM_DROPFILES:
            ReportIf(lp != 0 && lp != 1);
            OnDropFiles(win, (HDROP)wp, !lp);
            return 0;

            // https://docs.microsoft.com/en-us/windows/win32/winmsg/wm-erasebkgnd
        case WM_ERASEBKGND: {
            if (gRedrawLog) {
                Rect rc = HwndClientRect(hwnd);
                logf("redraw: WM_ERASEBKGND hwnd=0x%p (canvas) rc=(%d,%d,%d,%d)\n", hwnd, rc.x, rc.y, rc.dx, rc.dy);
            }
            // markdown/CHM: fill now so leftover pixels from a previous tab
            // cannot show through while WebView2 is resized
            if (win && IsBrowserDocController(win->ctrl)) {
                HdcFillRect((HDC)wp, HwndClientRect(hwnd), ThemeMainWindowBackgroundColor());
                return 1;
            }
            // don't paint here; old content stays until WM_PAINT covers it
            // (CS_HREDRAW|CS_VREDRAW removed so no transparent flash)
            return 1;
        }

        case WM_NCHITTEST: {
            // return HTTRANSPARENT near frame edges so the parent frame
            // can handle resize hit-testing beyond kFrameBorderSize
            // (the frame has no resize border when maximized or full screen)
            if (win && win->tabsInTitlebar && !IsZoomed(GetParent(hwnd)) && !win->IsFullScreenOrPresentation()) {
                int x = GET_X_LPARAM(lp);
                int y = GET_Y_LPARAM(lp);
                Rect wrc = HwndWindowRect(GetParent(hwnd));
                int b = kFrameResizeHitTest;
                if ((x - wrc.x) < b || (wrc.x + wrc.dx - x) <= b || (y - wrc.y) < b || (wrc.y + wrc.dy - y) <= b) {
                    return HTTRANSPARENT;
                }
            }
            break;
        }
    }

    // the frame forwards the wheel here and DefWindowProc would hand it back to
    // the frame: recursion until the stack overflows
    bool isWheel = msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL;
    if (!win) {
        return isWheel ? 0 : DefWindowProc(hwnd, msg, wp, lp);
    }

    // Window close deletes controllers while DestroyWindow (WebView2, etc.) can
    // still deliver canvas messages; don't touch win->ctrl after that starts.
    if (win->isBeingClosed) {
        return isWheel ? 0 : DefWindowProc(hwnd, msg, wp, lp);
    }

    // The caption can take over the pointer before the canvas gets another move.
    if (win->isToolbarOverlay && (msg == WM_MOUSEMOVE || msg == WM_MOUSELEAVE)) {
        if (msg == WM_MOUSEMOVE) {
            TrackMouseLeave(hwnd);
        }
        UpdateOverlayToolbarForMouse(win);
    }
    if (msg == WM_PAINT) {
        SyncFindScrollMarkers(win);
    }

    // messages that require win
    switch (msg) {
        case DM_POINTERHITTEST:
            if (HandleTouchpadContact(win, hwnd, wp)) {
                return 0;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_TIMER:
            if (wp == kTouchpadTimerId) {
                auto* touchpad = (CanvasTouchpad*)GetPropW(hwnd, kTouchpadProp);
                if (touchpad) {
                    touchpad->Tick(win);
                }
                return 0;
            }
            OnTimer(win, hwnd, wp);
            return 0;

        case kWmSmoothScrollFrame:
            OnSmoothScrollFrame(win);
            return 0;

        case WM_KILLFOCUS:
            // stop middle-button auto-scroll when the canvas loses focus, e.g.
            // the user clicked the bookmarks/menu or minimized the window (#3203)
            if (win->mouseAction == MouseAction::Scrolling) {
                StopAutoScroll(win);
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_SIZE:
            if (!IsIconic(win->hwndFrame)) {
                if (gRedrawLog) {
                    Rect rc = HwndClientRect(hwnd);
                    logf("redraw: WM_SIZE hwnd=0x%p (canvas) size=(%d,%d)\n", hwnd, rc.dx, rc.dy);
                }
                win->UpdateCanvasSize();
                if (win->IsCurrentTabAbout()) {
                    HomePageRelayout(win);
                }
                HexViewUpdateScrollbars(win);
                // fully invalidate since layout depends on size
                // (replaces CS_HREDRAW | CS_VREDRAW which caused transparent flash)
                HwndInvalidate(hwnd);
                // paint immediately: newly exposed strips otherwise keep the
                // previous tab's last blit until WebView2 catches up
                if (IsBrowserDocController(win->ctrl)) {
                    FillCanvasThemeBackground(hwnd);
                }
            }
            return 0;

        case WM_GETOBJECT:
            // UI Automation root for screen readers (Narrator, NVDA, …).
            // Not exposed in the browser plugin. Document text is available for
            // fixed-page engines that implement GetTextForPage (PDF/XPS/DjVu).
            if (gPluginMode) {
                return DefWindowProc(hwnd, msg, wp, lp);
            }
            // Only the root object id requests our fragment root; other
            // accessibility ids fall through to the default handler.
            if ((long)lp != (long)UiaRootObjectId) {
                return DefWindowProc(hwnd, msg, wp, lp);
            }
            if (!win->CreateUIAProvider()) {
                return DefWindowProc(hwnd, msg, wp, lp);
            }
            // UiaReturnRawElementProvider AddRefs for the client; MainWindow holds
            // one ref for the window lifetime. Disconnect on window destroy.
            return UiaReturnRawElementProvider(hwnd, wp, lp, win->uiaProvider);

        default:
            if (win->AsFixed()) {
                HomePageHideSearch(win);
                return WndProcCanvasFixedPageUI(win, hwnd, msg, wp, lp);
            }

            if (IsBrowserDocController(win->ctrl)) {
                HomePageHideSearch(win);
                return WndProcCanvasChmUI(win, hwnd, msg, wp, lp);
            }

            if (win->IsCurrentTabAbout()) {
                return WndProcCanvasAbout(win, hwnd, msg, wp, lp);
            }

            HomePageHideSearch(win);
            if (win->CurrentTab() && win->CurrentTab()->IsHexTab()) {
                return WndProcCanvasHex(win, hwnd, msg, wp, lp);
            }
            return WndProcCanvasLoadError(win, hwnd, msg, wp, lp);
    }
}
