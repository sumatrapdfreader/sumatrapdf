/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates), without
// its magnifier and band animation.
//
// ng: the same dialog as orig's src/TrimDialog.cpp - up to 4 sample pages with
// a top and a bottom band to drag, Suggest / Clear, Cancel / OK - in a modal
// window (DlgWindowOpen). The samples are one custom painted element so the
// bands run across all of them; the mouse maths is TrimDialogCommon.h's.

#include "gui/GpuiBridge.h"

#include "base/Pixmap.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DocCanvas.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "SumatraDialogs.h"
#include "SumatraControlCommon.h"
#include "shared/PdfToolsCommon.h"
#include "TrimDialogCommon.h"
#include "TrimDialog.h"

constexpr float kTrimGapDx = 12;
constexpr float kTrimLabelDy = 20;
constexpr float kTrimMinWinDx = 420;
// rendered at twice the size it is drawn at, for a high dpi screen
constexpr int kTrimRenderScale = 2;

struct TrimSampleNg {
    int pageNo = 0;
    Pixmap* px = nullptr;
    gp::RenderImage* img = nullptr;
    float dx = 0; // drawn size, dips
    float dy = 0;
};

struct TrimDlg {
    MainWindow* win = nullptr;
    DisplayModel* dm = nullptr;
    bool visible = false;
    TrimSampleNg samples[kTrimMaxSamples];
    int nSamples = 0;
    float areaDx = 0;
    float areaDy = 0;
    float trimTop = 0;
    float trimBottom = 0;
    TrimBand dragBand = TrimBand::None;
    int dragSample = -1;
};

static TrimDlg gTrim;
static ToolWindow* gTrimTw = nullptr;

struct TrimView {
    static void OnOk(TrimView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(TrimView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSuggest(TrimView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnClear(TrimView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnAreaDown(TrimView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev);
    static void OnAreaMove(TrimView* self, gp::Ctx* cx, const gp::MouseMoveEvent* ev);
};

static gp::Entity<TrimView> gTrimView;

static Str TrimDlgTitle() {
    return Tr("Trim Headers and Footers");
}

static void FreeSamples() {
    for (int i = 0; i < gTrim.nSamples; i++) {
        TrimSampleNg& s = gTrim.samples[i];
        if (s.img) {
            gp::RenderImageRelease(s.img);
        }
        FreePixmap(s.px);
        s = {};
    }
    gTrim.nSamples = 0;
}

// the sample's left edge inside the area, which centers them
static float SampleX(int idx) {
    float total = 0;
    for (int i = 0; i < gTrim.nSamples; i++) {
        total += gTrim.samples[i].dx + (i > 0 ? kTrimGapDx : 0);
    }
    float x = (gTrim.areaDx - total) / 2;
    for (int i = 0; i < idx; i++) {
        x += gTrim.samples[i].dx + kTrimGapDx;
    }
    return x;
}

static void RenderSamples() {
    FreeSamples();
    EngineBase* engine = gTrim.dm ? gTrim.dm->GetEngine() : nullptr;
    if (!engine) {
        return;
    }
    int pages[kTrimMaxSamples];
    int n = TrimSamplePages(engine->PageCount(), pages);
    for (int i = 0; i < n; i++) {
        RectF media = engine->PageMediabox(pages[i]);
        if (media.dx <= 0 || media.dy <= 0) {
            continue;
        }
        RenderPageArgs args(pages[i], (float)(kTrimSampleDy * kTrimRenderScale) / media.dy, 0);
        Pixmap* px = engine->RenderPage(args);
        if (!px) {
            continue;
        }
        TrimSampleNg& s = gTrim.samples[gTrim.nSamples++];
        s.pageNo = pages[i];
        s.px = px;
        s.dx = (float)px->width / kTrimRenderScale;
        s.dy = (float)px->height / kTrimRenderScale;
    }
    float total = 0;
    gTrim.areaDy = 0;
    for (int i = 0; i < gTrim.nSamples; i++) {
        total += gTrim.samples[i].dx + (i > 0 ? kTrimGapDx : 0);
        gTrim.areaDy = std::max(gTrim.areaDy, gTrim.samples[i].dy);
    }
    gTrim.areaDx = std::max(total, kTrimMinWinDx - 2 * kToolDlgPadDx);
}

void CloseTrimDialog() {
    if (!gTrim.visible) {
        return;
    }
    gTrim.visible = false;
    MainWindow* win = gTrim.win;
    DlgWindowClose(&gTrimTw);
    FreeSamples();
    AppShellInvalidate(win);
}

static void SetBands(float top, float bottom) {
    gTrim.trimTop = TrimClampFrac(top);
    gTrim.trimBottom = TrimClampFrac(bottom);
    AppShellInvalidate(gTrim.win);
}

// the document can be reloaded or its tab closed while the dialog is up, which
// frees the model: check before using it
static bool TrimModelStillValid() {
    return IsMainWindowValidAndNotClosing(gTrim.win) && gTrim.dm && gTrim.win->AsFixed() == gTrim.dm;
}

static void Suggest() {
    if (!TrimModelStillValid()) {
        gTrim.dm = nullptr;
        CloseTrimDialog();
        return;
    }
    float top = 0;
    float bottom = 0;
    gTrim.dm->SuggestHeaderFooterTrim(&top, &bottom);
    SetBands(top, bottom);
}

static void Apply() {
    MainWindow* win = gTrim.win;
    DisplayModel* dm = gTrim.dm;
    float top = gTrim.trimTop;
    float bottom = gTrim.trimBottom;
    CloseTrimDialog();
    // the document can be reloaded or closed while the dialog is up: only
    // apply to the model it was opened for
    if (!IsMainWindowValidAndNotClosing(win) || win->AsFixed() != dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetManualTrim(top, bottom);
    dm->SetScrollState(state);
}

void TrimView::OnOk(TrimView*, gp::Ctx* cx, const gp::ClickEvent*) {
    Apply();
    gp::Notify(cx);
}

void TrimView::OnCancel(TrimView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseTrimDialog();
    gp::Notify(cx);
}

void TrimView::OnSuggest(TrimView*, gp::Ctx* cx, const gp::ClickEvent*) {
    Suggest();
    gp::Notify(cx);
}

void TrimView::OnClear(TrimView*, gp::Ctx* cx, const gp::ClickEvent*) {
    SetBands(0, 0);
    gp::Notify(cx);
}

// local: relative to the sample area; the samples sit at its top
static int SampleAtLocalX(float x) {
    for (int i = 0; i < gTrim.nSamples; i++) {
        float x0 = SampleX(i);
        if (x >= x0 && x < x0 + gTrim.samples[i].dx) {
            return i;
        }
    }
    return -1;
}

void TrimView::OnAreaDown(TrimView*, gp::Ctx* cx, const gp::MouseDownEvent* ev) {
    if (ev->button != gp::MouseButton::Left) {
        return;
    }
    int idx = SampleAtLocalX(ev->x - ev->el.x);
    gTrim.dragBand = TrimBand::None;
    gTrim.dragSample = -1;
    if (idx < 0) {
        return;
    }
    float dy = gTrim.samples[idx].dy;
    float rel = dy > 0 ? (ev->y - ev->el.y) / dy : -1;
    float frac = 0;
    TrimBand band = TrimBandAtRel(rel, &frac);
    if (band == TrimBand::None) {
        return;
    }
    gTrim.dragBand = band;
    gTrim.dragSample = idx;
    if (band == TrimBand::Top) {
        SetBands(frac, gTrim.trimBottom);
    } else {
        SetBands(gTrim.trimTop, frac);
    }
    gp::Notify(cx);
}

// the Windows backend does not set MouseMoveEvent::pressed; the window knows
void TrimView::OnAreaMove(TrimView*, gp::Ctx* cx, const gp::MouseMoveEvent* ev) {
    bool pressed = ev->pressed || (cx->win && cx->win->mouseDown && cx->win->pressedButton == gp::MouseButton::Left);
    if (!pressed) {
        gTrim.dragBand = TrimBand::None;
        return;
    }
    if (gTrim.dragBand == TrimBand::None || gTrim.dragSample < 0) {
        return;
    }
    float dy = gTrim.samples[gTrim.dragSample].dy;
    if (dy <= 0) {
        return;
    }
    float rel = std::clamp((ev->y - ev->el.y) / dy, 0.0f, 1.0f);
    if (gTrim.dragBand == TrimBand::Top) {
        SetBands(rel, gTrim.trimBottom);
    } else {
        SetBands(gTrim.trimTop, 1.0f - rel);
    }
    gp::Notify(cx);
}

static void PaintSamples(gp::PaintCtx* ctx, gp::El* e, void*) {
    gp::Bounds b = e->Bounds();
    gp::Rgba scrim{0x1e, 0x1c, 0x1a, 150};
    gp::Rgba line = ToGpui(ThemeWindowLinkColor());
    gp::Rgba edge = ToGpui(ThemeEdgeColor());
    for (int i = 0; i < gTrim.nSamples; i++) {
        TrimSampleNg& s = gTrim.samples[i];
        gp::Bounds r{b.x + SampleX(i), b.y, s.dx, s.dy};
        if (!s.img) {
            s.img = RenderImageFromPixmap(ctx->pa, s.px);
        }
        if (s.img) {
            gp::RenderImageDraw(ctx, s.img, r, r, 0, 0, false);
        }
        float topDy = (float)(int)(s.dy * gTrim.trimTop + 0.5f);
        float botDy = (float)(int)(s.dy * gTrim.trimBottom + 0.5f);
        if (topDy > 0) {
            gp::CanvasFillRect(ctx, r.x, r.y, r.w, topDy, scrim);
            gp::CanvasFillRect(ctx, r.x, r.y + topDy - 1, r.w, 2, line);
        }
        if (botDy > 0) {
            gp::CanvasFillRect(ctx, r.x, r.y + r.h - botDy, r.w, botDy, scrim);
            gp::CanvasFillRect(ctx, r.x, r.y + r.h - botDy - 1, r.w, 2, line);
        }
        gp::CanvasStrokeRound(ctx, r.x + 0.5f, r.y + 0.5f, r.w - 1, r.h - 1, 0, 1, edge);
    }
}

static gp::El* SummaryEl(gp::Ctx* cx) {
    Str s;
    if (gTrim.trimTop <= 0.0f && gTrim.trimBottom <= 0.0f) {
        s = Tr("Nothing is trimmed");
    } else {
        s = fmt(Tr("Cutting %d%% from the top and %d%% from the bottom of every page").s,
                (int)(gTrim.trimTop * 100.0f + 0.5f), (int)(gTrim.trimBottom * 100.0f + 0.5f));
    }
    return gp::TextEl(cx->a, GpuiDup(cx->a, RtlPercentagesTemp(s)))
        ->Font(kToolDlgTextFontPx)
        ->Fg(ToGpui(ThemeWindowTextColor()));
}

static gp::El* TrimDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gTrim.visible || gTrim.win != win) {
        return nullptr;
    }
    if (gTrimTw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gTrimView.IsValid()) {
        gTrimView = gp::EntityNewState<TrimView>(cx->app);
    }
    gp::Listener onOk = gp::ListenTo(gTrimView, &TrimView::OnOk);
    gp::Listener onCancel = gp::ListenTo(gTrimView, &TrimView::OnCancel);
    DlgSetDefault(cx, onOk);
    Color colMuted = ThemeWindowDarkerTextColor();

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(
        gp::Div(cx->a)
            ->PadX(kToolDlgPadDx)
            ->PadY(kToolDlgFilesPadDy)
            ->Shrink0()
            ->Child(
                gp::TextEl(cx->a, ToGpui(Tr("Drag in the top or bottom of a page to set what is cut from every page")))
                    ->Font(kToolDlgTextFontPx)
                    ->Fg(ToGpui(colMuted))));

    // the samples, then a label under each
    gp::El* area = gp::Div(cx->a)
                       ->Id(GStrL("trim-area"))
                       ->W(gTrim.areaDx)
                       ->H(gTrim.areaDy)
                       ->Shrink0()
                       ->Cursor(gp::CursorKind::ResizeUpDown)
                       ->PathClick(GStrL("trim-area"))
                       ->OnMouseDown(gp::ListenTo(gTrimView, &TrimView::OnAreaDown))
                       ->OnMouseMove(gp::ListenTo(gTrimView, &TrimView::OnAreaMove));
    area->customPaint = &PaintSamples;
    gp::El* labels = gp::Div(cx->a)->FlexRow()->W(gTrim.areaDx)->H(kTrimLabelDy)->Shrink0()->JustifyCenter();
    labels->Gap(kTrimGapDx);
    for (int i = 0; i < gTrim.nSamples; i++) {
        labels->Child(gp::Div(cx->a)
                          ->W(gTrim.samples[i].dx)
                          ->Shrink0()
                          ->TextCenter()
                          ->Child(gp::TextEl(cx->a, GpuiDup(cx->a, fmt(Tr("Page %d").s, gTrim.samples[i].pageNo)))
                                      ->Font(kToolDlgMetaFontPx)
                                      ->Fg(ToGpui(colMuted))));
    }
    gp::El* areaCol = gp::Div(cx->a)->FlexCol()->Shrink0();
    areaCol->Child(area);
    areaCol->Child(labels);
    col->Child(gp::Div(cx->a)->PadX(kToolDlgPadDx)->PadY(kToolDlgFilesPadDy)->Shrink0()->Child(areaCol));
    col->Child(gp::Div(cx->a)->PadX(kToolDlgPadDx)->Shrink0()->Child(SummaryEl(cx)));

    gp::El* buttons = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(kToolDlgGapDx)->Shrink0();
    buttons->Child(gpc::Button::New(cx, GStrL("trim-suggest"))
                       ->Label(ToGpui(Tr("Suggest")))
                       ->Outline()
                       ->WithSize(gp::UiSize::Small)
                       ->OnClick(gp::ListenTo(gTrimView, &TrimView::OnSuggest))
                       ->IntoEl());
    buttons->Child(gpc::Button::New(cx, GStrL("trim-clear"))
                       ->Label(ToGpui(Tr("Clear")))
                       ->Outline()
                       ->WithSize(gp::UiSize::Small)
                       ->OnClick(gp::ListenTo(gTrimView, &TrimView::OnClear))
                       ->IntoEl());
    col->Child(gp::Div(cx->a)->PadX(kToolDlgPadDx)->PadY(kToolDlgFilesPadDy)->Shrink0()->Child(buttons));
    col->Child(DlgFooter(cx, Tr("OK"), onOk, onCancel));
    return DlgToolContent(cx, col, TrimDlgTitle(), gTrim.areaDx + 2 * kToolDlgPadDx, onCancel);
}

bool ShowTrimHeadersFootersDialog(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded() || !win->AsFixed() || gTrim.visible) {
        return false;
    }
    gTrim.win = win;
    gTrim.dm = win->AsFixed();
    gTrim.trimTop = gTrim.dm->GetManualTrimTop();
    gTrim.trimBottom = gTrim.dm->GetManualTrimBottom();
    if (!gTrim.dm->HasManualTrim()) {
        Suggest();
    }
    RenderSamples();
    gTrim.dragBand = TrimBand::None;
    gTrim.dragSample = -1;
    gTrim.visible = true;
    DialogsTrackFrameDialog([] { return gTrim.visible; }, [] { return gTrim.win; }, CloseTrimDialog);
    DlgWindowSpec spec;
    spec.name = "trim";
    spec.title = TrimDlgTitle;
    spec.modal = true;
    spec.build = TrimDialogBuild;
    spec.close = CloseTrimDialog;
    spec.clientDx = gTrim.areaDx + 2 * kToolDlgPadDx;
    gTrimTw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
    return true;
}

TempStr TrimDialogTestResultTemp(Str op, Str a, Str b, int* exitCodeOut) {
    *exitCodeOut = 2;
    if (str::Eq(op, StrL("state"))) {
        *exitCodeOut = 0;
        if (!gTrim.visible) {
            return fmt("OK open=0 top=0 bottom=0 samples=0\n");
        }
        return fmt("OK open=1 top=%g bottom=%g samples=%d\n", (double)gTrim.trimTop, (double)gTrim.trimBottom,
                   gTrim.nSamples);
    }
    if (!gTrim.visible) {
        return fmt("NOTREADY no-dialog\n");
    }
    *exitCodeOut = 0;
    if (str::Eq(op, StrL("set"))) {
        SetBands((float)atof(CStrTemp(a)), (float)atof(CStrTemp(b)));
    } else if (str::Eq(op, StrL("suggest"))) {
        Suggest();
    } else if (str::Eq(op, StrL("clear"))) {
        SetBands(0, 0);
    } else if (str::Eq(op, StrL("ok"))) {
        Apply();
    } else if (str::Eq(op, StrL("cancel"))) {
        CloseTrimDialog();
    } else {
        *exitCodeOut = 2;
        return fmt("ERROR unknown op '%s'\n", op);
    }
    return fmt("OK top=%g bottom=%g\n", (double)gTrim.trimTop, (double)gTrim.trimBottom);
}
