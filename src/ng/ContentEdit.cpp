/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

// "Edit page content" mode, ng side: painting, the cursor and the box for
// retyping a text line (a gpui Textarea mounted over the canvas, like orig's EDIT
// child). The logic is in shared/ContentEditCommon.cpp.

#include "gui/GpuiBridge.h"
#include "base/UITask.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "MainWindow.h"
#include "gui/AppShell.h"
#include "gui/DocCanvas.h"
#include "ContentEditCommon.h"

// ----- painting

// a rectangle outline made of dashes: gpui strokes rects solid only
static void DrawDashedRect(gp::PaintCtx* ctx, Rect r, Color col, float width) {
    // GDI+'s DashStyleDash: 3 pen widths on, 1 off
    int on = std::max(2, (int)(width * 3 + 0.5f));
    int off = std::max(1, (int)(width + 0.5f));
    auto side = [&](Point a, Point b) {
        int dx = b.x - a.x;
        int dy = b.y - a.y;
        int n = std::max(std::abs(dx), std::abs(dy));
        int sx = dx == 0 ? 0 : (dx > 0 ? 1 : -1);
        int sy = dy == 0 ? 0 : (dy > 0 ? 1 : -1);
        for (int pos = 0; pos < n; pos += on + off) {
            int end = std::min(pos + on, n);
            CanvasDrawLine(ctx, Point{a.x + sx * pos, a.y + sy * pos}, Point{a.x + sx * end, a.y + sy * end}, col,
                           width);
        }
    };
    side(Point{r.x, r.y}, Point{r.x + r.dx, r.y});
    side(Point{r.x + r.dx, r.y}, Point{r.x + r.dx, r.y + r.dy});
    side(Point{r.x + r.dx, r.y + r.dy}, Point{r.x, r.y + r.dy});
    side(Point{r.x, r.y + r.dy}, Point{r.x, r.y});
}

static void DrawOutline(gp::PaintCtx* ctx, Rect rc, Color col, float width, bool dashed) {
    // orig draws 1.5 px outside the element
    Rect r(rc.x - 2, rc.y - 2, rc.dx + 4, rc.dy + 4);
    if (dashed) {
        DrawDashedRect(ctx, r, col, width);
    } else {
        CanvasDrawRect(ctx, r, col, width);
    }
}

void PaintContentEditOverlay(MainWindow* win, gp::PaintCtx* ctx) {
    if (!IsContentEditOn(win)) {
        return;
    }
    ContentEditPaint p;
    if (!ContentEditGetPaint(win, &p)) {
        return;
    }
    Color accent = MkRgba(0x19, 0x71, 0xc2, 255);
    Color accentSoft = MkRgba(0x19, 0x71, 0xc2, 200);

    if (p.hasHover) {
        DrawOutline(ctx, p.hover, accentSoft, 1.0f, true);
    }
    if (p.hasSel) {
        DrawOutline(ctx, p.sel, accent, 1.5f, p.dragging);
    }
    if (p.showHandles) {
        for (Rect h : p.handles) {
            CanvasFillRects(ctx, &h, 1, MkRgb(255, 255, 255), 255, 0);
            CanvasDrawRect(ctx, h, accent, 1.2f);
        }
    }
    if (p.dragging) {
        DrawOutline(ctx, p.ghost, accent, 1.5f, true);
    }
}

// ----- cursor

bool ContentEditSetCursor(MainWindow* win, int x, int y) {
    ContentEditCursor c;
    if (!ContentEditCursorAt(win, x, y, &c)) {
        return false;
    }
    int kind;
    switch (c) {
        case ContentEditCursor::SizeNWSE:
            kind = (int)gp::CursorKind::ResizeUpLeftDownRight;
            break;
        case ContentEditCursor::SizeNESW:
            kind = (int)gp::CursorKind::ResizeUpRightDownLeft;
            break;
        default:
            // orig's IDC_SIZEALL, which gpui calls ClosedHand on Windows
#if OS_WIN
            kind = (int)gp::CursorKind::ClosedHand;
#else
            kind = (int)gp::CursorKind::Crosshair;
#endif
            break;
    }
    CanvasSetCursor(win, kind);
    return true;
}

// gpui captures the mouse for the window while a button is down
void ContentEditAppCapture(MainWindow*, bool) {}

// ----- the box for retyping a text line

struct ContentEditBox {
    MainWindow* win = nullptr;
    gp::InputState* edit = nullptr;
    int fontPx = 0;
    Rect elemRc;
    bool wantFocus = false;
};

static ContentEditBox gBox;
struct ContentEditView {
    static void OnInput(ContentEditView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnDownOut(ContentEditView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev);
};

static gp::Entity<ContentEditView> gContentEditView;

static void FreeBoxInput(gp::InputState* st) {
    delete st;
}

static void FinishBox(bool commit, bool refocusFrame = true) {
    MainWindow* win = gBox.win;
    if (!win || !gBox.edit) {
        return;
    }
    TempStr text = str::DupTemp(FromGpui(gp::InputValue(gBox.edit)));
    ContentEditFinishTextEdit(win, commit, text, refocusFrame);
}

static void CommitBoxPosted(gp::InputState* edit) {
    if (gBox.edit == edit) {
        FinishBox(true);
    }
}

void ContentEditView::OnInput(ContentEditView*, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind == gp::InputEventKind::PressEnter && !ev->shift) {
        // The frame's key handler sees this same Enter right after us: it
        // must still find the box open (a focused text field ignores the key)
        // or it would start the edit over. So commit after the event.
        uitask::Post(MkFunc0(CommitBoxPosted, gBox.edit), "CommitContentEditBox");
        gp::Notify(cx);
    } else if (ev->kind == gp::InputEventKind::Blur) {
        // clicking elsewhere keeps what was typed; the focus went elsewhere
        FinishBox(true, false);
        gp::Notify(cx);
    }
}

void ContentEditView::OnDownOut(ContentEditView*, gp::Ctx* cx, const gp::MouseDownEvent*) {
    FinishBox(true, false);
    gp::Notify(cx);
}

// the box around the element: wider than it, never narrower than 160
static Rect EditBoxRect(Rect rc, int fontPx) {
    int pad = 4;
    int dx = std::max(rc.dx + 40, 160);
    int dy = std::max(rc.dy, fontPx) + pad * 2;
    int y = rc.y + rc.dy / 2 - dy / 2;
    return Rect(rc.x - pad, y, dx, dy);
}

static void PlaceTextEdit(MainWindow* win) {
    if (!gBox.edit || gBox.win != win) {
        return;
    }
    Rect rc;
    if (ContentEditSelectionRect(win, &rc)) {
        gBox.elemRc = rc;
    }
}

bool ContentEditAppStartTextEdit(MainWindow* win, Rect rc, Str text, int fontPx) {
    if (gBox.edit || !win || !win->gpuiWin) {
        return false;
    }
    gBox.win = win;
    gBox.edit = new gp::InputState();
    gBox.edit->kind = gp::InputKind::Textarea;
    gBox.edit->submitOnEnter = true;
    gBox.edit->softWrap = false;
    gBox.edit->focus = gp::FocusHandleNew(win->gpuiWin->app);
    gp::InputSetValue(gBox.edit, ToGpui(text));
    gBox.fontPx = fontPx;
    gBox.elemRc = rc;
    gBox.wantFocus = true;
    AppShellInvalidate(win);
    return true;
}

void ContentEditAppEndTextEdit(MainWindow* win, bool refocusFrame) {
    if (!gBox.edit) {
        return;
    }
    gp::InputState* edit = gBox.edit;
    // first: the blur below must not find the box again
    gBox = {};
    if (win && win->gpuiWin) {
        InputBlurWhereFocused(edit, win->gpuiWin);
    }
    // the end may come from the input's own listener: gpui still holds the
    // state for the rest of the event
    uitask::Post(MkFunc0(FreeBoxInput, edit), "FreeContentEditBox");
    if (win) {
        if (refocusFrame) {
            AppShellFocusFrame(win);
        }
        AppShellInvalidate(win);
    }
}

gp::El* ContentEditTextEditBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gBox.edit || gBox.win != win) {
        return nullptr;
    }
    if (!gContentEditView.IsValid()) {
        gContentEditView = gp::EntityNewState<ContentEditView>(cx->app);
    }
    PlaceTextEdit(win);
    const gp::Theme& th = gp::ThemeNow(cx->app);
    float k = CanvasScale(win);
    Rect box = EditBoxRect(gBox.elemRc, gBox.fontPx);
    int rows = std::min(gp::InputLinesLen(gBox.edit), 8);
    float h = (float)(box.dy + (rows - 1) * (gBox.fontPx * 3 / 2)) * k;
    gBox.edit->onChange = gp::ListenTo(gContentEditView, &ContentEditView::OnInput);
    gp::El* el = gp::Div(cx->a)
                     ->Absolute()
                     ->Left((float)box.x * k)
                     ->Top((float)box.y * k)
                     ->W((float)box.dx * k)
                     ->H(h)
                     ->Bg(th.tokens.background)
                     ->OnMouseDownOut(gp::ListenTo(gContentEditView, &ContentEditView::OnDownOut));
    el->Child(gpc::Textarea::New(cx, GStrL("content-edit"), gBox.edit)
                  ->Rows(rows)
                  ->SoftWrap(false)
                  ->H(h)
                  ->WithSize(gp::UiSize::Small)
                  ->IntoEl()
                  ->W(gp::kFill)
                  ->Font((float)gBox.fontPx * k));
    if (gBox.wantFocus) {
        gBox.wantFocus = false;
        gp::InputFocus(gBox.edit, cx->app, cx->win);
        gp::InputSelectAll(gBox.edit, cx->app, cx->win);
    }
    return el;
}
