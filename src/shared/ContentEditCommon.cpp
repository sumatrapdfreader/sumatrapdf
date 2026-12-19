/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

// "Edit page content" mode, like the edit tool of PDF-XChange: hovering
// outlines the text line, picture or shape under the pointer; a click selects
// it; dragging moves it, dragging a corner resizes it, a double-click on text
// opens a box to retype it, Delete removes it and the arrow keys nudge it.
// Every change goes into the document straight away (it is saved like
// annotations are) and is one step of the document's undo.
//
// Elements are found and edited by PdfContentEdit.cpp; this file is the mouse
// and keyboard logic. Painting, the retype box and the cursor are the apps'.

#include "base/Base.h"
#include "base/GuessFileType.h"
#include "VirtKeys.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Annotation.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "RenderCache.h"
#include "TextSelection.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraPDF.h"
#include "Notifications.h"
#include "Translations.h"
#include "MainWindow.h"
#include "Selection.h"
#include "Toolbar.h"
#include "MeasurementToolbar.h"
#include "AnnotEditToolbar.h"
#include "AnnotPlacement.h"
#include "AnnotPlacementCommon.h"
#include "PdfContentEdit.h"
#include "ContentEditCommon.h"

constexpr int kHandlePx = 7;   // resize handle size (logical px)
constexpr int kHitSlackPx = 3; // how near the pointer has to be (logical px)
constexpr int kMaxCachedPages = 6;

enum class EditDrag {
    None,
    Move,
    Resize,
};

// corners, for resizing
enum Corner {
    kCornerTL = 0,
    kCornerTR,
    kCornerBR,
    kCornerBL,
};

struct ContentEditState {
    MainWindow* win = nullptr;
    bool on = false;

    // what the loaded pages belong to: saving reloads the document into a new
    // engine, after which they mean nothing
    EngineBase* engine = nullptr;
    Vec<PdfPageContent*> pages;

    int hoverPage = 0;
    int hoverIdx = -1;
    int selPage = 0;
    int selIdx = -1;

    // mouse
    bool pressed = false;
    EditDrag drag = EditDrag::None;
    int corner = -1;
    Point downPt;
    Point curPt;
    Rect startRc;   // the selected element on screen when the drag started
    Rect previewRc; // where it would land

    // retyping text
    bool editing = false;
    int editPage = 0;
    int editIdx = -1;
};

static ContentEditState* GetState(MainWindow* win) {
    return win ? win->contentEdit : nullptr;
}

bool IsContentEditOn(MainWindow* win) {
    ContentEditState* st = GetState(win);
    return st && st->on;
}

static EngineBase* CurrentEngine(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    return dm ? dm->GetEngine() : nullptr;
}

bool CanEditContent(MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return false;
    }
    EngineBase* engine = CurrentEngine(win);
    // content editing goes through MuPDF's PDF objects, the same ones
    // annotations use
    return engine && EngineSupportsAnnotations(engine) && engine->kind == kindEngineMupdf;
}

static void FreePages(ContentEditState* st) {
    for (PdfPageContent* pc : st->pages) {
        PdfContentFree(pc);
    }
    VecReset(st->pages);
}

static void ClearSelection(ContentEditState* st) {
    st->hoverPage = 0;
    st->hoverIdx = -1;
    st->selPage = 0;
    st->selIdx = -1;
}

// drops everything that belongs to an engine other than the current one
static void SyncEngine(ContentEditState* st) {
    EngineBase* engine = CurrentEngine(st->win);
    if (st->engine == engine) {
        return;
    }
    FreePages(st);
    ClearSelection(st);
    st->engine = engine;
}

static void ForgetPage(ContentEditState* st, int pageNo) {
    int n = len(st->pages);
    for (int i = 0; i < n; i++) {
        if (PdfContentPageNo(st->pages[i]) == pageNo) {
            PdfContentFree(st->pages[i]);
            VecRemoveAtN(st->pages, i, 1);
            return;
        }
    }
}

static PdfPageContent* GetPage(ContentEditState* st, int pageNo) {
    SyncEngine(st);
    if (!st->engine || pageNo < 1 || pageNo > st->engine->PageCount()) {
        return nullptr;
    }
    for (PdfPageContent* pc : st->pages) {
        if (PdfContentPageNo(pc) == pageNo) {
            return pc;
        }
    }
    PdfPageContent* pc = PdfContentLoad(st->engine, pageNo);
    if (!pc) {
        return nullptr;
    }
    // keep a few pages; drop the oldest one that isn't selected
    if (len(st->pages) >= kMaxCachedPages) {
        for (int i = 0; i < len(st->pages); i++) {
            if (PdfContentPageNo(st->pages[i]) != st->selPage) {
                PdfContentFree(st->pages[i]);
                VecRemoveAtN(st->pages, i, 1);
                break;
            }
        }
    }
    VecAppend(st->pages, pc);
    return pc;
}

static PdfElem* GetElem(ContentEditState* st, int pageNo, int idx) {
    if (pageNo <= 0 || idx < 0) {
        return nullptr;
    }
    PdfPageContent* pc = GetPage(st, pageNo);
    return pc ? PdfContentElem(pc, idx) : nullptr;
}

// the element under a point on the canvas
static bool HitTest(ContentEditState* st, Point pt, int* pageNoOut, int* idxOut) {
    *pageNoOut = 0;
    *idxOut = -1;
    DisplayModel* dm = st->win->AsFixed();
    if (!dm) {
        return false;
    }
    int pageNo = dm->GetPageNoByPoint(pt);
    if (pageNo <= 0) {
        return false;
    }
    PdfPageContent* pc = GetPage(st, pageNo);
    if (!pc) {
        return false;
    }
    float zoom = dm->GetZoomReal(pageNo);
    float slack = zoom > 0 ? (float)DpiScale(kHitSlackPx) / zoom : 2;
    PointF ptPage = dm->CvtFromScreen(pt, pageNo);
    int idx = PdfContentHitTest(pc, ptPage, slack);
    if (idx < 0) {
        return false;
    }
    *pageNoOut = pageNo;
    *idxOut = idx;
    return true;
}

static Rect ElemScreenRect(ContentEditState* st, int pageNo, int idx) {
    DisplayModel* dm = st->win->AsFixed();
    PdfElem* el = GetElem(st, pageNo, idx);
    if (!dm || !el) {
        return {};
    }
    Rect rc = dm->CvtToScreen(pageNo, el->bbox);
    // a hairline still gets a box that can be seen and grabbed
    if (rc.dx < 2) {
        rc.x -= 1;
        rc.dx = 2;
    }
    if (rc.dy < 2) {
        rc.y -= 1;
        rc.dy = 2;
    }
    return rc;
}

static Rect HandleRect(Rect rc, int corner) {
    int sz = DpiScale(kHandlePx);
    int x = (corner == kCornerTL || corner == kCornerBL) ? rc.x : rc.x + rc.dx;
    int y = (corner == kCornerTL || corner == kCornerTR) ? rc.y : rc.y + rc.dy;
    return Rect(x - sz / 2, y - sz / 2, sz, sz);
}

static int CornerAt(ContentEditState* st, Point pt) {
    if (st->selIdx < 0 || st->editing) {
        return -1;
    }
    Rect rc = ElemScreenRect(st, st->selPage, st->selIdx);
    if (rc.IsEmpty()) {
        return -1;
    }
    int slack = DpiScale(3);
    for (int c = kCornerTL; c <= kCornerBL; c++) {
        Rect h = HandleRect(rc, c);
        h.Inflate(slack, slack);
        if (h.Contains(pt)) {
            return c;
        }
    }
    return -1;
}

bool ContentEditGetPaint(MainWindow* win, ContentEditPaint* out) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || !win->AsFixed()) {
        return false;
    }
    bool sameAsSel = st->hoverPage == st->selPage && st->hoverIdx == st->selIdx;
    if (st->hoverIdx >= 0 && !sameAsSel && !st->editing && st->drag == EditDrag::None) {
        out->hover = ElemScreenRect(st, st->hoverPage, st->hoverIdx);
        out->hasHover = !out->hover.IsEmpty();
    }
    if (st->selIdx >= 0) {
        out->sel = ElemScreenRect(st, st->selPage, st->selIdx);
        out->hasSel = !out->sel.IsEmpty();
    }
    if (out->hasSel && !st->editing && st->drag == EditDrag::None) {
        out->showHandles = true;
        for (int c = kCornerTL; c <= kCornerBL; c++) {
            out->handles[c] = HandleRect(out->sel, c);
        }
    }
    if (st->drag != EditDrag::None) {
        out->dragging = true;
        out->ghost = st->previewRc;
    }
    return out->hasHover || out->hasSel || out->dragging;
}

// ----- mode on / off

static void FinishDrag(ContentEditState* st) {
    bool wasPressed = st->pressed;
    st->pressed = false;
    st->drag = EditDrag::None;
    if (wasPressed) {
        ContentEditAppCapture(st->win, false);
    }
}

// the retype box is gone without its text being used
static void CancelTextEdit(ContentEditState* st) {
    if (!st->editing) {
        return;
    }
    st->editing = false;
    st->editIdx = -1;
    ContentEditAppEndTextEdit(st->win, true);
}

void ToggleContentEdit(MainWindow* win) {
    if (IsContentEditOn(win)) {
        ExitContentEdit(win);
        return;
    }
    if (!CanEditContent(win)) {
        return;
    }
    CancelAnnotationPlacement(win);
    CloseMeasurement(win);
    ContentEditState* st = GetState(win);
    if (!st) {
        st = new ContentEditState();
        st->win = win;
        win->contentEdit = st;
    }
    st->on = true;
    SyncEngine(st);
    ClearSelection(st);
    // the text selection holds on to page text that edits throw away
    DeleteOldSelectionInfo(win, true);
    ShowTemporaryNotification(win,
                              Tr("Editing page content: click to select, drag to move, drag a corner to resize, "
                                 "double-click text to change it. Del deletes, Ctrl+Z undoes, Esc leaves."),
                              kNotif5SecsTimeOut * 2);
    ScheduleRepaint(win, 0);
    ToolbarUpdateStateForWindow(win, false);
}

void ExitContentEdit(MainWindow* win) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on) {
        return;
    }
    CancelTextEdit(st);
    FinishDrag(st);
    st->on = false;
    FreePages(st);
    ClearSelection(st);
    ScheduleRepaint(win, 0);
    ToolbarUpdateStateForWindow(win, false);
}

void DeleteContentEdit(MainWindow* win) {
    ContentEditState* st = GetState(win);
    if (!st) {
        return;
    }
    CancelTextEdit(st);
    FinishDrag(st);
    FreePages(st);
    delete st;
    win->contentEdit = nullptr;
}

void ContentEditForgetPages(MainWindow* win) {
    ContentEditState* st = GetState(win);
    if (!st) {
        return;
    }
    CancelTextEdit(st);
    FinishDrag(st);
    FreePages(st);
    // element indexes mean nothing after the page changed under them
    ClearSelection(st);
    ScheduleRepaint(win, 0);
}

void ContentEditRefreshAfterEdit(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return;
    }
    if (gRenderCache) {
        gRenderCache->AbortRendering(dm);
    }
    dm->RestartTrimScanIfNeeded(false);
    NotifyAnnotationsChanged(win->CurrentTab());
    DeleteOldSelectionInfo(win, true);
    ToolbarUpdateStateForWindow(win, true);
    MainWindowRerender(win);
}

// ----- making changes

static void BeforeChange(ContentEditState* st) {
    DisplayModel* dm = st->win->AsFixed();
    // a render under way holds the page being changed
    if (dm && gRenderCache) {
        gRenderCache->AbortRendering(dm);
    }
}

static void AfterChange(ContentEditState* st, int pageNo) {
    ForgetPage(st, pageNo);
    st->hoverIdx = -1;
    ContentEditRefreshAfterEdit(st->win);
}

// PdfContentSetText reports its reasons as static English strings
static Str TranslateEditError(const char* why) {
    if (!why || !*why) {
        return Str();
    }
    if (str::Eq(Str(why), StrL("The font of this text is not known."))) {
        return Tr("The font of this text is not known.");
    }
    if (str::Eq(Str(why), StrL("No available font has all of these characters."))) {
        return Tr("No available font has all of these characters.");
    }
    if (str::Eq(Str(why), StrL("This is not text."))) {
        return Tr("This is not text.");
    }
    if (str::Eq(Str(why), StrL("The page could not be changed."))) {
        return Tr("The page could not be changed.");
    }
    return Str(why);
}

static void ShowEditFailed(ContentEditState* st, const char* why) {
    TempStr msg = str::JoinTemp(Tr("Could not change the page."), StrL(" "), TranslateEditError(why));
    ShowWarningNotification(st->win, msg, kNotif5SecsTimeOut);
}

static void FailedChange(ContentEditState* st, int pageNo, const char* why) {
    ShowEditFailed(st, why);
    ForgetPage(st, pageNo);
    ClearSelection(st);
    ScheduleRepaint(st->win, 0);
}

// re-selects the element of the same kind on the page that best overlaps `want`
// (page coordinates), after an edit that may have dropped or merged elements
// and so renumbered them; clears the selection if nothing fits well
static void ReselectBest(ContentEditState* st, int pageNo, PdfElemKind kind, RectF want) {
    PdfPageContent* pc = GetPage(st, pageNo);
    int best = -1;
    float bestScore = 0.5f;
    int n = pc ? PdfContentCount(pc) : 0;
    float wantArea = want.dx * want.dy;
    for (int i = 0; i < n; i++) {
        PdfElem* el = PdfContentElem(pc, i);
        if (!el || el->kind != kind) {
            continue;
        }
        RectF in = want.Intersect(el->bbox);
        float inter = in.dx > 0 && in.dy > 0 ? in.dx * in.dy : 0;
        float uni = wantArea + el->bbox.dx * el->bbox.dy - inter;
        float score;
        if (uni > 0) {
            score = inter / uni;
        } else {
            // zero-area elements (hairlines): compare the positions
            bool same = fabsf(want.x - el->bbox.x) < 1 && fabsf(want.y - el->bbox.y) < 1 &&
                        fabsf(want.dx - el->bbox.dx) < 1 && fabsf(want.dy - el->bbox.dy) < 1;
            score = same ? 1.f : 0.f;
        }
        if (score > bestScore) {
            bestScore = score;
            best = i;
        }
    }
    st->selPage = best >= 0 ? pageNo : 0;
    st->selIdx = best;
}

static bool TransformSelected(ContentEditState* st, PdfEditMatrix m) {
    PdfPageContent* pc = GetPage(st, st->selPage);
    PdfElem* el = pc ? PdfContentElem(pc, st->selIdx) : nullptr;
    if (!el) {
        return false;
    }
    PdfElemKind kind = el->kind;
    int pageNo = st->selPage;
    // where the element should end up
    RectF b = el->bbox;
    float xs[2] = {b.x, b.x + b.dx};
    float ys[2] = {b.y, b.y + b.dy};
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (float x : xs) {
        for (float y : ys) {
            float nx = m.a * x + m.c * y + m.e;
            float ny = m.b * x + m.d * y + m.f;
            minX = std::min(minX, nx);
            maxX = std::max(maxX, nx);
            minY = std::min(minY, ny);
            maxY = std::max(maxY, ny);
        }
    }
    RectF want(minX, minY, maxX - minX, maxY - minY);
    BeforeChange(st);
    if (!PdfContentTransformElem(st->engine, pc, st->selIdx, m)) {
        FailedChange(st, pageNo, nullptr);
        return false;
    }
    AfterChange(st, pageNo);
    ReselectBest(st, pageNo, kind, want);
    return true;
}

static void DeleteSelected(ContentEditState* st) {
    PdfPageContent* pc = GetPage(st, st->selPage);
    if (!pc || st->selIdx < 0) {
        return;
    }
    BeforeChange(st);
    int pageNo = st->selPage;
    if (!PdfContentDeleteElem(st->engine, pc, st->selIdx)) {
        FailedChange(st, pageNo, nullptr);
        return;
    }
    st->selIdx = -1;
    st->selPage = 0;
    AfterChange(st, pageNo);
}

// re-selects whatever is now at the middle of r (page coordinates), after an
// edit that may have renumbered the page's elements
static void ReselectAt(ContentEditState* st, int pageNo, RectF r) {
    PdfPageContent* pc = GetPage(st, pageNo);
    PointF mid(r.x + r.dx / 2, r.y + r.dy / 2);
    int idx = pc ? PdfContentHitTest(pc, mid, 1) : -1;
    st->selPage = idx >= 0 ? pageNo : 0;
    st->selIdx = idx;
}

bool ContentEditSelect(MainWindow* win, int pageNo, int idx) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on) {
        return false;
    }
    if (!GetElem(st, pageNo, idx)) {
        return false;
    }
    st->selPage = pageNo;
    st->selIdx = idx;
    ScheduleRepaint(win, 0);
    return true;
}

bool ContentEditSelectionRect(MainWindow* win, Rect* out) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || st->selIdx < 0) {
        return false;
    }
    *out = ElemScreenRect(st, st->selPage, st->selIdx);
    return !out->IsEmpty();
}

TempStr ContentEditStateTemp(MainWindow* win) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on) {
        return fmt("on=0 sel=0:-1 hover=0:-1 editing=0");
    }
    return fmt("on=1 sel=%d:%d hover=%d:%d editing=%d", st->selPage, st->selIdx, st->hoverPage, st->hoverIdx,
               (int)st->editing);
}

// ----- retyping text

bool ContentEditIsEditing(MainWindow* win) {
    ContentEditState* st = GetState(win);
    return st && st->editing;
}

void ContentEditFinishTextEdit(MainWindow* win, bool commit, Str text, bool refocusFrame) {
    ContentEditState* st = GetState(win);
    if (!st || !st->editing) {
        return;
    }
    int pageNo = st->editPage;
    int idx = st->editIdx;
    // first, so what the app does while closing the box doesn't come back here
    st->editing = false;
    st->editIdx = -1;
    ContentEditAppEndTextEdit(win, refocusFrame);

    PdfElem* el = commit ? GetElem(st, pageNo, idx) : nullptr;
    if (el && !str::Eq(text, el->text)) {
        RectF where = el->bbox;
        PdfPageContent* pc = GetPage(st, pageNo);
        const char* err = nullptr;
        BeforeChange(st);
        if (PdfContentSetText(st->engine, pc, idx, text, &err)) {
            AfterChange(st, pageNo);
            ReselectAt(st, pageNo, where);
        } else {
            FailedChange(st, pageNo, err);
        }
    }
    ScheduleRepaint(win, 0);
}

static bool StartTextEdit(ContentEditState* st, int pageNo, int idx) {
    PdfElem* el = GetElem(st, pageNo, idx);
    DisplayModel* dm = st->win->AsFixed();
    if (!el || el->kind != PdfElemKind::Text || !dm || st->editing) {
        return false;
    }
    Rect rc = ElemScreenRect(st, pageNo, idx);
    if (dm->ScrollScreenToRect(pageNo, rc)) {
        rc = ElemScreenRect(st, pageNo, idx);
    }
    float zoom = dm->GetZoomReal(pageNo);
    int fontPx = std::max(9, (int)(el->fontSize * zoom * 0.95f));
    st->selPage = pageNo;
    st->selIdx = idx;
    st->editPage = pageNo;
    st->editIdx = idx;
    st->editing = true;
    if (!ContentEditAppStartTextEdit(st->win, rc, el->text, fontPx)) {
        st->editing = false;
        st->editIdx = -1;
        return false;
    }
    ScheduleRepaint(st->win, 0);
    return true;
}

// ----- input

bool ContentEditOnMouseDown(MainWindow* win, int x, int y) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || !CanEditContent(win)) {
        return false;
    }
    Point pt(x, y);
    int corner = CornerAt(st, pt);
    int pageNo = 0;
    int idx = -1;
    if (corner < 0 && !HitTest(st, pt, &pageNo, &idx)) {
        // an empty spot: drop the selection and let the canvas scroll
        if (st->selIdx >= 0) {
            ClearSelection(st);
            ScheduleRepaint(win, 0);
        }
        FinishDrag(st);
        return false;
    }
    PlacementFocusFrame(win);
    st->drag = EditDrag::None;
    if (corner >= 0) {
        st->corner = corner;
    } else {
        st->selPage = pageNo;
        st->selIdx = idx;
        st->corner = -1;
    }
    st->pressed = true;
    st->downPt = pt;
    st->curPt = pt;
    ContentEditAppCapture(win, true);
    ScheduleRepaint(win, 0);
    return true;
}

// the screen rect a resize from st->corner to pt gives; text and pictures
// keep their proportions unless Shift is down, shapes resize freely
static Rect ResizedRect(ContentEditState* st, Point pt, bool shift) {
    Rect r = st->startRc;
    int ax = (st->corner == kCornerTL || st->corner == kCornerBL) ? r.x + r.dx : r.x;
    int ay = (st->corner == kCornerTL || st->corner == kCornerTR) ? r.y + r.dy : r.y;
    float w = (float)std::abs(pt.x - ax);
    float h = (float)std::abs(pt.y - ay);
    PdfElem* el = GetElem(st, st->selPage, st->selIdx);
    bool keepRatio = el && el->kind != PdfElemKind::Path;
    if (shift) {
        keepRatio = !keepRatio;
    }
    int minPx = DpiScale(4);
    // a rule or hairline keeps its thickness on that axis
    bool thinX = r.dx <= minPx;
    bool thinY = r.dy <= minPx;
    if (thinX) {
        w = (float)r.dx;
    }
    if (thinY) {
        h = (float)r.dy;
    }
    if (keepRatio && !thinX && !thinY && r.dx > 0 && r.dy > 0) {
        float s = std::max(w / r.dx, h / r.dy);
        w = r.dx * s;
        h = r.dy * s;
    }
    int nw = thinX ? r.dx : std::max(minPx, (int)(w + 0.5f));
    int nh = thinY ? r.dy : std::max(minPx, (int)(h + 0.5f));
    int nx = (st->corner == kCornerTL || st->corner == kCornerBL) ? ax - nw : ax;
    int ny = (st->corner == kCornerTL || st->corner == kCornerTR) ? ay - nh : ay;
    return Rect(nx, ny, nw, nh);
}

void ContentEditOnCaptureChanged(MainWindow* win) {
    ContentEditState* st = GetState(win);
    if (!st || !st->pressed) {
        return;
    }
    FinishDrag(st);
    ScheduleRepaint(win, 0);
}

bool ContentEditOnMouseMove(MainWindow* win, int x, int y, bool shift, bool leftDown) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || !CanEditContent(win)) {
        return false;
    }
    Point pt(x, y);
    if (st->pressed && !leftDown) {
        // the button went up where we didn't see it
        FinishDrag(st);
        ScheduleRepaint(win, 0);
    }
    if (st->pressed) {
        st->curPt = pt;
        if (st->drag == EditDrag::None) {
            if (!IsDragDistance(st->downPt.x, x, st->downPt.y, y)) {
                return true;
            }
            st->startRc = ElemScreenRect(st, st->selPage, st->selIdx);
            if (st->startRc.IsEmpty()) {
                FinishDrag(st);
                return true;
            }
            st->drag = st->corner >= 0 ? EditDrag::Resize : EditDrag::Move;
        }
        if (st->drag == EditDrag::Move) {
            st->previewRc = st->startRc;
            st->previewRc.Offset(x - st->downPt.x, y - st->downPt.y);
        } else {
            st->previewRc = ResizedRect(st, pt, shift);
        }
        ScheduleRepaint(win, 0);
        return true;
    }
    if (win->mouseAction != MouseAction::None) {
        return false; // scrolling the canvas
    }
    int pageNo = 0;
    int idx = -1;
    HitTest(st, pt, &pageNo, &idx);
    if (pageNo != st->hoverPage || idx != st->hoverIdx) {
        st->hoverPage = pageNo;
        st->hoverIdx = idx;
        ScheduleRepaint(win, 0);
    }
    return true;
}

bool ContentEditOnMouseUp(MainWindow* win, int x, int y, bool shift) {
    ContentEditState* st = GetState(win);
    if (!st || !st->pressed) {
        return false;
    }
    st->curPt = Point(x, y);
    EditDrag drag = st->drag;
    DisplayModel* dm = win->AsFixed();
    if (drag == EditDrag::None || !dm) {
        FinishDrag(st);
        ScheduleRepaint(win, 0);
        return true;
    }
    if (drag == EditDrag::Resize) {
        st->previewRc = ResizedRect(st, st->curPt, shift);
    }
    PdfElem* el = GetElem(st, st->selPage, st->selIdx);
    PdfEditMatrix m;
    bool change = false;
    if (el && drag == EditDrag::Move) {
        PointF a = dm->CvtFromScreen(st->downPt, st->selPage);
        PointF b = dm->CvtFromScreen(st->curPt, st->selPage);
        m.e = b.x - a.x;
        m.f = b.y - a.y;
        change = m.e != 0 || m.f != 0;
    } else if (el) {
        // the box the element had on screen, mapped onto the box it was
        // dragged to, both in page coordinates (which also covers a rotated
        // view); the corner opposite the dragged one stays where it was
        RectF from = dm->CvtFromScreen(st->startRc, st->selPage);
        RectF to = dm->CvtFromScreen(st->previewRc, st->selPage);
        float sx = from.dx > 0 ? to.dx / from.dx : 1;
        float sy = from.dy > 0 ? to.dy / from.dy : 1;
        // a thin axis (see ResizedRect) neither scales nor moves
        int minPx = DpiScale(4);
        float zoom = dm->GetZoomReal(st->selPage);
        bool thinX = from.dx * zoom <= minPx + 0.5f;
        bool thinY = from.dy * zoom <= minPx + 0.5f;
        if (thinX) {
            sx = 1;
        }
        if (thinY) {
            sy = 1;
        }
        m.a = sx;
        m.d = sy;
        m.e = thinX ? 0 : to.x - sx * from.x;
        m.f = thinY ? 0 : to.y - sy * from.y;
        change = sx != 1 || sy != 1;
    }
    FinishDrag(st);
    if (change) {
        TransformSelected(st, m);
    }
    ScheduleRepaint(win, 0);
    return true;
}

bool ContentEditOnDoubleClick(MainWindow* win, int x, int y) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || !CanEditContent(win)) {
        return false;
    }
    int pageNo = 0;
    int idx = -1;
    if (!HitTest(st, Point(x, y), &pageNo, &idx)) {
        return false;
    }
    FinishDrag(st);
    PdfElem* el = GetElem(st, pageNo, idx);
    if (el && el->kind == PdfElemKind::Text) {
        StartTextEdit(st, pageNo, idx);
    }
    return true;
}

bool ContentEditCursorAt(MainWindow* win, int x, int y, ContentEditCursor* out) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || !CanEditContent(win) || st->editing) {
        return false;
    }
    Point pt(x, y);
    int corner = st->drag == EditDrag::Resize ? st->corner : CornerAt(st, pt);
    if (corner >= 0) {
        bool nwse = corner == kCornerTL || corner == kCornerBR;
        *out = nwse ? ContentEditCursor::SizeNWSE : ContentEditCursor::SizeNESW;
        return true;
    }
    if (st->drag == EditDrag::Move) {
        *out = ContentEditCursor::Move;
        return true;
    }
    int pageNo = 0;
    int idx = -1;
    if (HitTest(st, pt, &pageNo, &idx)) {
        *out = ContentEditCursor::Move;
        return true;
    }
    return false;
}

bool ContentEditWantsKey(MainWindow* win, int vk, bool ctrl, bool alt) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || st->editing || ctrl || alt) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        return true;
    }
    if (st->selIdx < 0) {
        return false;
    }
    switch (vk) {
        case VK_DELETE:
        case VK_BACK:
        case VK_RETURN:
        case VK_F2:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
            return true;
    }
    return false;
}

bool ContentEditOnKey(MainWindow* win, int vk, bool shift) {
    ContentEditState* st = GetState(win);
    if (!st || !st->on || st->editing) {
        return false;
    }
    if (vk == VK_ESCAPE) {
        if (st->drag != EditDrag::None || st->pressed) {
            FinishDrag(st);
        } else if (st->selIdx >= 0) {
            ClearSelection(st);
        } else {
            ExitContentEdit(win);
            return true;
        }
        ScheduleRepaint(win, 0);
        return true;
    }
    if (!CanEditContent(win) || st->selIdx < 0 || st->pressed) {
        return false;
    }
    if (vk == VK_DELETE || vk == VK_BACK) {
        DeleteSelected(st);
        return true;
    }
    if (vk == VK_RETURN || vk == VK_F2) {
        StartTextEdit(st, st->selPage, st->selIdx);
        return true;
    }
    float step = shift ? 10.f : 1.f;
    int sx = 0;
    int sy = 0;
    switch (vk) {
        case VK_LEFT:
            sx = -1;
            break;
        case VK_RIGHT:
            sx = 1;
            break;
        case VK_UP:
            sy = -1;
            break;
        case VK_DOWN:
            sy = 1;
            break;
        default:
            return false;
    }
    // a nudge is a step on the screen, so it follows the view's rotation: map
    // a long screen vector to the page and scale it down to `step` points
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return false;
    }
    constexpr int kProbePx = 1000;
    PointF a = dm->CvtFromScreen(Point(0, 0), st->selPage);
    PointF b = dm->CvtFromScreen(Point(sx * kProbePx, sy * kProbePx), st->selPage);
    float dist = sqrtf((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
    if (dist <= 0) {
        return false;
    }
    PdfEditMatrix m;
    m.e = (b.x - a.x) / dist * step;
    m.f = (b.y - a.y) / dist * step;
    TransformSelected(st, m);
    ScheduleRepaint(win, 0);
    return true;
}
