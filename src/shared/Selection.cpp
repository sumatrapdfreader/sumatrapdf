/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#if defined(SUMATRA_NG)
// ng: orig's Selection.cpp. The model (SelectionOnPage, the text and
// rectangular selection state machine, select-all, copy) is orig's; what was
// win32 is gpui here: Gfx -> gpui::PaintCtx, SetCapture / KillTimer ->
// DocCanvas, the clipboard -> gpui::ClipboardSetText. Copy-as-image and the
// UIA notification are not ported; see docs/port-progress.md.

#include "gui/GpuiBridge.h"
#else
#include "base/Base.h"
#endif
#include "base/Pixmap.h"
#if defined(SUMATRA_NG)

#else
#include <uiautomationcore.h>
#endif
#include "gui/Dpi.h"
#if defined(SUMATRA_NG) && OS_WIN
// the clipboard: gpui's is text only
#include "base/Win.h"
#endif
#if !defined(SUMATRA_NG)
#include "base/AutoWin.h"
#include "base/Win.h"

#endif
#include "gui/UIModels.h"
#if !defined(SUMATRA_NG)
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/Gfx.h"
#endif

#include "Settings.h"
#if defined(SUMATRA_NG)
#include "AppSettings.h"
#include "DisplayMode.h"
#endif
#include "DocController.h"
#include "EngineBase.h"
#if defined(SUMATRA_NG)
#include "base/GuessFileType.h"
#include "EngineAll.h"
#else
#include "AppSettings.h"
#endif
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "Notifications.h"
#include "SumatraConfig.h"
#if defined(SUMATRA_NG)
#include "Commands.h"
#include "Translations.h"
#endif
#include "SumatraPDF.h"
#if !defined(SUMATRA_NG)
#include "Canvas.h"
#endif
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SelectionToolbar.h"
#if defined(SUMATRA_NG)
#include "gui/AppShell.h"
#include "gui/DocCanvas.h"
#include "SelectTextKeyboard.h"
#else
#include "SelectTextKeyboard.h"
#include "Commands.h"
#include "Toolbar.h"
#include "Translations.h"
#include "uia/Provider.h"
#endif
#include "Selection.h"
#include "CanvasCommon.h"
#if defined(SUMATRA_NG)

#include "SumatraLog.h"
#endif

SelectionOnPage::SelectionOnPage(int pageNo, const RectF* const rect, const QuadF* const quad) {
    this->pageNo = pageNo;
    if (rect) {
        this->rect = *rect;
    } else {
        this->rect = RectF();
    }
    if (quad) {
        this->quad = *quad;
    }
}

bool SelectionOnPage::HasQuad() const {
    return !quad.IsEmpty();
}

Rect SelectionOnPage::GetRect(DisplayModel* dm) const {
    // if the page is not visible, we return an empty rectangle
    PageInfo* pageInfo = dm->GetPageInfo(pageNo);
    if (!pageInfo || pageInfo->visibleRatio <= 0.0) {
        return {};
    }

    return dm->CvtToScreen(pageNo, rect);
}

Vec<SelectionOnPage>* SelectionOnPage::FromRectangle(DisplayModel* dm, Rect rect) {
    Vec<SelectionOnPage>* sel = new Vec<SelectionOnPage>();

    for (int pageNo = dm->GetEngine()->PageCount(); pageNo >= 1; --pageNo) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        ReportIf(!(!pi || 0.0 == pi->visibleRatio || pi->isShown));
        if (!pi || !pi->isShown) {
            continue;
        }

        Rect intersect = rect.Intersect(pi->pageOnScreen);
        if (intersect.IsEmpty()) {
            continue;
        }

        /* selection intersects with a page <pageNo> on the screen */
        RectF isectD = dm->CvtFromScreen(intersect, pageNo);
        VecAppend(*sel, SelectionOnPage(pageNo, &isectD));
    }
    VecReverse(*sel);

    if (len(*sel) == 0) {
        delete sel;
        return nullptr;
    }
    return sel;
}

Vec<SelectionOnPage>* SelectionOnPage::FromTextSelect(Vec<TextSel>* textSel) {
    if (len(*textSel) == 0) {
        return nullptr;
    }
    auto* sel = new Vec<SelectionOnPage>();
    VecReserve(*sel, len(*textSel));
    for (const TextSel& part : *textSel) {
        RectF rect = ToRectF(part.rect);
        VecAppend(*sel, SelectionOnPage(part.pageNo, &rect, &part.quad));
    }
    return sel;
}

void DeleteOldSelectionInfo(MainWindow* win, bool alsoTextSel) {
    HideSelectionToolbar(win);
    ResetSelectionToolbarDismissed(win);
    win->showSelection = false;
    win->selectionMeasure = SizeF();
    win->selectionDragEdge = SelectionDragEdge::None;
    // the handles belong to the selection: a later keyboard or menu selection
    // must not show them
    win->touchSelHandles = false;
    win->touchSelDragging = TouchSelHandle::None;
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        return;
    }

    delete tab->selectionOnPage;
    tab->selectionOnPage = nullptr;
    if (alsoTextSel && tab->AsFixed()) {
        tab->AsFixed()->textSelection->Reset();
    }
}

// a chapter layout shifted dm's flat pageNo underneath tab->selectionOnPage;
// remap each entry via dm->RemapPageNo() instead of dropping the whole
// selection, and drop only the entries that no longer map to a page
void RemapSelOnRenumber(MainWindow* win, DisplayModel* dm) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || !tab->selectionOnPage || !dm) {
        return;
    }
    for (int i = len(*tab->selectionOnPage) - 1; i >= 0; i--) {
        SelectionOnPage& sel = (*tab->selectionOnPage)[i];
        int newPageNo = dm->RemapPageNo(sel.pageNo);
        if (newPageNo < 1) {
            VecRemoveAt(*tab->selectionOnPage, i);
            continue;
        }
        sel.pageNo = newPageNo;
    }
    if (len(*tab->selectionOnPage) == 0) {
        delete tab->selectionOnPage;
        tab->selectionOnPage = nullptr;
        win->showSelection = false;
    }
}

// Remap selection pages after a chapter layout. Drop selections whose pages disappeared.
void RemapTextSelection(DisplayModel* dm) {
    if (!dm || !dm->textSelection) {
        return;
    }
    TextSelection* ts = dm->textSelection;
    Vec<TextSel>& result = ts->result;
    for (TextSel& part : result) {
        int newPageNo = dm->RemapPageNo(part.pageNo);
        if (newPageNo < 1) {
            ts->Reset();
            return;
        }
        part.pageNo = newPageNo;
    }
    ts->startPage = dm->RemapPageNo(ts->startPage);
    ts->endPage = dm->RemapPageNo(ts->endPage);
    ts->wordStartPage = dm->RemapPageNo(ts->wordStartPage);
    ts->wordEndPage = dm->RemapPageNo(ts->wordEndPage);
    if (len(result) > 0 && (ts->startPage < 1 || ts->endPage < 1)) {
        ts->Reset();
    }
}

// Rectangular (Ctrl+drag) selection: move/resize after it exists.
bool IsRectangularSelection(MainWindow* win) {
    if (!win || !win->showSelection) {
        return false;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->selectionOnPage || len(*tab->selectionOnPage) == 0) {
        return false;
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm || !dm->textSelection) {
        return false;
    }
    // text selection has glyphs; rectangular (Ctrl+drag) does not
    return len(dm->textSelection->result) == 0;
}

// Select All's selectionRect starts here; a rectangle drawn on screen can't.
constexpr int kSelectAllOrigin = INT_MIN / 2;

// A rectangle the user drew (Ctrl+drag), not Select All's page-sized ones.
bool IsDrawnRectSelection(MainWindow* win) {
    return IsRectangularSelection(win) && win->selectionRect.x != kSelectAllOrigin;
}

static Rect SelectionBounds(DisplayModel* dm, Vec<SelectionOnPage>* selections) {
    Rect bounds;
    for (SelectionOnPage& sel : *selections) {
        Rect r = sel.GetRect(dm);
        if (r.IsEmpty()) {
            continue;
        }
        bounds = bounds.IsEmpty() ? r : bounds.Union(r);
    }
    return bounds;
}

Rect GetRectangularSelectionScreenRect(MainWindow* win) {
    Rect bounds;
    if (!IsRectangularSelection(win)) {
        return bounds;
    }
    return SelectionBounds(win->AsFixed(), win->CurrentTab()->selectionOnPage);
}

#if defined(SUMATRA_NG)
// Bounding box of the current selection.
// ng: orig returns screen coordinates (HwndClientToScreen on the canvas);
// gpui does not report a window's screen position, so these are canvas
// coordinates.
#else
// Bounding box of the current selection in screen pixels, so a helper can sit
// next to it (${selectionPosition} in SelectionHandlers, discussion #6015).
#endif
bool GetSelectionScreenRect(WindowTab* tab, Rect& out) {
    out = {};
    if (!tab || !tab->win || !tab->selectionOnPage) {
        return false;
    }
    MainWindow* win = tab->win;
    DisplayModel* dm = win->AsFixed();
    if (!dm || !win->showSelection) {
        return false;
    }
    Rect bounds = SelectionBounds(dm, tab->selectionOnPage);
    if (bounds.IsEmpty()) {
        return false;
    }
    return CanvasClientToScreen(win, bounds, out);
}

TempStr FormatSelectionPositionTemp(WindowTab* tab) {
    Rect r;
    if (!GetSelectionScreenRect(tab, r)) {
        // StrL("") is empty but not null: ReplaceTemp treats a null
        // replacement as failure and would wipe the whole pattern
        return StrL("");
    }
    return fmt("%d,%d,%d,%d", r.x, r.y, r.dx, r.dy);
}

static Rect NormalizeScreenRect(Rect r) {
    if (r.dx < 0) {
        r.x += r.dx;
        r.dx = -r.dx;
    }
    if (r.dy < 0) {
        r.y += r.dy;
        r.dy = -r.dy;
    }
    return r;
}

static void RepaintSelection(MainWindow* win) {
    win->RedrawCanvas();
}

static void StartSelectionCapture(MainWindow* win) {
    CanvasSetCapture(win, true);
    CanvasStartTimer(win, kSelectSmoothScrollTimerID, kSelectSmoothScrollDelayInMs);
    RepaintSelection(win);
}

static void StopSelectionCapture(MainWindow* win) {
    CanvasSetCapture(win, false);
    CanvasKillTimer(win, kSelectSmoothScrollTimerID);
}

// Apply edge/corner/move drag to an original normalized rect (screen coords).
static Rect ApplySelectionEdgeDrag(Rect orig, SelectionDragEdge edge, int dx, int dy) {
    int x = orig.x;
    int y = orig.y;
    int w = orig.dx;
    int h = orig.dy;

    if (edge == SelectionDragEdge::Move) {
        return {x + dx, y + dy, w, h};
    }

    if (edge == SelectionDragEdge::Left || edge == SelectionDragEdge::TopLeft ||
        edge == SelectionDragEdge::BottomLeft) {
        x = orig.x + dx;
        w = orig.dx - dx;
    }
    if (edge == SelectionDragEdge::Right || edge == SelectionDragEdge::TopRight ||
        edge == SelectionDragEdge::BottomRight) {
        w = orig.dx + dx;
    }
    if (edge == SelectionDragEdge::Top || edge == SelectionDragEdge::TopLeft || edge == SelectionDragEdge::TopRight) {
        y = orig.y + dy;
        h = orig.dy - dy;
    }
    if (edge == SelectionDragEdge::Bottom || edge == SelectionDragEdge::BottomLeft ||
        edge == SelectionDragEdge::BottomRight) {
        h = orig.dy + dy;
    }

    // minimum 1px (same idea as crop dialog)
    if (w < 1) {
        w = 1;
        if (edge == SelectionDragEdge::Left || edge == SelectionDragEdge::TopLeft ||
            edge == SelectionDragEdge::BottomLeft) {
            x = orig.x + orig.dx - 1;
        } else {
            x = orig.x;
        }
    }
    if (h < 1) {
        h = 1;
        if (edge == SelectionDragEdge::Top || edge == SelectionDragEdge::TopLeft ||
            edge == SelectionDragEdge::TopRight) {
            y = orig.y + orig.dy - 1;
        } else {
            y = orig.y;
        }
    }
    return {x, y, w, h};
}

SelectionDragEdge HitTestRectangularSelection(MainWindow* win, int mx, int my) {
    if (!IsRectangularSelection(win)) {
        return SelectionDragEdge::None;
    }
    Rect r = GetRectangularSelectionScreenRect(win);
    if (r.IsEmpty()) {
        return SelectionDragEdge::None;
    }
    int t = DpiScale(6);
    int left = r.x;
    int right = r.x + r.dx;
    int top = r.y;
    int bottom = r.y + r.dy;

    bool onLeft = (mx >= left - t && mx <= left + t);
    bool onRight = (mx >= right - t && mx <= right + t);
    bool onTop = (my >= top - t && my <= top + t);
    bool onBottom = (my >= bottom - t && my <= bottom + t);
    bool inVertRange = (my >= top - t && my <= bottom + t);
    bool inHorzRange = (mx >= left - t && mx <= right + t);

    if (onLeft && onTop) {
        return SelectionDragEdge::TopLeft;
    }
    if (onRight && onTop) {
        return SelectionDragEdge::TopRight;
    }
    if (onLeft && onBottom) {
        return SelectionDragEdge::BottomLeft;
    }
    if (onRight && onBottom) {
        return SelectionDragEdge::BottomRight;
    }
    if (onLeft && inVertRange) {
        return SelectionDragEdge::Left;
    }
    if (onRight && inVertRange) {
        return SelectionDragEdge::Right;
    }
    if (onTop && inHorzRange) {
        return SelectionDragEdge::Top;
    }
    if (onBottom && inHorzRange) {
        return SelectionDragEdge::Bottom;
    }
    if (mx > left + t && mx < right - t && my > top + t && my < bottom - t) {
        return SelectionDragEdge::Move;
    }
    return SelectionDragEdge::None;
}

#if defined(SUMATRA_NG)
using SelectionCursorId = int;
static const SelectionCursorId kSelectionCursors[] = {
    (int)gp::CursorKind::Arrow,
    (int)gp::CursorKind::ColResize,
    (int)gp::CursorKind::ColResize,
    (int)gp::CursorKind::RowResize,
    (int)gp::CursorKind::RowResize,
    (int)gp::CursorKind::ResizeUpLeftDownRight,
    (int)gp::CursorKind::ResizeUpRightDownLeft,
    (int)gp::CursorKind::ResizeUpRightDownLeft,
    (int)gp::CursorKind::ResizeUpLeftDownRight,
    (int)gp::CursorKind::ClosedHand,
};
#else
using SelectionCursorId = LPWSTR;
static const SelectionCursorId kSelectionCursors[] = {
    IDC_ARROW,    IDC_SIZEWE,   IDC_SIZEWE,   IDC_SIZENS,   IDC_SIZENS,
    IDC_SIZENWSE, IDC_SIZENESW, IDC_SIZENESW, IDC_SIZENWSE, IDC_SIZEALL,
};
#endif
static_assert(dimof(kSelectionCursors) == (int)SelectionDragEdge::Move + 1);

SelectionCursorId CursorIdForSelectionEdge(SelectionDragEdge edge) {
    int idx = (int)edge;
    if (idx < 0 || idx >= dimof(kSelectionCursors)) {
        idx = (int)SelectionDragEdge::None;
    }
    return kSelectionCursors[idx];
}

bool StartRectangularSelectionEdit(MainWindow* win, int x, int y, SelectionDragEdge edge) {
    if (!win || edge == SelectionDragEdge::None || !IsRectangularSelection(win)) {
        return false;
    }
    Rect bounds = GetRectangularSelectionScreenRect(win);
    if (bounds.IsEmpty()) {
        return false;
    }
    win->selectionDragEdge = edge;
    win->selectionEditOrig = NormalizeScreenRect(bounds);
    win->selectionRect = win->selectionEditOrig;
    win->dragStart = Point(x, y);
    win->dragStartPending = true;
    win->showSelection = true;
    win->selectingByWord = false;
    win->mouseAction = MouseAction::Selecting;
    win->linkOnLastButtonDown = nullptr;
    win->textDragPending = false;
    win->imageDragPending = false;
    StartSelectionCapture(win);
    return true;
}

void UpdateRectangularSelectionEdit(MainWindow* win, int x, int y) {
    if (!win || win->selectionDragEdge == SelectionDragEdge::None) {
        return;
    }
    int dx = x - win->dragStart.x;
    int dy = y - win->dragStart.y;
    auto edge = win->selectionDragEdge;
    Rect orig = win->selectionEditOrig;
    bool left = edge == SelectionDragEdge::TopLeft || edge == SelectionDragEdge::BottomLeft;
    bool right = edge == SelectionDragEdge::TopRight || edge == SelectionDragEdge::BottomRight;
    left = left || edge == SelectionDragEdge::Left;
    right = right || edge == SelectionDragEdge::Right;
    bool top =
        edge == SelectionDragEdge::TopLeft || edge == SelectionDragEdge::TopRight || edge == SelectionDragEdge::Top;
    bool bottom = edge == SelectionDragEdge::BottomLeft || edge == SelectionDragEdge::BottomRight ||
                  edge == SelectionDragEdge::Bottom;
    Rect resized = ApplySelectionEdgeDrag(orig, edge, dx, dy);
    if (win->lockSelectionRatio && edge != SelectionDragEdge::Move && !orig.IsEmpty()) {
        double scaleX = resized.dx / (double)orig.dx;
        double scaleY = resized.dy / (double)orig.dy;
        double scale = fabs(scaleX - 1) > fabs(scaleY - 1) ? scaleX : scaleY;
        scale = std::max(scale, 1.0 / std::min(orig.dx, orig.dy));
        int width = (int)lround(orig.dx * scale);
        int height = (int)lround(orig.dy * scale);
        int x0 = left ? orig.x + orig.dx - width : right ? orig.x : orig.x + (orig.dx - width) / 2;
        int y0 = top ? orig.y + orig.dy - height : bottom ? orig.y : orig.y + (orig.dy - height) / 2;
        resized = {x0, y0, width, height};
    }
    win->selectionRect = resized;
    win->selectionMeasure = win->AsFixed() ? win->AsFixed()->CvtFromScreen(win->selectionRect).Size() : SizeF();
}

#if defined(SUMATRA_NG)
void PaintTransparentRectangles(gp::PaintCtx* ctx, Rect screenRc, Vec<Rect>& rects, Color selectionColor, u8 alpha,
                                int pad, bool drawBorder) {
#else
void PaintTransparentRectangles(Gfx* gfx, Rect screenRc, Vec<Rect>& rects, Color selectionColor, u8 alpha, int pad,
                                bool drawBorder) {
#endif
    Vec<Rect> paintedRects;
    // A bordered selection is the 3.6.1 look: font-height boxes as-is and a
    // 1px outline. Find highlights stay borderless and pad the box.
    int clipPad = drawBorder ? 1 : pad;
    screenRc.Inflate(clipPad, clipPad);
    for (int i = 0; i < len(rects); i++) {
        Rect rc = rects[i];
        // a page off screen has an empty rect. Padded, it became a tiny square
        // at the canvas corner that passed the intersection below, one per
        // page (from the SumatraPDF+ fork)
        if (rc.IsEmpty()) {
            continue;
        }
        if (!drawBorder && pad > 0) {
            rc.Inflate(pad, pad);
        }
        rc = rc.Intersect(screenRc);
        if (!rc.IsEmpty()) {
            VecAppend(paintedRects, rc);
        }
    }
    int outlineWidth = drawBorder ? 1 : 0;
#if defined(SUMATRA_NG)
    CanvasFillRects(ctx, paintedRects.els, len(paintedRects), selectionColor, alpha, outlineWidth);
#else
    gfx->FillRects(paintedRects.els, len(paintedRects), selectionColor, alpha, outlineWidth);
#endif
}

static Rect QuadScreenBounds(const Point* pts) {
    int x0 = pts[0].x, y0 = pts[0].y, x1 = x0, y1 = y0;
    for (int i = 1; i < 4; i++) {
        x0 = std::min(x0, pts[i].x);
        y0 = std::min(y0, pts[i].y);
        x1 = std::max(x1, pts[i].x);
        y1 = std::max(y1, pts[i].y);
    }
    return Rect::FromXY(x0, y0, x1, y1);
}

#if defined(SUMATRA_NG)
static void PaintTransparentQuads(gp::PaintCtx* ctx, Rect screenRc, Vec<Point>& pts, Color selectionColor, u8 alpha,
#else
static void PaintTransparentQuads(Gfx* gfx, Rect screenRc, Vec<Point>& pts, Color selectionColor, u8 alpha,
#endif
                                  bool drawBorder) {
    int nQuads = len(pts) / 4;
    if (nQuads <= 0) {
        return;
    }
    screenRc.Inflate(1, 1);
    Vec<Point> painted;
    for (int i = 0; i < nQuads; i++) {
        Point* q = pts.els + i * 4;
        if (QuadScreenBounds(q).Intersect(screenRc).IsEmpty()) {
            continue;
        }
        for (int k = 0; k < 4; k++) {
            VecAppend(painted, q[k]);
        }
    }
    int outlineWidth = drawBorder ? 1 : 0;
#if defined(SUMATRA_NG)
    CanvasFillQuads(ctx, painted.els, len(painted) / 4, selectionColor, alpha, outlineWidth);
#else
    gfx->FillQuads(painted.els, len(painted) / 4, selectionColor, alpha, outlineWidth);
#endif
}

// Touch selection handles: a dot under each end of the selection, big enough
// to grab with a fingertip. kTouchSelHandleDip is the dot's diameter; the
// touchable area around it is padded so a slightly-off tap still lands.
constexpr int kTouchSelHandleDip = 14;
constexpr int kTouchSelHandleHitPadDip = 10;
// How far from the word a long press may land and still count as meaning it.
constexpr int kTouchLongPressMaxDistDip = 40;

bool GetTouchSelHandleRects(MainWindow* win, Rect& startOut, Rect& endOut) {
    DisplayModel* dm = win->AsFixed();
    WindowTab* tab = win->CurrentTab();
    if (!dm || !tab || !tab->selectionOnPage) {
        return false;
    }
    Vec<SelectionOnPage>& sel = *tab->selectionOnPage;
    int n = len(sel);
    if (n == 0) {
        return false;
    }
    // the selection runs first rect -> last rect, so the handles belong under
    // the bottom-left of the first and the bottom-right of the last
    Rect first = sel[0].GetRect(dm);
    Rect last = sel[n - 1].GetRect(dm);
    int dxy = DpiScale(kTouchSelHandleDip);
    int r = dxy / 2;
    startOut = Rect(first.x - r, first.y + first.dy, dxy, dxy);
    endOut = Rect(last.x + last.dx - r, last.y + last.dy, dxy, dxy);
    return true;
}

TouchSelHandle HitTestTouchSelHandle(MainWindow* win, int x, int y) {
    if (!win->touchSelHandles) {
        return TouchSelHandle::None;
    }
    Rect start, end;
    if (!GetTouchSelHandleRects(win, start, end)) {
        return TouchSelHandle::None;
    }
    int pad = DpiScale(kTouchSelHandleHitPadDip);
    start.Inflate(pad, pad);
    end.Inflate(pad, pad);
    Point pt(x, y);
    // the end handle wins a tie: it's the one a reader adjusts most
    if (end.Contains(pt)) {
        return TouchSelHandle::End;
    }
    if (start.Contains(pt)) {
        return TouchSelHandle::Start;
    }
    return TouchSelHandle::None;
}

void HideTouchSelHandles(MainWindow* win) {
    if (!win->touchSelHandles) {
        return;
    }
    win->touchSelHandles = false;
    win->touchSelDragging = TouchSelHandle::None;
    win->RedrawCanvas();
}

// A long press over a word selects it and puts a drag handle under each end.
// Returns true when it selected something near (x, y), in canvas coordinates.
bool TouchSelectWordAt(MainWindow* win, int x, int y) {
    DisplayModel* dm = win->AsFixed();
    Point pt(x, y);
    int pageNo = dm->GetPageNoByPoint(pt);
    logf("touch: long press overText=%d pageNo=%d\n", (int)dm->IsOverText(pt), pageNo);
    if (!win->ctrl->ValidPageNo(pageNo)) {
        return false;
    }
    PointF ptf = dm->CvtFromScreen(pt, pageNo);
    dm->textSelection->SelectWordAt(pageNo, ptf.x, ptf.y);

    DeleteOldSelectionInfo(win, false);
    WindowTab* tab = win->CurrentTab();
    tab->selectionOnPage = SelectionOnPage::FromTextSelect(&dm->textSelection->result);
    int nRects = tab->selectionOnPage ? len(*tab->selectionOnPage) : 0;
    logf("touch: long press selected %d rect(s)\n", nRects);
    if (nRects == 0) {
        return false;
    }
    // SelectWordAt() snaps to the nearest glyph, which is what a fingertip
    // needs -- it is far bigger than a letter and IsOverText() rejects most
    // presses that plainly meant a word. The nearest word can be anywhere on
    // the page though, so it only counts if the press landed near it.
    Rect wordRc = (*tab->selectionOnPage)[0].GetRect(dm);
    for (SelectionOnPage& s : *tab->selectionOnPage) {
        wordRc = wordRc.Union(s.GetRect(dm));
    }
    int maxDist = DpiScale(kTouchLongPressMaxDistDip);
    Rect nearRc = wordRc;
    nearRc.Inflate(maxDist, maxDist);
    if (!nearRc.Contains(pt)) {
        logf("touch: nearest word at %d,%d %dx%d is too far from %d,%d, ignoring\n", wordRc.x, wordRc.y, wordRc.dx,
             wordRc.dy, x, y);
        DeleteOldSelectionInfo(win, true);
        return false;
    }
    win->showSelection = true;
    win->touchSelHandles = true;
    win->touchSelDragging = TouchSelHandle::None;
    ScheduleRepaint(win, 0);
    return true;
}

// Dragging a touch selection handle: the other end stays put and the selection
// is extended from it to wherever the finger is now.
void DragTouchSelHandle(MainWindow* win, int x, int y) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSelection) {
        return;
    }
    // aim at the text the handle belongs to, not at the fingertip below it
    int handleDy = DpiScale(8);
    Point pt(x, y - handleDy);
    int pageNo = dm->GetPageNoByPoint(pt);
    if (!win->ctrl->ValidPageNo(pageNo)) {
        logf("touch: DragTouchSelHandle at %d,%d: no page there\n", x, y);
        return;
    }
    int fromPage, fromGlyph, toPage, toGlyph;
    dm->textSelection->GetGlyphRange(&fromPage, &fromGlyph, &toPage, &toGlyph);
    // anchor on the end that isn't moving
    if (win->touchSelDragging == TouchSelHandle::Start) {
        dm->textSelection->StartAt(toPage, toGlyph);
    } else {
        dm->textSelection->StartAt(fromPage, fromGlyph);
    }
    PointF ptf = dm->CvtFromScreen(pt, pageNo);
    dm->textSelection->SelectUpTo(pageNo, ptf.x, ptf.y);

    // the selection is rebuilt under the handles: they and the drag stay
    TouchSelHandle dragging = win->touchSelDragging;
    DeleteOldSelectionInfo(win, false);
    win->touchSelHandles = true;
    win->touchSelDragging = dragging;
    WindowTab* tab = win->CurrentTab();
    tab->selectionOnPage = SelectionOnPage::FromTextSelect(&dm->textSelection->result);
    win->showSelection = tab->selectionOnPage != nullptr;
    ScheduleRepaint(win, 0);
}

#if defined(SUMATRA_NG)
static void PaintTouchSelHandles(MainWindow* win, gp::PaintCtx* ctx) {
#else
static void PaintTouchSelHandles(MainWindow* win, Gfx* gfx) {
#endif
    Rect start, end;
    if (!win->touchSelHandles || !GetTouchSelHandleRects(win, start, end)) {
        return;
    }
    ParsedColor* parsedCol = GetPrefsColor(gSettings->fixedPageUI.selectionColor);
    Color col = parsedCol->col;
#if defined(SUMATRA_NG)
    CanvasDrawEllipse(ctx, start, col, 0);
    CanvasDrawEllipse(ctx, end, col, 0);
#else
    gfx->FillEllipse(start, col);
    gfx->FillEllipse(end, col);
#endif
}

#if defined(SUMATRA_NG)
void PaintSelection(MainWindow* win, gp::PaintCtx* ctx) {
#else
void PaintSelection(MainWindow* win, Gfx* gfx) {
#endif
    ReportIf(!win->AsFixed());

    Vec<Rect> rects;
    Vec<Point> quadPts;

    if (win->mouseAction == MouseAction::Selecting) {
        // during rectangle selection
        Rect selRect = win->selectionRect;
        if (selRect.dx < 0) {
            selRect.x += selRect.dx;
            selRect.dx *= -1;
        }
        if (selRect.dy < 0) {
            selRect.y += selRect.dy;
            selRect.dy *= -1;
        }

        VecAppend(rects, selRect);
    } else {
        // during text selection or after selection is done
        if (MouseAction::SelectingText == win->mouseAction) {
            // double/triple-click set the glyph range immediately; only extend
            // on repaint when the pointer has actually moved (issue #5712).
            int endX = win->selectionRect.x + win->selectionRect.dx;
            int endY = win->selectionRect.y + win->selectionRect.dy;
            bool dragged = IsDragDistance(win->selectionRect.x, endX, win->selectionRect.y, endY);
            UpdateTextSelection(win, dragged);
            if (!win->CurrentTab()->selectionOnPage) {
                // prevent the selection from disappearing while the
                // user is still at it (OnSelectionStop removes it
                // if it is still empty at the end)
                win->CurrentTab()->selectionOnPage = new Vec<SelectionOnPage>();
                win->showSelection = true;
            }
        }

        ReportDebugIf(!win->CurrentTab()->selectionOnPage);
        if (!win->CurrentTab()->selectionOnPage) {
            return;
        }

        for (SelectionOnPage& sel : *win->CurrentTab()->selectionOnPage) {
            if (sel.HasQuad()) {
                DisplayModel* dm = win->AsFixed();
                Point pts[4] = {
                    dm->CvtToScreen(sel.pageNo, sel.quad.ul),
                    dm->CvtToScreen(sel.pageNo, sel.quad.ur),
                    dm->CvtToScreen(sel.pageNo, sel.quad.lr),
                    dm->CvtToScreen(sel.pageNo, sel.quad.ll),
                };
                for (int k = 0; k < 4; k++) {
                    VecAppend(quadPts, pts[k]);
                }
            } else {
                VecAppend(rects, sel.GetRect(win->AsFixed()));
            }
        }
    }

    ParsedColor* parsedCol = GetPrefsColor(gSettings->fixedPageUI.selectionColor);
    // honor the alpha channel of SelectionColor (#aarrggbb): a smaller alpha makes
    // the overlay more transparent so the selected text stays crisp (issue #3209).
    // Fall back to the historical default when no alpha is given (e.g. #rrggbb).
    u8 alpha = GetAlpha(parsedCol->col);
    if (alpha == 0) {
        alpha = kSelectionDefaultAlpha;
    }
#if defined(SUMATRA_NG)
    Rect canvas(Point(), win->AsFixed()->GetViewPort().Size());
#endif
    if (len(quadPts) > 0) {
#if defined(SUMATRA_NG)
        PaintTransparentQuads(ctx, canvas, quadPts, parsedCol->col, alpha, /*drawBorder*/ true);
#else
        PaintTransparentQuads(gfx, win->canvasRc, quadPts, parsedCol->col, alpha, /*drawBorder*/ true);
#endif
    }
    if (len(rects) > 0) {
#if defined(SUMATRA_NG)
        PaintTransparentRectangles(ctx, canvas, rects, parsedCol->col, alpha, 1, /*drawBorder*/ true);
#else
        PaintTransparentRectangles(gfx, win->canvasRc, rects, parsedCol->col, alpha, 1, /*drawBorder*/ true);
#endif
    }
#if defined(SUMATRA_NG)
    PaintTouchSelHandles(win, ctx);
#else
    PaintTouchSelHandles(win, gfx);
#endif
}

void UpdateTextSelection(MainWindow* win, bool select) {
    if (!win->AsFixed()) {
        return;
    }

    DisplayModel* dm = win->AsFixed();
    if (select) {
        int pageNo = dm->GetPageNoByPoint(win->selectionRect.BR());
        if (win->ctrl->ValidPageNo(pageNo)) {
            PointF pt = dm->CvtFromScreen(win->selectionRect.BR(), pageNo);
            if (win->selectingByWord) {
                // double-click-drag: extend a whole word at a time (issue #4761)
                dm->textSelection->SelectWordsUpTo(pageNo, pt.x, pt.y);
            } else {
                dm->textSelection->SelectUpTo(pageNo, pt.x, pt.y);
            }
        }
    }

    DeleteOldSelectionInfo(win);
    win->CurrentTab()->selectionOnPage = SelectionOnPage::FromTextSelect(&dm->textSelection->result);
    win->showSelection = win->CurrentTab()->selectionOnPage != nullptr;
#if !defined(SUMATRA_NG)

    if (win->uiaProvider) {
        win->uiaProvider->OnSelectionChanged();
    }
#endif
}

// isTextSelectionOut is set to true if this is text-only selection (as opposed to
// rectangular selection)
TempStr GetSelectedTextTemp(WindowTab* tab, Str lineSep, bool& isTextOnlySelectionOut) {
    if (!tab || !tab->selectionOnPage) {
        return {};
    }
    if (len(*tab->selectionOnPage) == 0) {
        return {};
    }
    DisplayModel* dm = tab->AsFixed();
    ReportIf(!dm);
    if (!dm) {
        return {};
    }
    if (!dm->GetEngine()->CanSelectPageText()) {
        return {};
    }

    isTextOnlySelectionOut = len(dm->textSelection->result) > 0;
    if (isTextOnlySelectionOut) {
        return dm->textSelection->ExtractTextTemp(lineSep);
    }
    StrVec selections;
    for (SelectionOnPage& sel : *tab->selectionOnPage) {
        // selection may reference pages that no longer exist after a reload
        if (!dm->ValidPageNo(sel.pageNo)) {
            continue;
        }
        Str text = dm->GetTextInRegion(sel.pageNo, sel.rect);
        if (text) {
            selections.Append(text);
            str::Free(text);
        }
    }
    if (len(selections) == 0) {
        return {};
    }
    return JoinTemp(&selections, lineSep);
}

#if defined(SUMATRA_NG)
// orig's RenderSelectionsAsRenderedBitmap: each selection rectangle rendered
// out of the engine and stacked vertically into one image (Google Lens).
// ng: orig round-trips every piece through a RenderedBitmap / DIB; here the
// engine's Pixmap is normalized to 32bpp and used directly.
#endif
Pixmap* RenderSelectionsAsPixmap(DisplayModel* dm, const Vec<SelectionOnPage>& selections) {
    if (!dm || len(selections) == 0) {
        return nullptr;
    }

    constexpr i64 kMaxPixels = 24 * 1000 * 1000;
    Vec<Pixmap*> pixmaps;
    i64 totalHeight = 0;
    int maxWidth = 0;
    bool tooBig = false;

    for (const SelectionOnPage& selection : selections) {
        if (!dm->ValidPageNo(selection.pageNo)) {
            continue;
        }
        float zoom = dm->GetZoomReal(selection.pageNo);
        RectF rect = selection.rect;
        RenderPageArgs args(selection.pageNo, zoom, dm->PageRotation(selection.pageNo), &rect, RenderTarget::Export);
        Pixmap* pixmap = PixmapToBgra(dm->GetEngine()->RenderPage(args));
        if (!pixmap) {
            continue;
        }
        i64 pixels = (i64)pixmap->width * pixmap->height;
        int nextMaxW = std::max(maxWidth, pixmap->width);
        i64 nextTotalH = totalHeight + pixmap->height;
        if (pixels <= 0 || pixels > kMaxPixels || nextTotalH > INT_MAX || (i64)nextMaxW * nextTotalH > kMaxPixels) {
            FreePixmap(pixmap);
            tooBig = true;
            break;
        }
        VecAppend(pixmaps, pixmap);
        totalHeight = nextTotalH;
        maxWidth = nextMaxW;
    }

    if (tooBig || len(pixmaps) == 0 || totalHeight > INT_MAX) {
        for (Pixmap* p : pixmaps) {
            FreePixmap(p);
        }
        return nullptr;
    }
    if (len(pixmaps) == 1) {
        return pixmaps[0];
    }

    Pixmap* combined = AllocPixmapDIB(maxWidth, (int)totalHeight);
    if (!combined) {
        for (Pixmap* p : pixmaps) {
            FreePixmap(p);
        }
        return nullptr;
    }
    for (int y = 0; y < combined->height; y++) {
        u8* row = combined->data + ((size_t)y * combined->stride);
        memset(row, 0xff, (size_t)combined->width * 4);
    }

    int y = 0;
    for (Pixmap* pixmap : pixmaps) {
        for (int row = 0; row < pixmap->height; row++) {
            memcpy(combined->data + ((size_t)(y + row) * combined->stride),
                   pixmap->data + ((size_t)row * pixmap->stride), (size_t)pixmap->width * 4);
        }
        y += pixmap->height;
        FreePixmap(pixmap);
    }
    return combined;
}

#if !defined(SUMATRA_NG)
RenderedBitmap* RenderSelectionsAsRenderedBitmap(DisplayModel* dm, const Vec<SelectionOnPage>& selections) {
    return RenderedBitmapFromPixmap(RenderSelectionsAsPixmap(dm, selections));
}
#endif

#if OS_WIN
static bool CopySelectionImageToOpenClipboard(WindowTab* tab, bool appendOnly) {
    DisplayModel* dm = tab->AsFixed();
    if (!dm || !tab->selectionOnPage || len(*tab->selectionOnPage) == 0) {
        return false;
    }
    SelectionOnPage* selOnPage = &(*tab->selectionOnPage)[0];
    if (!dm->ValidPageNo(selOnPage->pageNo)) {
        return false;
    }
    float zoom = dm->GetZoomReal(selOnPage->pageNo);
    int rotation = dm->PageRotation(selOnPage->pageNo);
    RenderPageArgs args(selOnPage->pageNo, zoom, rotation, &selOnPage->rect, RenderTarget::Export);
    Pixmap* bmp = dm->GetEngine()->RenderPage(args);
    if (!bmp) {
        logf("CopySelectionImageToOpenClipboard: RenderPage(page %d) failed\n", selOnPage->pageNo);
        return false;
    }
    // EngineImages (image files, cbz/cbr) renders sub-rects through GDI+ and
    // returns a malloc-backed Pixmap with no DIB section, so bmp->hbmp is null.
    // RenderedBitmapFromPixmap() makes one when needed (and consumes bmp).
    RenderedBitmap* rbmp = RenderedBitmapFromPixmap(bmp);
    if (!rbmp) {
        logf("CopySelectionImageToOpenClipboard: RenderedBitmapFromPixmap() failed\n");
        return false;
    }
    bool ok = CopyImageToClipboard(rbmp->GetBitmap(), appendOnly);
    if (!ok) {
        logf("CopySelectionImageToOpenClipboard: CopyImageToClipboard() failed\n");
    }
    delete rbmp;
    return ok;
}
#endif

#if !defined(SUMATRA_NG)
void CopySelectionAsImageToClipboard(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !HasPermission(Perm::CopySelection)) {
        return;
    }
    if (!OpenClipboardForUpdate()) {
        return;
    }
    AutoCall closeClipboard(CloseClipboardAfterUpdate);
    CopySelectionImageToOpenClipboard(tab, false);
}
#endif

// the selection's text and, unless it is a text selection, an image of its
// first rectangle. Off Windows, gpui's clipboard is text only.
void CopySelectionToClipboard(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->selectionOnPage) {
        return;
    }
#if !defined(SUMATRA_NG)
    ReportIf(len(*tab->selectionOnPage) == 0 && win->mouseAction != MouseAction::SelectingText);
#endif

#if OS_WIN
    if (!OpenClipboardForUpdate()) {
        return;
    }
    AutoCall closeClipboard(CloseClipboardAfterUpdate);
#endif

    DisplayModel* dm = win->AsFixed();
    TempStr selText;
    bool isTextOnlySelectionOut = false;
    if (!gDisableDocumentRestrictions && (dm && !dm->GetEngine()->allowsCopyingText)) {
#if defined(SUMATRA_NG)
        ShowTemporaryNotification(win, Tr("Copying text was denied (copying as image only)"), kNotifDefaultTimeOut);
#else
        NotificationCreateArgs args;
        args.hwndParent = win->hwndCanvas;
        args.msg = Tr("Copying text was denied (copying as image only)");
        ShowNotification(args);
#endif
    } else {
        selText = GetSelectedTextTemp(tab, StrL("\r\n"), isTextOnlySelectionOut);
    }

#if OS_WIN
    if (len(selText) > 0) {
        AppendTextToClipboard(selText);
    }
    if (isTextOnlySelectionOut) {
        // don't also copy the first line of a text selection as an image
        return;
    }
    CopySelectionImageToOpenClipboard(tab, true);
#else
    logf("CopySelectionToClipboard: %d bytes, text-only selection: %d\n", len(selText), isTextOnlySelectionOut ? 1 : 0);
    if (len(selText) > 0) {
        CanvasSetClipboardText(win, selText);
    }
#endif
}

void OnSelectAll(MainWindow* win, bool textOnly) {
    if (!HasPermission(Perm::CopySelection)) {
#if !defined(SUMATRA_NG)
        return;
    }

    if ((win->findEdit && win->findEdit->IsFocused()) || (win->pageEdit && win->pageEdit->IsFocused()) ||
        (win->chapterEdit && win->chapterEdit->IsFocused())) {
        EditSelectAll(GetFocus());
#endif
        return;
    }

    if (win->AsBrowser()) {
        win->AsBrowser()->SelectAll();
        return;
    }
    if (!win->AsFixed()) {
        return;
    }

    DisplayModel* dm = win->AsFixed();
    if (textOnly) {
        int pageCount = win->ctrl->PageCount();
        int firstPage = 1;
        while (firstPage <= pageCount && !dm->PageShown(firstPage)) {
            firstPage++;
        }
        if (firstPage > pageCount) {
            return;
        }
        int lastPage = pageCount;
        while (lastPage >= firstPage && !dm->PageShown(lastPage)) {
            lastPage--;
        }
        dm->textSelection->StartAt(firstPage, 0);
        dm->textSelection->SelectUpTo(lastPage, -1);
        win->selectionRect = Rect::FromXY(INT_MIN / 2, INT_MIN / 2, INT_MAX, INT_MAX);
        UpdateTextSelection(win);
    } else {
        DeleteOldSelectionInfo(win, true);
        win->selectionRect = Rect::FromXY(kSelectAllOrigin, kSelectAllOrigin, INT_MAX, INT_MAX);
        win->CurrentTab()->selectionOnPage = SelectionOnPage::FromRectangle(dm, win->selectionRect);
    }

    win->showSelection = win->CurrentTab()->selectionOnPage != nullptr;
#if defined(SUMATRA_NG)
    ShowSelectionToolbar(win, SelToolbarShow::Settled);
#endif
    RepaintSelection(win);
}

// like Select All, but only the text of the current page
void OnSelectCurrentPage(MainWindow* win) {
    if (!HasPermission(Perm::CopySelection)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    int pageNo = dm->CurrentPageNo();
    if (!win->ctrl->ValidPageNo(pageNo)) {
        return;
    }
    dm->textSelection->StartAt(pageNo, 0);
    dm->textSelection->SelectUpTo(pageNo, -1);
    win->selectionRect = Rect::FromXY(INT_MIN / 2, INT_MIN / 2, INT_MAX, INT_MAX);
    UpdateTextSelection(win, false);
    RepaintSelection(win);
}

#define kSelectAutoscrollAreaWidth DpiScale(15)
#define kSelectAutoscrollStepLength DpiScale(10)

bool NeedsSelectionEdgeAutoscroll(MainWindow* win, int x, int y) {
    return x < kSelectAutoscrollAreaWidth || x > win->canvasRc.dx - kSelectAutoscrollAreaWidth ||
           y < kSelectAutoscrollAreaWidth || y > win->canvasRc.dy - kSelectAutoscrollAreaWidth;
}

// Horizontal auto-scroll while selecting text exists to reveal text the
// selection has reached. Once the selected text's leading edge is on screen
// there is nothing left to reveal, and scrolling on just pans the page out from
// under the user: at high zoom the cursor sits in the right margin long before
// the line ends, so the view runs away while the selection stays put (#5497).
// Vertical auto-scroll is untouched - there the next line really is off screen.
// Returns how much of `dx` is still needed, 0 once the selection is visible.
static int LimitTextSelectionAutoscrollDx(MainWindow* win, int dx) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSelection) {
        return dx;
    }
    Vec<TextSel>* sel = &dm->textSelection->result;
    if (len(*sel) == 0) {
        return dx;
    }
    int selLeft = INT_MAX;
    int selRight = INT_MIN;
    for (int i = 0; i < len(*sel); i++) {
        int pageNo = (*sel)[i].pageNo;
        if (!dm->PageVisible(pageNo)) {
            continue;
        }
        Rect rc = dm->CvtToScreen(pageNo, ToRectF((*sel)[i].rect));
        selLeft = std::min(selLeft, rc.x);
        selRight = std::max(selRight, rc.x + rc.dx);
    }
    if (selLeft > selRight) {
        return dx; // nothing selected on a visible page
    }
    int margin = kSelectAutoscrollAreaWidth;
    if (dx > 0) {
        int needed = selRight - (win->canvasRc.dx - margin);
        return limitValue(needed, 0, dx);
    }
    int needed = selLeft - margin;
    return limitValue(needed, dx, 0);
}

void OnSelectionEdgeAutoscroll(MainWindow* win, int x, int y) {
    int dx = 0, dy = 0;

    if (x < kSelectAutoscrollAreaWidth) {
        dx = -kSelectAutoscrollStepLength;
    } else if (x > win->canvasRc.dx - kSelectAutoscrollAreaWidth) {
        dx = kSelectAutoscrollStepLength;
    }
    if (y < kSelectAutoscrollAreaWidth) {
        dy = -kSelectAutoscrollStepLength;
    } else if (y > win->canvasRc.dy - kSelectAutoscrollAreaWidth) {
        dy = kSelectAutoscrollStepLength;
    }

#if !defined(SUMATRA_NG)
    ReportIf(NeedsSelectionEdgeAutoscroll(win, x, y) != (dx != 0 || dy != 0));
#endif
    if (dx != 0 && MouseAction::SelectingText == win->mouseAction) {
        dx = LimitTextSelectionAutoscrollDx(win, dx);
    }
    if (dx == 0 && dy == 0) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    ReportIf(!dm);
    if (!dm) {
        return;
    }
    Point oldOffset = dm->GetViewPort().TL();
    win->MoveDocBy(dx, dy);

    dx = dm->GetViewPort().x - oldOffset.x;
    dy = dm->GetViewPort().y - oldOffset.y;
    if (win->selectionDragEdge != SelectionDragEdge::None) {
        // move/resize: keep the selection fixed on the document as the view pans
        win->selectionEditOrig.x -= dx;
        win->selectionEditOrig.y -= dy;
        win->dragStart.x -= dx;
        win->dragStart.y -= dy;
        win->selectionRect.x -= dx;
        win->selectionRect.y -= dy;
    } else {
        // new selection: keep the start corner fixed on the document
        win->selectionRect.x -= dx;
        win->selectionRect.y -= dy;
        win->selectionRect.dx += dx;
        win->selectionRect.dy += dy;
    }
}

// Ctrl+double-click adds a word to the text selection. Its first click is
// a Ctrl+click, which starts a rectangle selection and drops the text
// selection, so that keeps the text selection's ranges here until the
// double-click puts them back.
static WindowTab* gAddToSelectionTab = nullptr;
static Vec<TextRange> gAddToSelectionRanges;

bool RestoreSelectionToAddTo(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = win->AsFixed();
    bool ok = tab && dm && tab == gAddToSelectionTab && len(gAddToSelectionRanges) > 0;
    if (ok) {
        dm->textSelection->added = gAddToSelectionRanges;
    }
    gAddToSelectionTab = nullptr;
    VecReset(gAddToSelectionRanges);
    return ok;
}

#if defined(SUMATRA_NG)
void OnSelectionStart(MainWindow* win, int x, int y, bool forceRect) {
#else
void OnSelectionStart(MainWindow* win, int x, int y, WPARAM /*key*/, bool forceRect) {
#endif
    ReportIf(!win->AsFixed());
#if defined(SUMATRA_NG)
    bool isShift = CanvasShiftPressed();
    bool isCtrl = CanvasCtrlPressed();
#else
    bool isShift = IsShiftPressed();
    bool isCtrl = IsCtrlPressed();
#endif
    VecReset(gAddToSelectionRanges);
    gAddToSelectionTab = nullptr;
    DisplayModel* dmSel = win->AsFixed();
    if (isCtrl && !isShift && dmSel && win->showSelection && len(dmSel->textSelection->result) > 0) {
        gAddToSelectionTab = win->CurrentTab();
        gAddToSelectionRanges = dmSel->textSelection->Ranges();
    }
    // selecting with the mouse takes over: leave keyboard selection mode so its
    // caret and help bar don't linger over a mouse selection
    StopSelectTextWithKeyboard(win);
    DeleteOldSelectionInfo(win, true);

    win->selectionDragEdge = SelectionDragEdge::None;
    win->selectionRect = Rect(x, y, 0, 0);
    win->showSelection = true;
    win->selectingByWord = false;
    win->mouseAction = MouseAction::Selecting;

    // Ctrl+drag or forceRect starts a rectangular selection.
    if (!forceRect && (!isCtrl || isShift)) {
        DisplayModel* dm = win->AsFixed();
        int pageNo = dm->GetPageNoByPoint(Point(x, y));
        if (dm->ValidPageNo(pageNo)) {
            PointF pt = dm->CvtFromScreen(Point(x, y), pageNo);
            dm->textSelection->StartAt(pageNo, pt.x, pt.y);
            win->mouseAction = MouseAction::SelectingText;
        }
    }

    StartSelectionCapture(win);
}

void OnSelectionStop(MainWindow* win, int x, int y, bool aborted) {
    StopSelectionCapture(win);

    bool editingRect = win->selectionDragEdge != SelectionDragEdge::None && win->mouseAction == MouseAction::Selecting;

    // update the text selection before changing the selectionRect
    if (MouseAction::SelectingText == win->mouseAction) {
        // double/triple-click set the glyph range immediately; a tiny mouse jitter
        // while the button is held still updates selectionRect.dx/dy. Only extend
        // the selection on mouse-up when the pointer actually moved (issue #5712).
        bool dragged = IsDragDistance(win->selectionRect.x, x, win->selectionRect.y, y);
        UpdateTextSelection(win, dragged);
    }

    if (editingRect) {
        if (aborted) {
            // click without drag on a handle: keep previous selection
            win->selectionRect = win->selectionEditOrig;
        } else {
            UpdateRectangularSelectionEdit(win, x, y);
            win->selectionRect = NormalizeScreenRect(win->selectionRect);
        }
        delete win->CurrentTab()->selectionOnPage;
        win->CurrentTab()->selectionOnPage = SelectionOnPage::FromRectangle(win->AsFixed(), win->selectionRect);
        win->showSelection = win->CurrentTab()->selectionOnPage != nullptr;
        if (win->showSelection) {
            win->selectionMeasure = win->AsFixed()->CvtFromScreen(win->selectionRect).Size();
        } else {
            win->selectionMeasure = SizeF();
        }
        win->selectionDragEdge = SelectionDragEdge::None;
    } else {
        win->selectionRect = Rect::FromXY(win->selectionRect.x, win->selectionRect.y, x, y);
        if (aborted || (MouseAction::Selecting == win->mouseAction ? win->selectionRect.IsEmpty()
                                                                   : !win->CurrentTab()->selectionOnPage)) {
            DeleteOldSelectionInfo(win, true);
        } else if (win->mouseAction == MouseAction::Selecting) {
            win->selectionRect = NormalizeScreenRect(win->selectionRect);
            win->CurrentTab()->selectionOnPage = SelectionOnPage::FromRectangle(win->AsFixed(), win->selectionRect);
            win->showSelection = win->CurrentTab()->selectionOnPage != nullptr;
        }
        win->selectionDragEdge = SelectionDragEdge::None;
    }
    win->selectingByWord = false;
#if defined(SUMATRA_NG)
    {
        DisplayModel* dmLog = win->AsFixed();
        WindowTab* tabLog = win->CurrentTab();
        int nSel = (tabLog && tabLog->selectionOnPage) ? len(*tabLog->selectionOnPage) : 0;
        logf("OnSelectionStop: aborted %d, %d rects, %d glyphs, rect %d,%d,%d,%d\n", aborted ? 1 : 0, nSel,
             dmLog ? len(dmLog->textSelection->result) : 0, win->selectionRect.x, win->selectionRect.y,
             win->selectionRect.dx, win->selectionRect.dy);
    }
#else
    // refresh selection-dependent toolbar buttons once, when the selection is
    // finalized, rather than on every repaint while dragging (UpdateTextSelection
    // runs from PaintSelection on each frame, which flickered the toolbar)
    ToolbarUpdateStateForWindow(win, false);
#endif
    win->RedrawCanvas();

    // show the floating selection toolbar for a finished text selection
    // (self-guards: needs a non-empty on-screen text selection)
    if (!aborted || editingRect) {
        ShowSelectionToolbar(win, SelToolbarShow::Now);
        DdeNotifyTextSelected(win);
    }
}
