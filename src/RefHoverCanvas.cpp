/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Canvas integration for citation hover: keeps RefHover orchestration out of
// Canvas.cpp so the WM handler stays wiring-only.

#include "base/Base.h"
#include "base/GuessFileType.h"
#include "base/Win.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "DisplayMode.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "RefHover.h"
#include "RefHoverPopupCommon.h"

static Rect PageScreenRectToScreen(HWND hwndCanvas, DisplayModel* dm, int srcPage) {
    Rect pageScreenRect{};
    PageInfo* pi = (srcPage > 0) ? dm->GetPageInfo(srcPage) : nullptr;
    if (pi && !pi->pageOnScreen.IsEmpty()) {
        pageScreenRect = pi->pageOnScreen;
        Point topLeft = HwndClientToScreen(hwndCanvas, Point(pageScreenRect.x, pageScreenRect.y));
        pageScreenRect.x = topLeft.x;
        pageScreenRect.y = topLeft.y;
    }
    return pageScreenRect;
}

// schedules the popup for el, an internal link at canvas point (x, y)
bool RefHoverScheduleLink(RefHoverState* s, HWND hwndCanvas, DisplayModel* dm, int x, int y, IPageElement* el,
                          int delayMs) {
    if (!RefHoverIsInternalLink(el, dm)) {
        return false;
    }
    IPageDestination* dest = el->AsLink();
    // chaptered doc (EPUB): the page is known once the dest is resolved
    if (PageDestGetPageNo(dest) < 1) {
        dm->ResolveDest(dest);
    }
    int destPage = PageDestGetPageNo(dest);
    if (!dm->ValidPageNo(destPage)) {
        return false;
    }
    RectF destPt = PageDestGetDestPoint(dest);
    // a footnote's region is detected from its text, not the rest of the page
    float destZoom = dest->isNoteRef ? 0.f : dest->GetZoom();
    Point screenPt = HwndClientToScreen(hwndCanvas, Point(x, y));
    int srcPage = el->GetPageNo();
    RectF srcRect = el->GetRect();
    Rect pageScreenRect = PageScreenRectToScreen(hwndCanvas, dm, srcPage);
    RefHoverSchedule(s, hwndCanvas, delayMs, screenPt, destPage, destPt.x, destPt.y, destZoom, srcPage, srcRect,
                     pageScreenRect);
    s->pending.noteRef = dest->isNoteRef;
    s->pending.destRegion = EngineMupdfEpubLinkPreview(dm->GetEngine(), dest);
    s->pending.brokenPdfFootnote = dest->isBrokenPdfFootnote;
    return true;
}

// schedules the popup for the link or plain-text citation at canvas point (x, y)
bool RefHoverScheduleAt(RefHoverState* s, HWND hwndCanvas, DisplayModel* dm, int x, int y, IPageElement* el,
                        int srcPageNo, int delayMs) {
    if (RefHoverScheduleLink(s, hwndCanvas, dm, x, y, el, delayMs)) {
        return true;
    }
    if (srcPageNo <= 0) {
        return false;
    }
    PointF pagePtF = dm->CvtFromScreen({x, y}, srcPageNo);
    Point pagePt{(int)pagePtF.x, (int)pagePtF.y};
    int destPage = -1;
    float destX = -1.f, destY = -1.f;
    RectF citationSrcRect{};
    if (!RefHoverTryPlainText(s, dm->GetEngine(), srcPageNo, pagePt, destPage, destX, destY, citationSrcRect)) {
        return false;
    }
    Point screenPt = HwndClientToScreen(hwndCanvas, Point(x, y));
    Rect pageScreenRect = PageScreenRectToScreen(hwndCanvas, dm, srcPageNo);
    RefHoverSchedule(s, hwndCanvas, delayMs, screenPt, destPage, destX, destY, 0.f, srcPageNo, citationSrcRect,
                     pageScreenRect);
    return true;
}

// Show the popup for a click on an EPUB footnote link right away. False if
// there's nothing to show, so the click follows the link.
bool RefHoverShowNoteRef(RefHoverState*& s, HWND hwndCanvas, DocController* ctrl, ILinkHandler* linkHandler,
                         DisplayModel* dm, int x, int y, IPageElement* el) {
    if (!s) {
        s = RefHoverCreate(hwndCanvas);
    }
    if (!s) {
        return false;
    }
    s->ctrl = ctrl;
    s->linkHandler = linkHandler;
    if (!RefHoverScheduleLink(s, hwndCanvas, dm, x, y, el, 0)) {
        return false;
    }
    // tracking a cursor that isn't over the canvas would hide the popup at once
    if (HwndIsCursorOverWindow(hwndCanvas)) {
        TrackMouseLeave(hwndCanvas);
    }
    return true;
}

// Windows sends WM_MOUSEMOVE without the mouse moving (a window appearing under
// a resting cursor); such a move must not cancel or replace a popup
static bool IsRepeatedMove(HWND hwndCanvas, int x, int y) {
    static HWND lastHwnd = nullptr;
    static Point lastPt{-1, -1};
    bool same = hwndCanvas == lastHwnd && lastPt.x == x && lastPt.y == y;
    lastHwnd = hwndCanvas;
    lastPt = Point(x, y);
    return same;
}

void RefHoverOnCanvasMouseMove(RefHoverState*& s, HWND hwndCanvas, DocController* ctrl, ILinkHandler* linkHandler,
                               DisplayModel* dm, int x, int y, IPageElement* el, int srcPageNo, int hoverDelayMs,
                               bool annotationTakesHover) {
    // Record the move even when the annotation wins, so returning to the
    // previous link at the same pixel can open its preview again.
    bool repeated = IsRepeatedMove(hwndCanvas, x, y);
    if (annotationTakesHover) {
        RefHoverHide(s, hwndCanvas);
        return;
    }
    if (repeated) {
        return;
    }
    if (hoverDelayMs < 0) {
        // no hover popups, so a shown one is from a click on an EPUB footnote
        // link: it stays while the cursor is on that link or on the popup. One
        // not shown yet stays too: Windows sends a move without the mouse
        // moving when a window appears under the cursor
        if (!s || !HwndIsVisible(s->hwndPopup)) {
            return;
        }
        if (IsPopupLink(s, el)) {
            KillTimer(hwndCanvas, kRefHoverHideTimerID);
            return;
        }
        RefHoverScheduleHide(s, hwndCanvas, 0);
        return;
    }

    if (!s) {
        s = RefHoverCreate(hwndCanvas);
    }
    if (!s) {
        return;
    }
    s->ctrl = ctrl;
    s->linkHandler = linkHandler;

    if (RefHoverScheduleAt(s, hwndCanvas, dm, x, y, el, srcPageNo, hoverDelayMs)) {
        TrackMouseLeave(hwndCanvas);
    } else {
        RefHoverScheduleHide(s, hwndCanvas, hoverDelayMs);
    }
}

void RefHoverOnCanvasMouseLeave(RefHoverState* s, HWND hwndCanvas, int hoverDelayMs) {
    if (!s) {
        return;
    }
    // A leave during mouse-capture release can arrive before a clicked note is shown.
    if (hoverDelayMs < 0 && s->pending.noteRef && s->pending.destPage > 0 && !HwndIsVisible(s->hwndPopup)) {
        return;
    }
    RefHoverScheduleHide(s, hwndCanvas, hoverDelayMs);
}

void RefHoverOnCanvasLeftButtonDown(RefHoverState* s, HWND hwndCanvas) {
    RefHoverHide(s, hwndCanvas);
}

bool RefHoverOnCanvasTimer(RefHoverState* s, HWND hwndCanvas, DisplayModel* dm, UINT_PTR timerId) {
    if (timerId == kRefHoverTimerID) {
        int destPage = s ? s->pending.destPage : -1;
        if (!dm || !dm->ValidPageNo(destPage)) {
            KillTimer(hwndCanvas, kRefHoverTimerID);
            RefHoverHide(s, hwndCanvas);
            return true;
        }
        float pageZoom = dm->GetZoomReal(destPage);
        KillTimer(hwndCanvas, kRefHoverTimerID);
        RefHoverOnTimer(s, dm->GetEngine(), pageZoom);
        return true;
    }
    if (timerId == kRefHoverHideTimerID) {
        RefHoverOnHideTimer(s, hwndCanvas);
        return true;
    }
    return false;
}
