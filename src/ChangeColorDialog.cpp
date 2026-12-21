/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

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
#include "gui/win/TabsCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "Annotation.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "FileHistory.h"
#include "Tabs.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "DarkMode.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"
#include "ChangeColorDialogCommon.h"

// HSV picker, hex edit, swatches and Cancel/OK. Used for Change Background
// Color and, when colorsArgs is set, as the generic color picker
// (ShowChangeColorsDialog).
//
//   [ hue / value area                            ]
//   Opacity:  ------o------  255     (with an opacity only)
//   RGB:      #f2f2f2____  [preview]
//   [] [] [] [] ...                  presets, then custom colors
//   ---------------------------------------------- hairline
//   (o) This file   ( ) For all PDF, DjVu and XPS files   (the background only)
//   Remove                           [Cancel] [OK]
constexpr int kColorDlgDx = 420;
constexpr int kColorAreaDy = 150;
constexpr int kColorRgbChars = 10;
constexpr int kColorSwatchGap = 6;
struct ChangeColorWnd : WindowBase {
    ~ChangeColorWnd() override;

    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    Str filePath;
    // non-null: generic color picker mode, owned
    ChangeColorsArgs* colorsArgs = nullptr;
    // the picked color carries an opacity byte the user can change
    bool withOpacity = false;
    bool isCbx = false;
    bool isImage = false;
    bool isEbook = false;

    Color currentColor = 0;
    bool isCheckered = false;
    u8 opacity = 0xff;
    Color customColors[kMaxCustomColors]{};
    // how many of customColors are defined; the swatch at this index is the
    // single empty slot for defining the next color
    int nCustom = 0;
    bool customColorsChanged = false;
    int selectedCustomIdx = -1;
    bool previewSelected = true;
    bool updatingEdit = false;

    Pixmap* hsvPx = nullptr;
    VirtCustom* colorArea = nullptr;
    VirtText* labelRgb = nullptr;
    Edit* editRgb = nullptr;
    VirtCustom* swatchPreview = nullptr;
    VirtCustom* swatchPreset[kNumPresets]{};
    VirtCustom* swatchCustom[kMaxCustomColors]{};
    ILayout* swatchRow2 = nullptr;
    ILayout* opacityRow = nullptr;
    VirtText* opacityLabel = nullptr;
    VirtSlider* opacitySlider = nullptr;
    VirtText* opacityValue = nullptr;
    Checkbox* radioThisFile = nullptr;
    Checkbox* radioAllFiles = nullptr;
    // the radios' section and the hairline over it, hidden with them
    ILayout* radiosBox = nullptr;
    VirtLine* radiosLine = nullptr;
    VirtButton* btnRemove = nullptr;
    VirtButton* btnCancel = nullptr;
    VirtButton* btnOk = nullptr;

    bool Create(MainWindow* win);
    void SetTargetBackground(MainWindow* win);
    void SetTargetColors(ChangeColorsArgs* args);
    void ClassifyTab(WindowTab* tab);
    void LoadCurrentColor();
    void LoadColors();
    void SaveCustomColorsIfChanged();
    void UpdateEditFromColor();
    bool TryParseEdit();
    void SelectPreview();
    void SelectCustom(int idx);
    void InvalidateSwatches();
    void UpdateSwatchVis();
    void UpdateRemoveBtn();
    void UpdateOpacityVis();
    void UpdateOpacityValue();
    void SyncOpacityFromColor();
    void OnOpacityChanged();
    void SetCustomColor(int idx, Color);
    void RemoveCustom(int idx);
    void PickFromArea(Point ptLocal);
    void OnAreaMouse(VirtMouseEvent* ev);
    void OnSwatchClick(VirtMouseEvent* ev);
    void OnSwatchContext(VirtMouseEvent* ev);
    void OnEditChanged();
    void Relayout();
    void RelayoutRadios();

    void OnRemove(VirtMouseEvent* ev = nullptr);
    void OnCancel(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
    void Finish(CloseAction);
    void NotifyColorsArgs(CloseAction);
    void ApplyBackground();
    WindowTab* TargetTab();
};

static ChangeColorWnd* gChangeColorWnd = nullptr;

ChangeColorWnd::~ChangeColorWnd() {
    // a window destroyed without going through Finish() still owes the caller a reply
    NotifyColorsArgs(CloseAction::Cancel);
    str::Free(filePath);
    FreePixmap(hsvPx);
}

static void ClearChangeColorWnd() {
    gChangeColorWnd = nullptr;
}

static Pixmap* MakeHsvPixmap(int w, int h) {
    Pixmap* px = AllocPixmap(w, h, PixmapFormat::BGRA8, false);
    if (!px) {
        return nullptr;
    }
    for (int y = 0; y < h; y++) {
        float val = 1.0f - ((float)y / (float)h);
        u8* row = px->data + ((size_t)y * (size_t)px->stride);
        for (int x = 0; x < w; x++) {
            float hue = (float)x / (float)w * 360.0f;
            u8 r, g, b;
            HsvToRgb(hue, 1.0f, val, r, g, b);
            row[(size_t)x * 4] = b;
            row[(x * 4) + 1] = g;
            row[(x * 4) + 2] = r;
            row[(x * 4) + 3] = 255;
        }
    }
    return px;
}

static void PaintCheckerboard(Gfx* gfx, Rect rc, Color light, Color dark) {
    constexpr int kCheckerSize = 8;
    for (int cy = 0; cy < rc.dy; cy += kCheckerSize) {
        for (int cx = 0; cx < rc.dx; cx += kCheckerSize) {
            int cellW = kCheckerSize;
            if (cellW > rc.dx - cx) {
                cellW = rc.dx - cx;
            }
            int cellH = kCheckerSize;
            if (cellH > rc.dy - cy) {
                cellH = rc.dy - cy;
            }
            bool isDark = ((cx / kCheckerSize) + (cy / kCheckerSize)) % 2 != 0;
            gfx->FillRect({rc.x + cx, rc.y + cy, cellW, cellH}, isDark ? dark : light);
        }
    }
}

void ChangeColorWnd::LoadColors() {
    Vec<Color> colors;
    if (colorsArgs) {
        colors = colorsArgs->colors;
    } else if (gSettings) {
        ParseColorList(gSettings->customColors, colors, kMaxCustomColors);
    }
    nCustom = 0;
    customColorsChanged = false;
    for (Color col : colors) {
        if (nCustom >= kMaxCustomColors) {
            break;
        }
        customColors[nCustom++] = col;
    }
}

void ChangeColorWnd::SaveCustomColorsIfChanged() {
    if (!customColorsChanged) {
        return;
    }
    Vec<Color> colors;
    for (int i = 0; i < nCustom; i++) {
        VecAppend(colors, customColors[i]);
    }
    SaveCustomColors(colors);
}

void ChangeColorWnd::InvalidateSwatches() {
    if (swatchPreview) {
        swatchPreview->Invalidate();
    }
    for (VirtCustom* sw : swatchCustom) {
        if (sw) {
            sw->Invalidate();
        }
    }
}

// only the defined colors plus a single empty slot are shown
void ChangeColorWnd::UpdateSwatchVis() {
    int nVisible = nCustom < kMaxCustomColors ? nCustom + 1 : kMaxCustomColors;
    for (int i = 0; i < kMaxCustomColors; i++) {
        if (swatchCustom[i]) {
            swatchCustom[i]->SetIsVisible(i < nVisible);
        }
    }
    if (swatchRow2) {
        bool show = nVisible > kCustomInRow1;
        swatchRow2->SetVisibility(show ? Visibility::Visible : Visibility::Collapse);
    }
    UpdateRemoveBtn();
    Relayout();
}

void ChangeColorWnd::UpdateRemoveBtn() {
    if (!btnRemove) {
        return;
    }
    SetDlgButtonEnabled(btnRemove, DlgButtonStyle::Ghost, selectedCustomIdx >= 0 && selectedCustomIdx < nCustom);
}

// Visibility on the row only takes it out of the layout, so the controls in it
// are hidden as well
void ChangeColorWnd::UpdateOpacityVis() {
    if (!opacityRow) {
        return;
    }
    Visibility vis = withOpacity ? Visibility::Visible : Visibility::Collapse;
    opacityRow->SetVisibility(vis);
    opacityLabel->SetVisibility(vis);
    opacitySlider->SetVisibility(vis);
    opacityValue->SetVisibility(vis);
}

void ChangeColorWnd::UpdateOpacityValue() {
    if (!opacityValue) {
        return;
    }
    opacityValue->SetText(fmt("%d", (int)opacity));
    if (hwnd && layout) {
        DoLayout();
        HwndInvalidate(hwnd);
    }
}

void ChangeColorWnd::SyncOpacityFromColor() {
    if (!withOpacity) {
        return;
    }
    opacity = isCheckered ? 0xff : OpacityOf(currentColor);
    if (opacitySlider) {
        opacitySlider->SetValue(opacity, false);
    }
    UpdateOpacityValue();
}

void ChangeColorWnd::OnOpacityChanged() {
    if (!opacitySlider) {
        return;
    }
    opacity = (u8)limitValue(opacitySlider->value, 0, 255);
    if (!isCheckered) {
        currentColor = WithAlpha(currentColor, opacity);
        UpdateEditFromColor();
    }
    UpdateOpacityValue();
}

// setting a color on the empty slot defines it, which opens a new empty slot
void ChangeColorWnd::SetCustomColor(int idx, Color col) {
    if (idx < 0 || idx >= kMaxCustomColors) {
        return;
    }
    customColors[idx] = col;
    customColorsChanged = true;
    if (idx < nCustom) {
        return;
    }
    nCustom = idx + 1;
    UpdateSwatchVis();
}

void ChangeColorWnd::RemoveCustom(int idx) {
    if (idx < 0 || idx >= nCustom) {
        return;
    }
    for (int i = idx; i < nCustom - 1; i++) {
        customColors[i] = customColors[i + 1];
    }
    nCustom--;
    customColorsChanged = true;
    SelectPreview();
    UpdateSwatchVis();
}

void ChangeColorWnd::SelectPreview() {
    selectedCustomIdx = -1;
    previewSelected = true;
    UpdateRemoveBtn();
    InvalidateSwatches();
}

void ChangeColorWnd::SelectCustom(int idx) {
    selectedCustomIdx = idx;
    previewSelected = false;
    UpdateRemoveBtn();
    InvalidateSwatches();
}

void ChangeColorWnd::UpdateEditFromColor() {
    updatingEdit = true;
    if (editRgb) {
        if (isCheckered) {
            editRgb->SetText(colorsArgs ? StrL("unset") : StrL("checkered"));
        } else {
            editRgb->SetText(SerializeColorTemp(currentColor));
        }
    }
    updatingEdit = false;
    if (selectedCustomIdx >= 0 && !isCheckered) {
        SetCustomColor(selectedCustomIdx, currentColor);
    }
    InvalidateSwatches();
}

bool ChangeColorWnd::TryParseEdit() {
    if (!editRgb) {
        return false;
    }
    TempStr text = editRgb->GetTextTemp();
    if (len(text) == 0 || !text.s[0]) {
        return false;
    }
    ParsedColor parsed;
    ParseColor(parsed, text);
    if (!parsed.parsedOk) {
        return false;
    }
    if (parsed.col == kColorUnset) {
        isCheckered = true;
    } else {
        isCheckered = false;
        currentColor = parsed.col;
    }
    return true;
}

void ChangeColorWnd::OnEditChanged() {
    if (updatingEdit) {
        return;
    }
    if (!TryParseEdit()) {
        return;
    }
    SyncOpacityFromColor();
    if (selectedCustomIdx >= 0 && !isCheckered) {
        SetCustomColor(selectedCustomIdx, currentColor);
    }
    InvalidateSwatches();
}

void ChangeColorWnd::PickFromArea(Point ptLocal) {
    if (!colorArea) {
        return;
    }
    Size sz = colorArea->bounds.Size();
    int x = ptLocal.x - 1;
    int y = ptLocal.y - 1;
    int dx = sz.dx - 2;
    int dy = sz.dy - 2;
    if (dx <= 0 || dy <= 0) {
        return;
    }
    x = ClampI(x, 0, dx - 1);
    y = ClampI(y, 0, dy - 1);
    float hue = (float)x / (float)dx * 360.0f;
    float val = 1.0f - ((float)y / (float)dy);
    u8 cr, cg, cb;
    HsvToRgb(hue, 1.0f, val, cr, cg, cb);
    isCheckered = false;
    currentColor = withOpacity ? MkRgba(cr, cg, cb, opacity) : MkRgb(cr, cg, cb);
    UpdateEditFromColor();
}

void ChangeColorWnd::OnAreaMouse(VirtMouseEvent* ev) {
    Point local = ev->pt;
    if (colorArea) {
        Rect b = colorArea->BoundsInWindow();
        local = {ev->ptWindow.x - b.x, ev->ptWindow.y - b.y};
    }
    PickFromArea(local);
    ev->didHandle = true;
}

static void OnAreaMouseMove(ChangeColorWnd* wnd, VirtMouseEvent* ev) {
    if (wnd->colorArea && wnd->colorArea->HasFlag(vwfPressed)) {
        wnd->OnAreaMouse(ev);
    }
}

void ChangeColorWnd::OnSwatchClick(VirtMouseEvent* ev) {
    VirtCtrl* hit = ev->hit;
    if (!hit) {
        return;
    }
    int id = hit->id;
    if (id == kIdPreview) {
        SelectPreview();
        ev->didHandle = true;
        return;
    }
    if (id >= kIdPreset0 && id < kIdPreset0 + kNumPresets) {
        Color col = kBgPresetColors[id - kIdPreset0];
        if (col == kColorUnset) {
            isCheckered = true;
        } else {
            isCheckered = false;
            currentColor = col;
        }
        SelectPreview();
        SyncOpacityFromColor();
        UpdateEditFromColor();
        ev->didHandle = true;
        return;
    }
    if (id >= kIdCustom0 && id < kIdCustom0 + kMaxCustomColors) {
        int idx = id - kIdCustom0;
        if (idx > nCustom) {
            return;
        }
        if (selectedCustomIdx == idx) {
            SelectPreview();
        } else {
            SelectCustom(idx);
            if (idx < nCustom) {
                isCheckered = false;
                currentColor = customColors[idx];
                SyncOpacityFromColor();
                UpdateEditFromColor();
            }
        }
        ev->didHandle = true;
    }
}

void ChangeColorWnd::OnSwatchContext(VirtMouseEvent* ev) {
    VirtCtrl* hit = ev->hit;
    if (!hit) {
        return;
    }
    int id = hit->id;
    if (id < kIdCustom0 || id >= kIdCustom0 + kMaxCustomColors) {
        return;
    }
    int idx = id - kIdCustom0;
    if (idx >= nCustom) {
        return;
    }
    RemoveCustom(idx);
    ev->didHandle = true;
}

static void PaintColorArea(ChangeColorWnd* wnd, VirtPaintCtx* ctx) {
    Rect r = ctx->content;
    if (r.dx < 4 || r.dy < 4) {
        return;
    }
    Rect inner = r;
    inner.Inflate(-1, -1);
    if (!wnd->hsvPx || wnd->hsvPx->width != inner.dx || wnd->hsvPx->height != inner.dy) {
        FreePixmap(wnd->hsvPx);
        wnd->hsvPx = MakeHsvPixmap(inner.dx, inner.dy);
    }
    if (wnd->hsvPx) {
        ctx->gfx->DrawPixmap(wnd->hsvPx, inner);
    }
    ctx->gfx->DrawRect(r, ThemeEdgeColor());
}

static void PaintSwatch(VirtCustom* sw, VirtPaintCtx* ctx) {
    auto* wnd = (ChangeColorWnd*)sw->userData;
    if (!wnd) {
        return;
    }
    Rect rc = ctx->content;
    bool selected = false;
    bool checkered = false;
    Color col = 0;
    bool empty = false;
    int id = sw->id;
    if (id == kIdPreview) {
        selected = wnd->previewSelected;
        checkered = wnd->isCheckered;
        col = wnd->currentColor;
    } else if (id >= kIdPreset0 && id < kIdPreset0 + kNumPresets) {
        col = kBgPresetColors[id - kIdPreset0];
        checkered = (col == kColorUnset);
    } else if (id >= kIdCustom0 && id < kIdCustom0 + kMaxCustomColors) {
        int idx = id - kIdCustom0;
        selected = (idx == wnd->selectedCustomIdx);
        if (idx < wnd->nCustom) {
            col = wnd->customColors[idx];
        } else {
            empty = true;
        }
    }

    bool win11 = ThemeIsWin11();
    if (selected) {
        if (win11) {
            ctx->gfx->FillRoundedRect(rc, DpiScale(4), ThemeHotEdgeColor());
            int inf = DpiScale(3);
            rc.Inflate(-inf, -inf);
        } else {
            ctx->gfx->FillRect(rc, GetSysColor(COLOR_HIGHLIGHT));
            rc.Inflate(-3, -3);
        }
    }
    if (empty) {
        if (win11) {
            Color edge = VirtCardStrokeColor(ThemeWindowControlBackgroundColor());
            ctx->gfx->FillRoundedRect(rc, DpiScale(3), DlgSectionBgColor(), edge);
            Rect xr = rc;
            int xi = DpiScale(3);
            xr.Inflate(-xi, -xi);
            if (xr.dx > 2 && xr.dy > 2) {
                ctx->gfx->DrawLineAA({xr.x, xr.y}, {xr.Right() - 1, xr.Bottom() - 1}, edge);
                ctx->gfx->DrawLineAA({xr.Right() - 1, xr.y}, {xr.x, xr.Bottom() - 1}, edge);
            }
        } else {
            ctx->gfx->FillRect(rc, DlgSectionBgColor());
            Color edge = ThemeEdgeColor();
            ctx->gfx->DrawRect(rc, edge);
            ctx->gfx->DrawLineAA({rc.x, rc.y}, {rc.x + rc.dx - 1, rc.y + rc.dy - 1}, edge);
            ctx->gfx->DrawLineAA({rc.x + rc.dx - 1, rc.y}, {rc.x, rc.y + rc.dy - 1}, edge);
        }
        return;
    }
    if (checkered) {
        PaintCheckerboard(ctx->gfx, rc, kColWhite, kColCheckerDark);
    } else {
        u8 a = GetAlpha(col);
        bool blend = wnd->withOpacity && a != 0 && a != 0xff;
        if (blend) {
            // show the color over a checkerboard, so opacity is visible
            PaintCheckerboard(ctx->gfx, rc, BlendOver(col, kColWhite, a), BlendOver(col, kColCheckerDark, a));
        } else if (win11) {
            Color border = !selected ? VirtCardStrokeColor(ThemeWindowControlBackgroundColor()) : kColorTransparent;
            ctx->gfx->FillRoundedRect(rc, DpiScale(3), col & 0xffffff, border);
        } else {
            ctx->gfx->FillRect(rc, col & 0xffffff);
        }
    }
    if (sw->HasFlag(vwfFocused) && id >= kIdPreset0 && id < kIdPreset0 + kNumPresets) {
        if (win11) {
            if (!sw->root || !sw->root->focusByMouse) {
                GfxPaintWinUIFocusRing(ctx->gfx, ctx->content, DpiScale(4),
                                       IsLightColor(ThemeWindowControlBackgroundColor()));
            }
        } else {
            ctx->gfx->DrawFocusRect(ctx->content);
        }
    }
}

// hands the picked color and the edited set of colors back to the caller
void ChangeColorWnd::NotifyColorsArgs(CloseAction action) {
    if (!colorsArgs) {
        return;
    }
    ChangeColorsArgs* args = colorsArgs;
    colorsArgs = nullptr;
    VecClear(args->colors);
    for (int i = 0; i < nCustom; i++) {
        VecAppend(args->colors, customColors[i]);
    }
    args->color = isCheckered ? kColorUnset : currentColor;
    args->didSelect = (action == CloseAction::Select);
    args->colorsChanged = customColorsChanged;
    args->onClose.Call(args);
    delete args;
}

void ChangeColorWnd::Finish(CloseAction action) {
    if (colorsArgs) {
        NotifyColorsArgs(action);
    } else {
        SaveCustomColorsIfChanged();
        if (action == CloseAction::Select) {
            ApplyBackground();
        }
    }
    ScheduleDelete();
}

void ChangeColorWnd::OnRemove(VirtMouseEvent*) {
    RemoveCustom(selectedCustomIdx);
}

void ChangeColorWnd::OnCancel(VirtMouseEvent*) {
    Finish(CloseAction::Cancel);
}

WindowTab* ChangeColorWnd::TargetTab() {
    return FindTabInWindow(filePath, win);
}

void ChangeColorWnd::ApplyBackground() {
    WindowTab* t = TargetTab();
    if (!t || !t->ctrl) {
        return;
    }
    Str colorStr;
    if (isCheckered) {
        colorStr = StrL("checkered");
    } else {
        colorStr = SerializeColorTemp(currentColor);
    }
    Color newColor = isCheckered ? kColorUnset : currentColor;
    bool applyToAll = radioAllFiles && radioAllFiles->IsChecked();

    if (applyToAll) {
        if (isCbx) {
            SetColorText(gSettings->comicBookUI.windowBgCol, colorStr);
        } else if (isImage) {
            SetColorText(gSettings->imageUI.windowBgCol, colorStr);
        } else if (isEbook) {
            SetColorText(gSettings->eBookUI.windowBgCol, colorStr);
        } else {
            SetColorText(gSettings->fixedPageUI.windowBgCol, colorStr);
        }
        FileState* fs = FileHistoryFindByPath(t->filePath);
        if (fs) {
            SetColorText(fs->bgCol, StrL(""));
        }
        t->bgColor = kColorUnset;
        t->bgColorCheckered = false;
    } else {
        FileState* fs = FileHistoryFindByPath(t->filePath);
        if (fs) {
            SetColorText(fs->bgCol, colorStr);
        }
        t->bgColor = newColor;
        t->bgColorCheckered = isCheckered;
    }
    ScheduleSaveSettings();
    HwndInvalidate(win->hwndCanvas, true);
}

void ChangeColorWnd::OnOk(VirtMouseEvent*) {
    TryParseEdit();
    Finish(CloseAction::Select);
}

static void OnClose(WindowBase::CloseEvent* /*ev*/) {
    if (gChangeColorWnd) {
        gChangeColorWnd->OnCancel();
    }
}

static void OnDestroy(WindowBase::DestroyEvent* /*ev*/) {
    if (gChangeColorWnd) {
        gChangeColorWnd->ScheduleDelete();
    }
}

static void SwatchClicked(ChangeColorWnd* wnd, VirtMouseEvent* ev) {
    wnd->OnSwatchClick(ev);
}

static void SwatchContext(ChangeColorWnd* wnd, VirtMouseEvent* ev) {
    wnd->OnSwatchContext(ev);
}

void ChangeColorWnd::ClassifyTab(WindowTab* t) {
    isCbx = false;
    isImage = false;
    isEbook = false;
    if (!t) {
        return;
    }
    auto* engine = t->GetEngine();
    if (!engine) {
        return;
    }
    isImage = engine->isImageCollection;
    isCbx = engine->kind == kindEngineComicBooks;
    isEbook = engine->isReflowable;
}

void ChangeColorWnd::LoadCurrentColor() {
    if (colorsArgs) {
        currentColor = colorsArgs->color;
        isCheckered = (currentColor == kColorUnset);
        if (isCheckered) {
            currentColor = ThemeControlBackgroundColor();
        }
        return;
    }
    WindowTab* t = tab;
    if (!t) {
        currentColor = kColWhite;
        isCheckered = false;
        return;
    }
    if (t->bgColorCheckered) {
        currentColor = kColorUnset;
        isCheckered = true;
        return;
    }
    if (t->bgColor != kColorUnset) {
        currentColor = t->bgColor;
        isCheckered = false;
        return;
    }
    ParsedColor* bgOverride = nullptr;
    if (isCbx) {
        bgOverride = GetPrefsColor(gSettings->comicBookUI.windowBgCol);
    } else if (isImage) {
        bgOverride = GetPrefsColor(gSettings->imageUI.windowBgCol);
    } else if (isEbook) {
        bgOverride = GetPrefsColor(gSettings->eBookUI.windowBgCol);
    } else {
        bgOverride = GetPrefsColor(gSettings->fixedPageUI.windowBgCol);
    }
    if (bgOverride && bgOverride->parsedOk) {
        currentColor = bgOverride->col;
        isCheckered = (bgOverride->col == kColorUnset);
        return;
    }
    Color bg;
    ThemeDocumentColors(bg);
    currentColor = bg;
    isCheckered = false;
}

void ChangeColorWnd::Relayout() {
    if (!hwnd || !layout) {
        return;
    }
    LayoutAndSizeToContent(layout, DpiScale(kColorDlgDx), 0, hwnd);
    DoLayout();
}

void ChangeColorWnd::RelayoutRadios() {
    bool show = !colorsArgs;
    Visibility vis = show ? Visibility::Visible : Visibility::Collapse;
    if (radioThisFile) {
        radioThisFile->SetVisibility(vis);
    }
    if (radioAllFiles) {
        radioAllFiles->SetVisibility(vis);
    }
    if (radiosBox) {
        radiosBox->SetVisibility(vis);
        radiosLine->SetVisibility(vis);
    }
    if (show && radioAllFiles) {
        Str label = Tr("For all &PDF, DjVu and XPS files");
        if (isCbx) {
            label = Tr("For all &comic books");
        } else if (isImage) {
            label = Tr("For all &images");
        } else if (isEbook) {
            label = Tr("For all &ebooks");
        }
        radioAllFiles->SetText(label);
        radioThisFile->SetIsChecked(true);
        radioAllFiles->SetIsChecked(false);
    }
}

void ChangeColorWnd::SetTargetBackground(MainWindow* mainWin) {
    NotifyColorsArgs(CloseAction::Cancel);
    withOpacity = false;
    win = mainWin;
    tab = (IsMainWindowValidAndNotClosing(win) && win->CurrentTab() && win->CurrentTab()->ctrl) ? win->CurrentTab()
                                                                                                : nullptr;
    str::ReplaceWithCopy(&filePath, tab ? tab->filePath : Str{});
    ClassifyTab(tab);
    LoadCurrentColor();
    selectedCustomIdx = -1;
    previewSelected = true;
    if (hwnd) {
        HwndSetText(hwnd, Tr("Change Background Color"));
        btnOk->SetText(Tr("OK"));
        RelayoutRadios();
        LoadColors();
        UpdateSwatchVis();
        UpdateOpacityVis();
        SyncOpacityFromColor();
        UpdateEditFromColor();
        Relayout();
        UpdateTheme();
    }
}

void ChangeColorWnd::SetTargetColors(ChangeColorsArgs* args) {
    NotifyColorsArgs(CloseAction::Cancel);
    colorsArgs = args;
    withOpacity = args->withOpacity;
    win = args->win;
    tab = nullptr;
    str::ReplaceWithCopy(&filePath, Str{});
    ClassifyTab(nullptr);
    LoadCurrentColor();
    selectedCustomIdx = -1;
    previewSelected = true;
    if (hwnd) {
        HwndSetText(hwnd, args->title);
        btnOk->SetText(Tr("Select"));
        RelayoutRadios();
        LoadColors();
        UpdateSwatchVis();
        UpdateOpacityVis();
        SyncOpacityFromColor();
        UpdateEditFromColor();
        Relayout();
        UpdateTheme();
    }
}

static VirtCustom* MakeSwatch(ChangeColorWnd* wnd, int id, Size sz, bool contextMenu) {
    auto* c = new VirtCustom();
    c->idealSize = sz;
    c->id = id;
    c->userData = (uintptr_t)wnd;
    c->SetFlag(vwfFocusable, true);
    c->cursor = CursorId::Hand;
    c->onPaint = MkFunc1(PaintSwatch, c);
    c->onClick = MkFunc1(SwatchClicked, wnd);
    if (contextMenu) {
        c->onContextMenu = MkFunc1(SwatchContext, wnd);
    }
    return c;
}

// HBox::gap, not spacers, so that hiding a swatch doesn't leave a hole
static HBox* SwatchRow(VirtCustom** items, int n, int gap) {
    auto* row = new HBox();
    row->alignMain = MainAxisAlign::MainStart;
    row->alignCross = CrossAxisAlign::CrossCenter;
    row->gap = gap;
    for (int i = 0; i < n; i++) {
        row->AddChild(items[i]);
    }
    return row;
}

bool ChangeColorWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    Color colMuted = ThemeWindowDarkerTextColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    SetFont(fontText);
    bool isRtl = IsUIRtl();
    // owned by the main window, so it can't end up behind it
    if (!CreateToolDialog(this, mainWin ? mainWin->hwndFrame : nullptr,
                          colorsArgs ? colorsArgs->title : Tr("Change Background Color"), fontText, colTxt, colBg)) {
        return false;
    }
    LoadColors();

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    auto* picker = new VBox();
    picker->alignCross = CrossAxisAlign::Stretch;

    {
        auto* c = new VirtCustom();
        c->idealSize = {0, DpiScale(kColorAreaDy)};
        c->SetFlag(vwfCapturesMouse, true);
        c->cursor = CursorId::Cross;
        c->onPaint = MkFunc1(PaintColorArea, this);
        c->onMouseDown = MkMethod1<ChangeColorWnd, VirtMouseEvent*, &ChangeColorWnd::OnAreaMouse>(this);
        c->onMouseMove = MkFunc1(OnAreaMouseMove, this);
        colorArea = c;
        picker->AddChild(new Padding(c, DpiScaledInsets(kToolDlgFilesPadDy, 0)));
    }

    // the opacity, then the color as text with its preview; labels in a column
    Vec<VirtText*> labels;
    {
        HBox* row = NewDlgFieldRow();
        opacityLabel = NewDlgLabel(Tr("Opacity:"), fontText, colMuted, kToolDlgRowDy);
        VecAppend(labels, opacityLabel);
        row->AddChild(opacityLabel);
        auto* sl = new VirtSlider();
        sl->minVal = 0;
        sl->maxVal = 255;
        sl->value = opacity;
        sl->onValueChanged = MkMethod0<ChangeColorWnd, &ChangeColorWnd::OnOpacityChanged>(this);
        opacitySlider = sl;
        row->AddChild(sl, 1);
        opacityValue = NewVirtText({.s = StrL("255"), .font = fontText, .textColor = colMuted, .isRtl = isRtl});
        row->AddChild(opacityValue);
        opacityRow = row;
        picker->AddChild(row);
    }
    {
        HBox* row = NewDlgFieldRow();
        labelRgb = NewDlgLabel(Tr("RGB:"), fontText, colMuted, kToolDlgRowDy);
        VecAppend(labels, labelRgb);
        row->AddChild(labelRgb);
        editRgb = NewDlgEdit(hwnd, fontText, {}, kColorRgbChars);
        editRgb->onTextChanged = MkMethod0<ChangeColorWnd, &ChangeColorWnd::OnEditChanged>(this);
        row->AddChild(NewDlgUnderlined(editRgb));
        Size previewSz{DpiScale(42), DpiScale(20)};
        swatchPreview = MakeSwatch(this, kIdPreview, previewSz, false);
        row->AddChild(swatchPreview);
        picker->AddChild(row);
    }
    AlignDlgLabels(labels);

    Size swSz{DpiScale(36), DpiScale(22)};
    int gap = DpiScale(kColorSwatchGap);
    const int kInRow1 = kNumPresets + kCustomInRow1;
    VirtCustom* row1[kInRow1]{};
    for (int i = 0; i < kNumPresets; i++) {
        swatchPreset[i] = MakeSwatch(this, kIdPreset0 + i, swSz, false);
        row1[i] = swatchPreset[i];
    }
    for (int i = 0; i < kCustomInRow1; i++) {
        swatchCustom[i] = MakeSwatch(this, kIdCustom0 + i, swSz, true);
        row1[kNumPresets + i] = swatchCustom[i];
    }
    picker->AddChild(new Padding(SwatchRow(row1, kInRow1, gap), DpiScaledInsets(kToolDlgFilesPadDy, 0, 0, 0)));

    const int kInRow2 = kMaxCustomColors - kCustomInRow1;
    VirtCustom* row2[kInRow2]{};
    for (int i = 0; i < kInRow2; i++) {
        swatchCustom[kCustomInRow1 + i] = MakeSwatch(this, kIdCustom0 + kCustomInRow1 + i, swSz, true);
        row2[i] = swatchCustom[kCustomInRow1 + i];
    }
    swatchRow2 = new Padding(SwatchRow(row2, kInRow2, gap), DpiScaledInsets(gap, 0, 0, 0));
    picker->AddChild(swatchRow2);
    vbox->AddChild(NewDlgSection(picker));

    // this file or every file of its kind
    {
        radioThisFile = NewDlgRadio(hwnd, Tr("&This file"), fontText, true, true);
        radioAllFiles = NewDlgRadio(hwnd, Tr("For all &PDF, DjVu and XPS files"), fontText, false, false);
        HBox* row = NewDlgFieldRow();
        row->AddChild(radioThisFile);
        row->AddChild(radioAllFiles);
        radiosLine = NewDlgSectionLine();
        vbox->AddChild(radiosLine);
        radiosBox = NewDlgSection(row);
        vbox->AddChild(radiosBox);
    }

    btnRemove = NewDlgButton(hwnd, Tr("Remove"), fontText, DlgButtonStyle::Ghost, false);
    btnRemove->onClick = MkMethod1<ChangeColorWnd, VirtMouseEvent*, &ChangeColorWnd::OnRemove>(this);
    btnCancel = NewDlgButton(hwnd, Tr("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<ChangeColorWnd, VirtMouseEvent*, &ChangeColorWnd::OnCancel>(this);
    btnOk = NewDlgButton(hwnd, colorsArgs ? Tr("Select") : Tr("OK"), fontText, DlgButtonStyle::Filled, true);
    btnOk->onClick = MkMethod1<ChangeColorWnd, VirtMouseEvent*, &ChangeColorWnd::OnOk>(this);
    vbox->AddChild(NewDlgFooter(btnCancel, btnOk, btnRemove));
    layout = vbox;

    RelayoutRadios();
    UpdateSwatchVis();
    UpdateOpacityVis();
    SyncOpacityFromColor();
    UpdateEditFromColor();

    SizeToLayout(this, layout, DpiScale(kColorDlgDx), 0, win ? win->hwndFrame : nullptr);
    UpdateTheme();

    SetIsVisible(true);
    EditSetFocus(editRgb);
    EditSelectAll(editRgb);
    return true;
}

void ShowChangeBackgroundColorDialog(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->CurrentTab() || !win->CurrentTab()->ctrl) {
        return;
    }
    if (gChangeColorWnd) {
        gChangeColorWnd->SetTargetBackground(win);
        HwndSetFocus(gChangeColorWnd->hwnd);
        EditSetFocus(gChangeColorWnd->editRgb);
        EditSelectAll(gChangeColorWnd->editRgb);
        return;
    }
    auto* wnd = new ChangeColorWnd();
    wnd->SetTargetBackground(win);
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(ClearChangeColorWnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->SetFont(GetAppFont());
    bool ok = wnd->Create(win);
    if (!ok) {
        delete wnd;
        return;
    }
    gChangeColorWnd = wnd;
}

void ShowChangeColorsDialog(ChangeColorsArgs* args) {
    if (!IsMainWindowValidAndNotClosing(args->win)) {
        delete args;
        return;
    }
    if (gChangeColorWnd) {
        gChangeColorWnd->SetTargetColors(args);
        HwndSetFocus(gChangeColorWnd->hwnd);
        EditSetFocus(gChangeColorWnd->editRgb);
        EditSelectAll(gChangeColorWnd->editRgb);
        return;
    }
    auto* wnd = new ChangeColorWnd();
    wnd->SetTargetColors(args);
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(ClearChangeColorWnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->SetFont(GetAppFont());
    bool ok = wnd->Create(args->win);
    if (!ok) {
        delete wnd;
        return;
    }
    gChangeColorWnd = wnd;
}

void TabColorPicked(TabColorTarget* target, ChangeColorsArgs* args) {
    if (args->colorsChanged) {
        SaveCustomColors(args->colors);
    }
    WindowTab* tab = FindTabByFilePath(target->filePath, target->win);
    bool tabValid = IsMainWindowValidAndNotClosing(target->win) && tab && tab->win == target->win && tab->ctrl;
    if (args->didSelect && tabValid) {
        tab->tabColor = args->color;
        SetTabInfoColor(tab);
        FileState* fs = FileHistoryFindByPath(tab->filePath);
        if (fs) {
            bool isUnset = (args->color == kColorUnset);
            SetColorText(fs->tabCol, isUnset ? StrL("") : SerializeColorTemp(args->color));
        }
        ScheduleSaveSettings();
        if (target->win->tabsCtrl) {
            target->win->tabsCtrl->ScheduleRepaint();
        }
    }
    str::Free(target->filePath);
    delete target;
}
