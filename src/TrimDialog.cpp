/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates), without
// its magnifier and band animation.
//
//   Drag in the top or bottom of a page ...
//   [page] [page] [page] [page]      <- the bands shaded on every one
//   Top 8%, bottom 6%
//   [Suggest] [Clear]                       [Cancel] [OK]

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"
#include "base/Pixmap.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "EngineBase.h"
#include "DocController.h"
#include "DisplayModel.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "DarkMode.h"
#include "SumatraDialogs.h"
#include "SumatraControlCommon.h"
#include "shared/PdfToolsCommon.h"
#include "TrimDialogCommon.h"
#include "TrimDialog.h"

struct TrimSample {
    int pageNo = 0;
    Pixmap* px = nullptr;
    Rect rect; // where it was last painted, window client coords
};

struct TrimWnd : WindowBase {
    ~TrimWnd() override;

    MainWindow* win = nullptr;
    DisplayModel* dm = nullptr;
    Vec<TrimSample> samples;
    float trimTop = 0;
    float trimBottom = 0;

    VirtCustom* area = nullptr;
    VirtText* caption = nullptr;
    VirtText* summary = nullptr;
    VirtButton* btnSuggest = nullptr;
    VirtButton* btnClear = nullptr;
    VirtButton* btnCancel = nullptr;
    VirtButton* btnOk = nullptr;
    PlatformFont* fontText = nullptr;
    PlatformFont* fontMeta = nullptr;

    bool dragging = false;
    TrimBand dragBand = TrimBand::None;
    int dragSample = -1;
    int labelDy = 0;
    int sampleGap = 0;

    bool Create(MainWindow* win);
    void RenderSamples();
    void FreeSamples();
    void Paint(VirtPaintCtx* ctx);
    void OnLanguageChanged() override {
        caption->SetText(Tr("Drag in the top or bottom of a page to set what is cut from every page"));
        UpdateSummary();
    }
    void UpdateSummary();
    void SetBands(float top, float bottom);
    bool ModelStillValid();

    void OnAreaDown(VirtMouseEvent* ev);
    void OnAreaMove(VirtMouseEvent* ev);
    void OnAreaUp(VirtMouseEvent* ev);
    void OnSuggest(VirtMouseEvent* ev = nullptr);
    void OnClear(VirtMouseEvent* ev = nullptr);
    void OnCancel(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
};

static TrimWnd* gTrimWnd = nullptr;
// false as soon as OK / Cancel is pressed; the window itself is deleted later
static bool gTrimOpen = false;
// what OK left for ShowTrimHeadersFootersDialog, which runs after the loop
static bool gTrimApplied = false;
static float gTrimResultTop = 0;
static float gTrimResultBottom = 0;

TrimWnd::~TrimWnd() {
    FreeSamples();
}

void TrimWnd::FreeSamples() {
    for (TrimSample& s : samples) {
        FreePixmap(s.px);
        s.px = nullptr;
    }
    VecReset(samples);
}

// small renders: the dialog only needs to show where a header ends
void TrimWnd::RenderSamples() {
    FreeSamples();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (!engine) {
        return;
    }
    int pages[kTrimMaxSamples];
    int n = TrimSamplePages(engine->PageCount(), pages);
    int wantDy = DpiScale(kTrimSampleDy);
    for (int i = 0; i < n; i++) {
        RectF media = engine->PageMediabox(pages[i]);
        if (media.dx <= 0 || media.dy <= 0) {
            continue;
        }
        RenderPageArgs args(pages[i], (float)wantDy / media.dy, 0);
        Pixmap* px = engine->RenderPage(args);
        if (!px) {
            continue;
        }
        TrimSample s;
        s.pageNo = pages[i];
        s.px = px;
        VecAppend(samples, s);
    }
}

void TrimWnd::UpdateSummary() {
    if (!summary) {
        return;
    }
    Str s;
    if (trimTop <= 0.0f && trimBottom <= 0.0f) {
        s = Tr("Nothing is trimmed");
    } else {
        s = fmt(Tr("Cutting %d%% from the top and %d%% from the bottom of every page").s,
                (int)(trimTop * 100.0f + 0.5f), (int)(trimBottom * 100.0f + 0.5f));
    }
    summary->SetText(RtlPercentagesTemp(s));
}

void TrimWnd::SetBands(float top, float bottom) {
    trimTop = TrimClampFrac(top);
    trimBottom = TrimClampFrac(bottom);
    UpdateSummary();
    if (hwnd) {
        HwndInvalidate(hwnd, false);
    }
}

void TrimWnd::Paint(VirtPaintCtx* ctx) {
    Gfx* gfx = ctx->gfx;
    Rect r = ctx->content;
    int total = 0;
    for (TrimSample& s : samples) {
        total += s.px->width;
    }
    if (len(samples) > 1) {
        total += (len(samples) - 1) * sampleGap;
    }
    int x = r.x + (r.dx - total) / 2;
    Color scrim = MkRgb(0x1e, 0x1c, 0x1a);
    Color line = ThemeWindowLinkColor();
    int lineDy = std::max(2, DpiScale(2));
    for (TrimSample& s : samples) {
        s.rect = Rect{x, r.y, s.px->width, s.px->height};
        gfx->DrawPixmap(s.px, s.rect);
        int topDy = (int)((float)s.rect.dy * trimTop + 0.5f);
        int botDy = (int)((float)s.rect.dy * trimBottom + 0.5f);
        if (topDy > 0) {
            Rect band{s.rect.x, s.rect.y, s.rect.dx, topDy};
            gfx->FillRects(&band, 1, scrim, 150);
            gfx->FillRect(Rect{s.rect.x, s.rect.y + topDy - lineDy / 2, s.rect.dx, lineDy}, line);
        }
        if (botDy > 0) {
            Rect band{s.rect.x, s.rect.y + s.rect.dy - botDy, s.rect.dx, botDy};
            gfx->FillRects(&band, 1, scrim, 150);
            gfx->FillRect(Rect{s.rect.x, band.y - lineDy / 2, s.rect.dx, lineDy}, line);
        }
        gfx->DrawRect(s.rect, ThemeEdgeColor());
        Rect lbl{s.rect.x, s.rect.y + s.rect.dy + DpiScale(2), s.rect.dx, labelDy};
        gfx->DrawText(fmt(Tr("Page %d").s, s.pageNo), lbl, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX, fontMeta,
                      ThemeWindowDarkerTextColor());
        x += s.px->width + sampleGap;
    }
}

static void PaintTrimArea(TrimWnd* wnd, VirtPaintCtx* ctx) {
    wnd->Paint(ctx);
}

// the sample whose columns hold x, or -1
static int SampleColumnAt(TrimWnd* wnd, int x) {
    for (int i = 0; i < len(wnd->samples); i++) {
        const Rect& r = wnd->samples[i].rect;
        if (x >= r.x && x < r.x + r.dx) {
            return i;
        }
    }
    return -1;
}

void TrimWnd::OnAreaDown(VirtMouseEvent* ev) {
    ev->didHandle = true;
    int idx = SampleColumnAt(this, ev->ptWindow.x);
    if (idx < 0) {
        return;
    }
    const Rect& r = samples[idx].rect;
    if (r.dy <= 0) {
        return;
    }
    float rel = (float)(ev->ptWindow.y - r.y) / (float)r.dy;
    float frac = 0;
    TrimBand band = TrimBandAtRel(rel, &frac);
    if (band == TrimBand::None) {
        return;
    }
    dragging = true;
    dragBand = band;
    dragSample = idx;
    if (band == TrimBand::Top) {
        SetBands(frac, trimBottom);
    } else {
        SetBands(trimTop, frac);
    }
}

void TrimWnd::OnAreaMove(VirtMouseEvent* ev) {
    if (!dragging || dragSample < 0 || dragSample >= len(samples)) {
        return;
    }
    const Rect& r = samples[dragSample].rect;
    if (r.dy <= 0) {
        return;
    }
    float rel = std::clamp((float)(ev->ptWindow.y - r.y) / (float)r.dy, 0.0f, 1.0f);
    if (dragBand == TrimBand::Top) {
        SetBands(rel, trimBottom);
    } else {
        SetBands(trimTop, 1.0f - rel);
    }
    ev->didHandle = true;
}

void TrimWnd::OnAreaUp(VirtMouseEvent* ev) {
    dragging = false;
    dragBand = TrimBand::None;
    ev->didHandle = true;
}

// the document can be reloaded or its tab closed while the dialog is up, which
// frees the model: check before every use
bool TrimWnd::ModelStillValid() {
    return IsMainWindowValidAndNotClosing(win) && dm && win->AsFixed() == dm;
}

void TrimWnd::OnSuggest(VirtMouseEvent*) {
    if (!ModelStillValid()) {
        dm = nullptr;
        OnCancel();
        return;
    }
    float top = 0;
    float bottom = 0;
    dm->SuggestHeaderFooterTrim(&top, &bottom);
    SetBands(top, bottom);
}

void TrimWnd::OnClear(VirtMouseEvent*) {
    SetBands(0, 0);
}

void TrimWnd::OnCancel(VirtMouseEvent*) {
    gTrimOpen = false;
    gTrimApplied = false;
    ScheduleDelete();
}

void TrimWnd::OnOk(VirtMouseEvent*) {
    gTrimOpen = false;
    gTrimApplied = true;
    gTrimResultTop = trimTop;
    gTrimResultBottom = trimBottom;
    ScheduleDelete();
}

static void ClearTrimWnd(TrimWnd* wnd) {
    if (gTrimWnd == wnd) {
        gTrimWnd = nullptr;
        gTrimOpen = false;
    }
}

static void OnTrimClose(WindowBase::CloseEvent*) {
    if (gTrimWnd) {
        gTrimWnd->OnCancel();
    }
}

static void OnTrimDestroy(WindowBase::DestroyEvent*) {
    if (gTrimWnd) {
        gTrimWnd->ScheduleDelete();
    }
}

bool TrimWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    dm = win->AsFixed();
    if (!dm) {
        return false;
    }
    trimTop = dm->GetManualTrimTop();
    trimBottom = dm->GetManualTrimBottom();
    if (!dm->HasManualTrim()) {
        float top = 0;
        float bottom = 0;
        dm->SuggestHeaderFooterTrim(&top, &bottom);
        trimTop = top;
        trimBottom = bottom;
    }

    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    Color colMuted = ThemeWindowDarkerTextColor();
    fontText = DlgUiFont(kToolDlgTextFontPx);
    fontMeta = DlgUiFont(kToolDlgMetaFontPx);
    SetFont(fontText);
    if (!CreateToolDialog(this, win->hwndFrame, TrD("Trim Headers and Footers"), fontText, colTxt, colBg)) {
        return false;
    }
    RenderSamples();
    sampleGap = DpiScale(12);
    labelDy = DpiScale(kToolDlgMetaFontPx + 8);

    int areaDx = 0;
    int areaDy = 0;
    for (TrimSample& s : samples) {
        areaDx += s.px->width;
        areaDy = std::max(areaDy, s.px->height);
    }
    if (len(samples) > 1) {
        areaDx += (len(samples) - 1) * sampleGap;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;

    caption = NewVirtText({.s = Tr("Drag in the top or bottom of a page to set what is cut from every page"),
                           .font = fontText,
                           .textColor = colMuted,
                           .isRtl = IsUIRtl()});
    vbox->AddChild(new Padding(caption, DpiScaledInsets(kToolDlgFilesPadDy, kToolDlgPadDx)));

    area = new VirtCustom();
    area->idealSize = {areaDx, areaDy + labelDy + DpiScale(2)};
    area->SetFlag(vwfCapturesMouse, true);
    area->cursor = CursorId::SizeNS;
    area->onPaint = MkFunc1(PaintTrimArea, this);
    area->onMouseDown = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnAreaDown>(this);
    area->onMouseMove = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnAreaMove>(this);
    area->onMouseUp = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnAreaUp>(this);
    vbox->AddChild(new Padding(area, DpiScaledInsets(kToolDlgFilesPadDy, kToolDlgPadDx)));

    summary = NewVirtText({.s = StrL(" "), .font = fontText, .textColor = colTxt, .isRtl = IsUIRtl()});
    vbox->AddChild(new Padding(summary, DpiScaledInsets(0, kToolDlgPadDx)));
    UpdateSummary();

    HBox* row = NewDlgRow();
    btnSuggest = NewDlgButton(hwnd, TrD("Suggest"), fontText, DlgButtonStyle::Outline, false);
    btnSuggest->onClick = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnSuggest>(this);
    row->AddChild(btnSuggest);
    btnClear = NewDlgButton(hwnd, TrD("Clear"), fontText, DlgButtonStyle::Outline, false);
    btnClear->onClick = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnClear>(this);
    row->AddChild(btnClear);
    vbox->AddChild(new Padding(row, DpiScaledInsets(kToolDlgFilesPadDy, kToolDlgPadDx)));

    btnCancel = NewDlgButton(hwnd, TrD("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnCancel>(this);
    btnOk = NewDlgButton(hwnd, TrD("OK"), fontText, DlgButtonStyle::Filled, true);
    btnOk->onClick = MkMethod1<TrimWnd, VirtMouseEvent*, &TrimWnd::OnOk>(this);
    vbox->AddChild(NewDlgFooter(btnCancel, btnOk));
    layout = vbox;

    SizeToLayout(this, layout, areaDx + 2 * DpiScale(kToolDlgPadDx), 0, win->hwndFrame);
    UpdateTheme();
    SetIsVisible(true);
    return true;
}

bool ShowTrimHeadersFootersDialog(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded() || !win->AsFixed() || gTrimWnd) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    auto* wnd = new TrimWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0<TrimWnd>(ClearTrimWnd, wnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnTrimClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnTrimDestroy);
    wnd->SetFont(GetAppFont());
    if (!wnd->Create(win)) {
        delete wnd;
        return false;
    }
    gTrimWnd = wnd;
    gTrimOpen = true;
    gTrimApplied = false;
    RunModalWindow(wnd->hwnd, win->hwndFrame);
    gTrimOpen = false;

    // the document can be reloaded or closed while the dialog is up: only
    // apply to the model it was opened for
    if (!gTrimApplied || !IsMainWindowValidAndNotClosing(win) || win->AsFixed() != dm) {
        return false;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetManualTrim(gTrimResultTop, gTrimResultBottom);
    dm->SetScrollState(state);
    return true;
}

TempStr TrimDialogTestResultTemp(Str op, Str a, Str b, int* exitCodeOut) {
    *exitCodeOut = 2;
    TrimWnd* wnd = gTrimOpen ? gTrimWnd : nullptr;
    if (str::Eq(op, StrL("state"))) {
        *exitCodeOut = 0;
        if (!wnd) {
            return fmt("OK open=0 top=0 bottom=0 samples=0\n");
        }
        return fmt("OK open=1 top=%g bottom=%g samples=%d\n", (double)wnd->trimTop, (double)wnd->trimBottom,
                   len(wnd->samples));
    }
    if (!wnd) {
        return fmt("NOTREADY no-dialog\n");
    }
    *exitCodeOut = 0;
    if (str::Eq(op, StrL("set"))) {
        wnd->SetBands((float)atof(CStrTemp(a)), (float)atof(CStrTemp(b)));
    } else if (str::Eq(op, StrL("suggest"))) {
        wnd->OnSuggest();
    } else if (str::Eq(op, StrL("clear"))) {
        wnd->OnClear();
    } else if (str::Eq(op, StrL("ok"))) {
        wnd->OnOk();
    } else if (str::Eq(op, StrL("cancel"))) {
        wnd->OnCancel();
    } else {
        *exitCodeOut = 2;
        return fmt("ERROR unknown op '%s'\n", op);
    }
    return fmt("OK top=%g bottom=%g\n", (double)wnd->trimTop, (double)wnd->trimBottom);
}
