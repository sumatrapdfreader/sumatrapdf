/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "SumatraConfig.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Commands.h"
#include "Translations.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayMode.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "Notifications.h"
#include "Menu.h"
#include "Toolbar.h"
#include "Theme.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "Selection.h"
#include "SumatraPDF.h"
#include "ReadAloud.h"
#include "ReadAloudBarCommon.h"
#include "SumatraLog.h"

// Read-aloud, top to bottom:
//   1. text-to-speech backend: in shared/ReadAloud_win.cpp
//   2. mapping the spoken text back to page positions, for highlighting
//   3. the playback bar shown over the canvas
//   4. the session: what to read, chunking it, the menus that start it

// ---------------- 2. spoken text -> page positions (highlight) ----------------

void ReadAloudHighlightTimerStart(MainWindow* win) {
    if (!win || !win->hwndCanvas) {
        return;
    }
    SetTimer(win->hwndCanvas, kReadAloudHighlightTimerID, kReadAloudHighlightDelayInMs, nullptr);
}

void ReadAloudHighlightTimerStop(MainWindow* win) {
    if (!win || !win->hwndCanvas) {
        return;
    }
    KillTimer(win->hwndCanvas, kReadAloudHighlightTimerID);
}

void PaintReadAloudHighlight(MainWindow* win, Gfx* gfx) {
    Vec<Rect> narrationRects;
    if (ReadAloudNarrationRects(win, narrationRects)) {
        if (len(narrationRects) > 0) {
            gfx->FillRects(narrationRects.els, len(narrationRects),
                           GetPrefsColor(gSettings->readAloudSentenceColor)->col);
        }
        return;
    }
    if (!TtsIsSpeaking()) {
        gReadAloudPaintLogState = 0;
        return;
    }
    if (!win) {
        return;
    }

    WindowTab* tab = GetReadAloudSourceTab();
    if (!tab || tab->win != win) {
        ReadAloudPaintLogOnce(1, StrL("PaintHighlight: no matching source tab"));
        return;
    }

    ReadAloudHighlightMap* map = tab->readAloudHighlight;
    if (!map || !map->locs || map->len <= 0) {
        ReadAloudPaintLogOnce(2, StrL("PaintHighlight: no highlight map"));
        return;
    }

    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        ReadAloudPaintLogOnce(3, StrL("PaintHighlight: tab is not a fixed-layout document"));
        return;
    }

    int wordStartAbs = 0;
    int wordEndAbs = 0;
    if (!ReadAloudGetCurrentWordAbsRange(tab, &wordStartAbs, &wordEndAbs)) {
        if (gReadAloudPaintLogState != 4) {
            gReadAloudPaintLogState = 4;
            dbgtts("PaintHighlight: no spoken position (textLen=%d)\n", len(tab->readAloudText));
        }
        return;
    }

    if (wordStartAbs < 0 || wordStartAbs >= map->len) {
        ReadAloudPaintLogOnce(5, StrL("PaintHighlight: wordStartAbs out of range"));
        return;
    }
    wordEndAbs = std::min(wordEndAbs, map->len);
    if (wordEndAbs <= wordStartAbs) {
        ReadAloudPaintLogOnce(6, StrL("PaintHighlight: empty word range"));
        return;
    }

    Color sentenceCol = GetPrefsColor(gSettings->readAloudSentenceColor)->col;
    Color wordCol = GetPrefsColor(gSettings->readAloudWordColor)->col;
    int minThick = DpiScale(2);

    Vec<Rect> sentenceRects;
    int sentStartAbs = 0;
    int sentEndAbs = 0;
    if (ReadAloudGetSentenceAbsRange(tab, wordStartAbs, wordEndAbs, &sentStartAbs, &sentEndAbs)) {
        ReadAloudAppendUnderlines(dm, win->canvasRc, map, sentStartAbs, sentEndAbs, minThick, 10, sentenceRects);
    }
    if (len(sentenceRects) > 0) {
        gfx->FillRects(sentenceRects.els, len(sentenceRects), sentenceCol);
    }

    Vec<Rect> wordRects;
    ReadAloudAppendUnderlines(dm, win->canvasRc, map, wordStartAbs, wordEndAbs, DpiScale(3), 7, wordRects);
    if (len(wordRects) == 0) {
        ReadAloudPaintLogOnce(7, StrL("PaintHighlight: no screen rects for current word"));
        return;
    }
    gfx->FillRects(wordRects.els, len(wordRects), wordCol);
}

// ---------------- 3. playback bar ----------------

struct ReadAloudPlaybackBar : WindowBase {
    ReadAloudPlaybackBar() = default;
    ~ReadAloudPlaybackBar() override = default;

    HWND Create(HWND parentCanvas);
    void SetSession(WindowTab* tab);
    void BuildLayout();
    void SyncLabels();
    void SyncColors();
    void SyncPopupChrome();
    void UpdateTheme() override;
    void UpdateLayout(bool forceLayout = false);
    void OnPaint(WindowBase::PaintEvent* ev);

    WindowTab* sessionTab = nullptr;
    HWND hwndCanvas = nullptr;
    VirtButton* btnPause = nullptr;
    VirtButton* btnStop = nullptr;
    VirtSlider* speedSlider = nullptr;
    VirtText* speedLabel = nullptr;
    VirtText* status = nullptr;
    bool showResume = false;
    int lastPopupWin11 = -1;
    COLORREF lastPopupBorder = 0;
    int lastX = 0;
    int lastY = 0;
    int lastDx = 0;
    int lastDy = 0;
    Func1List<MainWindow*> onWindowMoved;
};

constexpr int kBtnPadX = 10;
constexpr int kBtnPadY = 3;

static void OnPauseClicked(ReadAloudPlaybackBar* bar, VirtMouseEvent*) {
    dbgtts("bar pause-click speaking=%d resume=%d\n", (int)TtsIsSpeaking(), (int)bar->showResume);
    ReadAloudPlaybackPauseOrResume();
    bar->UpdateLayout(true);
    HwndRepaintNow(bar->hwnd);
}

static void OnStopClicked(ReadAloudPlaybackBar*, VirtMouseEvent*) {
    dbgtts("bar stop-click\n");
    ReadAloudPlaybackStop();
}

static void SyncSpeedLabel(ReadAloudPlaybackBar* bar) {
    int idx = bar->speedSlider ? bar->speedSlider->value : ReadAloudClosestSpeedIdx();
    bar->speedLabel->SetText(ReadAloudSpeedLabelTemp(ReadAloudSpeedAt(idx)));
}

static void RelayoutVisiblePlaybackBars() {
    for (MainWindow* win : gWindows) {
        ReadAloudPlaybackBar* bar = win->readAloudPlaybackBar;
        if (!bar || !bar->hwnd || !HwndIsVisible(bar->hwnd)) {
            continue;
        }
        bar->UpdateLayout(true);
        HwndInvalidate(bar->hwnd);
    }
}

static void OnSpeedSliderDrag(ReadAloudPlaybackBar* bar) {
    SyncSpeedLabel(bar);
    // "1x" vs "1.25x": the label's width changes, so relayout or it paints
    // over the status text until the window is resized
    bar->UpdateLayout(true);
}

static void OnSpeedSliderCommit(ReadAloudPlaybackBar* bar) {
    ReadAloudSetSpeedIdx(bar->speedSlider->value);
}

static void OnSpeedSliderTooltip(ReadAloudPlaybackBar* bar, VirtTooltipEvent* ev) {
    int idx = bar->speedSlider->ValueFromLocalX(ev->ptLocal.x);
    ev->tip = ReadAloudSpeedLabelTemp(ReadAloudSpeedAt(idx));
}

static void OnBarWndProc(WindowBase::WndProcEvent* ev) {
    UINT msg = ev->msg;
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) {
        int x = GET_X_LPARAM(ev->lparam);
        int y = GET_Y_LPARAM(ev->lparam);
        dbgtts("bar-mouse msg=0x%x x=%d y=%d\n", (int)msg, x, y);
    }
}

HWND ReadAloudPlaybackBar::Create(HWND parentCanvas) {
    onPaint = MkMethod1<ReadAloudPlaybackBar, WindowBase::PaintEvent*, &ReadAloudPlaybackBar::OnPaint>(this);
    onWndProc = MkFunc1Void(OnBarWndProc);
    hwndCanvas = parentCanvas;
    CreateCustomArgs args;
    // Owned popup, not a canvas child: WebView2 fills the canvas and steals
    // clicks from sibling HWNDs (issue #6031). Same pattern as the overlay
    // scrollbar / find bar.
    args.owner = GetAncestor(parentCanvas, GA_ROOT);
    args.style = WS_POPUP;
    args.exStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    args.font = GetAppBiggerFont();
    args.visible = false;
    args.isRtl = IsUIRtl();
    CreateCustom(args);
    if (hwnd) {
        BuildLayout();
        SyncPopupChrome();
        SyncColors();
    }
    return hwnd;
}

// [Pause] [Stop] [slider] [1.5x] [status…]. The HWND is WS_EX_LAYOUTRTL, but we
// paint into a DoubleBuffer DC that is not mirrored, so HBox.rtl (not GDI's
// flip) is what reverses the row.
void ReadAloudPlaybackBar::BuildLayout() {
    PlatformFont* pf = font;
    int gap = DpiScale(kBtnGap);
    int padX = DpiScale(kBarPadX);
    int padY = DpiScale(kBarPadY);
    int btnPadX = DpiScale(kBtnPadX);
    int btnPadY = DpiScale(kBtnPadY);
    Insets btnPad{btnPadY, btnPadX, btnPadY, btnPadX};

    btnPause = new VirtButton({}, pf);
    btnPause->textPadding = btnPad;
    btnPause->flags &= ~vwfFocusable;
    btnPause->flags |= vwfCapturesMouse;
    btnPause->onClick = MkFunc1(OnPauseClicked, this);

    btnStop = new VirtButton(Tr("Stop"), pf);
    btnStop->textPadding = btnPad;
    btnStop->flags &= ~vwfFocusable;
    btnStop->flags |= vwfCapturesMouse;
    btnStop->onClick = MkFunc1(OnStopClicked, this);

    speedSlider = new VirtSlider();
    speedSlider->minVal = 0;
    speedSlider->maxVal = std::max(ReadAloudSpeedCount() - 1, 0);
    speedSlider->value = ReadAloudClosestSpeedIdx();
    speedSlider->onValueChanged = MkFunc0(OnSpeedSliderDrag, this);
    speedSlider->onValueCommitted = MkFunc0(OnSpeedSliderCommit, this);
    speedSlider->onGetTooltip = MkFunc1(OnSpeedSliderTooltip, this);

    speedLabel = NewVirtText({
        .font = pf,
        .isRtl = IsUIRtl(),
    });

    status = NewVirtText({
        .font = pf,
        .isRtl = IsUIRtl(),
        .ellipsis = true,
    });

    auto* row = new HBox();
    row->alignCross = CrossAxisAlign::CrossCenter;
    row->rtl = IsUIRtl();
    row->AddChild(btnPause);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(btnStop);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(speedSlider);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(speedLabel);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(status, 1);
    layout = new Padding(row, Insets{padY, padX, padY, padX});
}

void ReadAloudPlaybackBar::SyncLabels() {
    showResume = sessionTab && CanContinueReadAloud(sessionTab) && !ReadAloudIsPlaying();
    btnPause->SetText(showResume ? Tr("Resume") : Tr("Pause"));
    if (!speedSlider->IsAdjusting()) {
        speedSlider->SetValue(ReadAloudClosestSpeedIdx(), false);
        SyncSpeedLabel(this);
    }
    status->SetText(ReadAloudPlaybackBarTextTemp(sessionTab));
}

void ReadAloudPlaybackBar::SyncPopupChrome() {
    if (!hwnd) {
        return;
    }
    int win11 = ThemeIsWin11() ? 1 : 0;
    COLORREF border = win11 ? (COLORREF)Win11FlyoutBorderColor() : 0;
    if (win11 != lastPopupWin11 || (win11 && border != lastPopupBorder)) {
        lastPopupWin11 = win11;
        lastPopupBorder = border;
        HwndSetRoundedPopup(hwnd, win11 != 0, border);
    }
}

void ReadAloudPlaybackBar::UpdateTheme() {
    WindowBase::UpdateTheme();
    SyncPopupChrome();
    SyncColors();
    HwndInvalidate(hwnd);
}

void ReadAloudPlaybackBar::SyncColors() {
    Color colBg = ThemeIsWin11() ? Win11FlyoutBgColor() : ThemeNotificationsBackgroundColor();
    Color colTxt = ThemeNotificationsTextColor();
    int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
    if (ThemeIsWin11()) {
        VirtButton* btns[] = {btnPause, btnStop};
        for (VirtButton* b : btns) {
            SetVirtButtonStyle(b, VirtButtonStyle::Outline);
            b->cornerRadius = DpiScaleByDpi(dpi, 4);
        }
        speedSlider->SetColor(kColSliderTrack, kColorUnset);
        speedSlider->SetColor(kColSliderFill, kColorUnset);
        speedSlider->SetColor(kColSliderThumb, kColorUnset);
        speedSlider->SetColor(kColSliderThumbHover, kColorUnset);
        speedLabel->SetColor(kColText, colTxt);
        status->SetColor(kColText, ThemeWindowDarkerTextColor());
        return;
    }
    Color colBorder = kColGray;
    Color colBtnBg = AccentColor(colBg, 8, -8);
    Color colBtnHover = AccentColor(colBg, 16, -16);
    VirtButton* btns[] = {btnPause, btnStop};
    for (VirtButton* b : btns) {
        b->cornerRadius = 0;
        b->SetColor(kColBtnBg, colBtnBg);
        b->SetColor(kColBtnBgHover, colBtnHover);
        b->SetColor(kColBtnBorder, colBorder);
        b->SetColor(kColBtnText, colTxt);
    }
    Color thumb = colTxt;
    speedSlider->SetColor(kColSliderTrack, AccentColor(colBg, 28, -28));
    speedSlider->SetColor(kColSliderFill, thumb);
    speedSlider->SetColor(kColSliderThumb, thumb);
    speedSlider->SetColor(kColSliderThumbHover, AccentColor(thumb, 18, -18));
    speedLabel->SetColor(kColText, colTxt);
    status->SetColor(kColText, colTxt);
}

void ReadAloudPlaybackBar::SetSession(WindowTab* tab) {
    sessionTab = tab;
    if (!tab || !hwnd) {
        return;
    }

    UpdateLayout();
    if (!HwndIsVisible(hwnd)) {
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    HwndInvalidate(hwnd);
}

void ReadAloudPlaybackBar::UpdateLayout(bool forceLayout) {
    if (!hwnd || !layout || !hwndCanvas) {
        return;
    }

    SyncLabels();
    SyncPopupChrome();

    Rect canvas = HwndMapLtrClientRectToScreen(hwndCanvas, HwndClientRect(hwndCanvas));
    int margin = DpiScale(kBarMargin);
    int barDx = std::max(canvas.dx - (2 * margin), 0);
    int barDy = lastDy;
    if (forceLayout || barDy <= 0 || barDx != lastDx) {
        barDy = layout->Layout(ExpandInf()).dy;
    }

    int x = canvas.x + margin;
    int y = canvas.y + canvas.dy - barDy - margin;
    if (y < canvas.y + margin) {
        y = canvas.y + margin;
    }

    bool samePos = (x == lastX && y == lastY && barDx == lastDx && barDy == lastDy);
    lastX = x;
    lastY = y;
    lastDx = barDx;
    lastDy = barDy;
    if (!samePos) {
        dbgtts("bar-move x=%d y=%d %dx%d\n", x, y, barDx, barDy);
        SetWindowPos(hwnd, HWND_TOP, x, y, barDx, barDy, SWP_NOACTIVATE);
    }
    if (!samePos || forceLayout) {
        dbgtts("bar-layout force=%d samePos=%d\n", (int)forceLayout, (int)samePos);
        DoLayout({barDx, barDy});
    }
}

void ReadAloudPlaybackBar::OnPaint(WindowBase::PaintEvent* ev) {
    SyncColors();
    if (ThemeIsWin11()) {
        PaintBorderedBar(this, ev->hdc, Win11FlyoutBgColor(), kColorTransparent);
        return;
    }
    PaintBorderedBar(this, ev->hdc, ThemeNotificationsBackgroundColor(), kColGray);
}

static void ReadAloudPlaybackBarOnWindowMoved(ReadAloudPlaybackBar* bar, MainWindow*) {
    RelayoutIfVisible(bar);
}

ReadAloudPlaybackBar* ReadAloudPlaybackBarEnsure(MainWindow* win) {
    if (!win || !win->hwndCanvas) {
        return nullptr;
    }
    if (!win->readAloudPlaybackBar) {
        auto* bar = new ReadAloudPlaybackBar();
        bar->Create(win->hwndCanvas);
        bar->onWindowMoved = MkFunc1(ReadAloudPlaybackBarOnWindowMoved, bar);
        win->RegisterOnWindowMoved(&bar->onWindowMoved);
        win->readAloudPlaybackBar = bar;
    }
    return win->readAloudPlaybackBar;
}

void ReadAloudPlaybackBarDestroy(MainWindow* win) {
    if (!win || !win->readAloudPlaybackBar) {
        return;
    }
    win->UnregisterOnWindowMoved(&win->readAloudPlaybackBar->onWindowMoved);
    delete win->readAloudPlaybackBar;
    win->readAloudPlaybackBar = nullptr;
}

void ReadAloudPlaybackBarHide(MainWindow* win) {
    if (!win || !win->readAloudPlaybackBar || !win->readAloudPlaybackBar->hwnd) {
        return;
    }
    win->readAloudPlaybackBar->sessionTab = nullptr;
    SetWindowPos(win->readAloudPlaybackBar->hwnd, nullptr, 0, 0, 0, 0,
                 SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
}

// the tab is going away; the bar has no reason to exist without it
void ReadAloudPlaybackBarForgetTab(MainWindow* win, WindowTab* tab) {
    ReadAloudPlaybackBar* bar = win ? win->readAloudPlaybackBar : nullptr;
    if (!bar || bar->sessionTab != tab) {
        return;
    }
    bar->sessionTab = nullptr;
    if (bar->hwnd) {
        SetWindowPos(bar->hwnd, nullptr, 0, 0, 0, 0,
                     SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    }
}

void ReadAloudPlaybackBarRelayout(HWND hwndCanvas) {
    MainWindow* win = FindMainWindowByHwnd(hwndCanvas);
    if (!win || !win->readAloudPlaybackBar || !win->readAloudPlaybackBar->hwnd) {
        return;
    }
    if (!HwndIsVisible(win->readAloudPlaybackBar->hwnd)) {
        return;
    }
    win->readAloudPlaybackBar->UpdateLayout();
}

// Highlight timer (~80ms): refresh Pause/page text without SetWindowPos.
// Relayouting every tick ate mouse-up (issue #6031).
void ReadAloudPlaybackBarTick(MainWindow* win) {
    ReadAloudPlaybackBar* bar = win ? win->readAloudPlaybackBar : nullptr;
    if (!bar || !bar->hwnd || !HwndIsVisible(bar->hwnd)) {
        return;
    }
    if (bar->speedSlider && bar->speedSlider->IsAdjusting()) {
        return;
    }
    bool wasResume = bar->showResume;
    TempStr statusBefore = str::DupTemp(bar->status ? bar->status->s : Str{});
    bar->SyncLabels();
    if (wasResume != bar->showResume) {
        bar->UpdateLayout(true);
        return;
    }
    SetWindowPos(bar->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    // skip a full paint when Pause/page text is unchanged: D2D BeginDraw on the
    // bar's memory DC throws a first-chance C++ EH inside d3d11 every time
    if (!str::Eq(statusBefore, bar->status ? bar->status->s : Str{})) {
        HwndInvalidate(bar->hwnd);
    }
}

TempStr ReadAloudPlaybackBarStateTemp(int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    Vec<TtsVoiceInfo> voices = TtsGetVoices();
    int nVoices = len(voices);
    TtsFreeVoices(voices);
    out.Append(fmt("voices=%d speaking=%d\n", nVoices, (int)ReadAloudIsPlaying()));
    out.Append(ReadAloudNarrationStateTemp());

    // the spoken word's page, and its chapter location in the view's numbering
    WindowTab* srcTab = GetReadAloudSourceTab();
    int progressPage = 0;
    int progressPageCount = 0;
    Location progressLoc;
    if (srcTab && srcTab->AsFixed() && ReadAloudGetProgressPage(srcTab, &progressPage, &progressPageCount)) {
        PageInfo* pi = srcTab->AsFixed()->GetPageInfo(progressPage);
        progressLoc = pi ? pi->loc : kInvalidLocation;
    }
    out.Append(fmt("progress page=%d loc=%d:%d\n", progressPage, progressLoc.chapter, progressLoc.page));

    // pages the map covers: a complete map has one entry per page of its span
    ReadAloudHighlightMap* map = srcTab ? srcTab->readAloudHighlight : nullptr;
    Location mapStart;
    Location mapEnd;
    int mapPages = 0;
    for (int i = 0; map && i < map->len; i++) {
        Location l = map->locs[i].pageLoc;
        if (!l.IsValid() || l == mapEnd) {
            continue;
        }
        if (!mapStart.IsValid()) {
            mapStart = l;
        }
        mapEnd = l;
        mapPages++;
    }
    int mapSpan = 0;
    if (srcTab && srcTab->AsFixed() && mapPages > 0) {
        DisplayModel* srcDm = srcTab->AsFixed();
        mapSpan = srcDm->FindPageNoByLoc(mapEnd) - srcDm->FindPageNoByLoc(mapStart) + 1;
    }
    out.Append(fmt("map start=%d:%d end=%d:%d pages=%d span=%d\n", mapStart.chapter, mapStart.page, mapEnd.chapter,
                   mapEnd.page, mapPages, mapSpan));

    if (len(gWindows) == 0) {
        out.Append(StrL("NOTREADY no-window\n"));
        return finish(2);
    }
    MainWindow* win = gWindows[0];
    ReadAloudPlaybackBar* bar = win->readAloudPlaybackBar;
    if (!bar || !bar->hwnd || !HwndIsVisible(bar->hwnd) || !bar->btnPause || !bar->btnStop || !bar->speedSlider ||
        !bar->speedLabel) {
        out.Append(StrL("NOTREADY no-bar\n"));
        return finish(2);
    }

    Rect pause = bar->btnPause->bounds;
    Rect stop = bar->btnStop->bounds;
    Rect speed = bar->speedSlider->bounds;
    Rect speedLab = bar->speedLabel->bounds;
    int idx = bar->speedSlider->value;
    out.Append(fmt("OK visible=1 resume=%d hwnd=%d\n", (int)bar->showResume, (int)(uintptr_t)bar->hwnd));
    out.Append(fmt("pause=%d,%d,%d,%d\n", pause.x, pause.y, pause.dx, pause.dy));
    out.Append(fmt("stop=%d,%d,%d,%d\n", stop.x, stop.y, stop.dx, stop.dy));
    out.Append(fmt("speed=%d,%d,%d,%d\n", speed.x, speed.y, speed.dx, speed.dy));
    out.Append(fmt("speedLabel=%d,%d,%d,%d\n", speedLab.x, speedLab.y, speedLab.dx, speedLab.dy));
    int labelIdealDx = bar->speedLabel ? bar->speedLabel->GetIdealSize().dx : 0;
    out.Append(fmt("speedLabelIdeal=%d\n", labelIdealDx));
    out.Append(fmt("speedIdx=%d speedCount=%d label=%s\n", idx, ReadAloudSpeedCount(),
                   ReadAloudSpeedLabelTemp(ReadAloudSpeedAt(idx))));
    Rect statusRc = bar->status ? bar->status->bounds : Rect{};
    out.Append(fmt("statusRect=%d,%d,%d,%d\n", statusRc.x, statusRc.y, statusRc.dx, statusRc.dy));
    out.Append(fmt("status=%s\n", bar->status ? bar->status->s : Str{}));
    return finish(0);
}

void ReadAloudBarSetSession(ReadAloudPlaybackBar* bar, WindowTab* tab) {
    bar->SetSession(tab);
}

bool ReadAloudBarIsShown(MainWindow* win) {
    return win->readAloudPlaybackBar && HwndIsVisible(win->readAloudPlaybackBar->hwnd);
}

// ---------------- 4. read-aloud session ----------------

static HMENU gReadAloudAppSubmenu = nullptr;
static HMENU gReadAloudContextSubmenu = nullptr;

void SetReadAloudAppSubmenu(HMENU menu) {
    gReadAloudAppSubmenu = menu;
}

HMENU GetReadAloudAppSubmenu() {
    return gReadAloudAppSubmenu;
}

void SetReadAloudContextSubmenu(HMENU menu) {
    gReadAloudContextSubmenu = menu;
}

bool IsReadAloudContextSubmenu(HMENU menu) {
    return menu && menu == gReadAloudContextSubmenu;
}

HMENU GetReadAloudContextSubmenu() {
    return gReadAloudContextSubmenu;
}

void ReadAloudSetSpeed(float speed) {
    TtsSetSpeed(speed);
    gSettings->readAloudSpeed = TtsGetSpeed();
    ReadAloudSetNarrationRate(gSettings->readAloudSpeed);
    dbgtts("SetSpeed: %s\n", ReadAloudSpeedLabelTemp(TtsGetSpeed()));
    ScheduleSaveSettings();
    RelayoutVisiblePlaybackBars();

    // the WinRT backend applies the new speed only to newly synthesized
    // chunks, so re-speak from the current position
    WindowTab* tab = GetReadAloudSourceTab();
    if (tab && TtsIsSpeaking()) {
        ReadAloudStopRememberPos();
        if (CanContinueReadAloud(tab)) {
            ReadAloudContinueInTab(tab);
        }
    }
}

static void BuildReadAloudVoiceMenuItems(HMENU voiceMenu) {
    if (!voiceMenu) {
        return;
    }

    Str currentVoiceId = TtsGetVoiceId();

    UINT defaultFlags = MF_STRING;
    if (len(currentVoiceId) == 0) {
        defaultFlags |= MF_CHECKED;
    }

    AppendMenuW(voiceMenu, defaultFlags, CmdTtsVoiceDefault, CWStrTemp(Tr("System Default")));
    AppendMenuW(voiceMenu, MF_SEPARATOR, 0, nullptr);

    Vec<TtsVoiceInfo> voices = TtsGetVoices();

    Str lastLang = {};

    UINT cmd = CmdTtsVoiceFirst;
    for (TtsVoiceInfo& voice : voices) {
        if (cmd > CmdTtsVoiceLast) {
            break;
        }

        Str lang = len(voice.lang) == 0 ? StrL("") : voice.lang;

        if (lastLang && !str::EqI(lastLang, lang)) {
            AppendMenuW(voiceMenu, MF_SEPARATOR, 0, nullptr);
        }

        UINT flags = MF_STRING;
        if (str::Eq(voice.id, currentVoiceId)) {
            flags |= MF_CHECKED;
        }

        TempStr localeName = TtsLangIdToLocaleNameTemp(voice.lang);
        TempStr label = fmt("%s - %s", voice.name, localeName);
        AppendMenuW(voiceMenu, flags, cmd, CWStrTemp(label));

        lastLang = lang;
        cmd++;
    }

    TtsFreeVoices(voices);
    RemoveBadMenuSeparators(voiceMenu);
}

static void BuildReadAloudMenuItems(HMENU menu, MainWindow* win, bool includeCursorItem, bool canReadFromCursor) {
    WindowTab* currTab = win ? win->CurrentTab() : nullptr;
    bool isSpeaking = ReadAloudIsPlaying();
    bool canContinue = CanContinueReadAloud(currTab);
    bool hasSelection = currTab && win->showSelection && currTab->selectionOnPage && len(*currTab->selectionOnPage) > 0;

    if (isSpeaking) {
        AppendMenuW(menu, MF_STRING, CmdTtsMenuPauseReading, CWStrTemp(Tr("Pause Reading")));
    } else if (canContinue) {
        AppendMenuW(menu, MF_STRING, CmdTtsMenuContinueReading, CWStrTemp(Tr("Continue Reading")));
    }
    // always listed: the playback bar can be off-screen or lose z-order (issue #6053)
    UINT stopFlags = MF_STRING;
    if (!isSpeaking && !canContinue) {
        stopFlags |= MF_GRAYED;
    }
    AppendMenuW(menu, stopFlags, CmdTtsMenuStopReading, CWStrTemp(Tr("Stop Reading")));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, CmdTtsMenuReadCurrentPage, CWStrTemp(Tr("Start Reading from Top")));
    if (includeCursorItem) {
        AppendMenuW(menu, canReadFromCursor ? MF_STRING : MF_STRING | MF_GRAYED, CmdTtsMenuReadFromCursor,
                    CWStrTemp(Tr("Start Reading from Cursor Position")));
    }
    AppendMenuW(menu, hasSelection ? MF_STRING : MF_STRING | MF_GRAYED, CmdTtsMenuReadSelection,
                CWStrTemp(Tr("Start Reading Selection")));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU voiceMenu = CreatePopupMenu();
    if (voiceMenu) {
        BuildReadAloudVoiceMenuItems(voiceMenu);
        AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT_PTR)voiceMenu, CWStrTemp(Tr("Voice")));
    }

    HMENU speedMenu = CreatePopupMenu();
    if (speedMenu) {
        int currIdx = ReadAloudClosestSpeedIdx();
        for (int i = 0; i < ReadAloudSpeedCount(); i++) {
            UINT flags = MF_STRING;
            if (i == currIdx) {
                flags |= MF_CHECKED;
            }
            TempStr label = ReadAloudSpeedLabelTemp(ReadAloudSpeedAt(i));
            AppendMenuW(speedMenu, flags, CmdTtsSpeedFirst + (UINT)i, CWStrTemp(label));
        }
        AppendMenuW(menu, MF_POPUP | MF_STRING, (UINT_PTR)speedMenu, CWStrTemp(Tr("Speed")));
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    UINT showFlags = MF_STRING;
    if (gSettings->toolbarShowReadAloud) {
        showFlags |= MF_CHECKED;
    }
    AppendMenuW(menu, showFlags, CmdToggleToolbarShowReadAloud, CWStrTemp(Tr("Show in Toolbar")));
}

void RebuildReadAloudMenu(MainWindow* win, HMENU menu, bool includeCursorItem, bool canReadFromCursor) {
    if (!menu || !win) {
        return;
    }
    MenuEmpty(menu);
    BuildReadAloudMenuItems(menu, win, includeCursorItem, canReadFromCursor);
    RemoveBadMenuSeparators(menu);
}

// The id of the voice at voiceIndex in the voice menu, empty if there is none.
TempStr ReadAloudVoiceIdTemp(int voiceIndex) {
    Vec<TtsVoiceInfo> voices = TtsGetVoices();
    TempStr id;
    if (voiceIndex >= 0 && voiceIndex < len(voices)) {
        id = str::DupTemp(voices[voiceIndex].id);
    }
    TtsFreeVoices(voices);
    return id;
}

// the menu shown by the dropdown arrow on the Read Aloud toolbar button
void ShowTtsVoiceMenu(MainWindow* win, Rect buttonScreen) {
    if (!win || buttonScreen.IsEmpty()) {
        return;
    }

    RECT rc = ToRECT(buttonScreen);

    HMENU menu = CreatePopupMenu();
    if (!menu) {
        return;
    }

    BuildReadAloudMenuItems(menu, win, false, false);

    UINT selected = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD, rc.left, rc.bottom, 0, win->hwndFrame, nullptr);
    // the click that dismissed the menu is delivered to the toolbar afterwards;
    // this is what makes the toolbar ignore it instead of re-opening the menu
    ToolbarNoteDropdownClosed();

    DestroyMenu(menu);
    if (selected == 0) {
        return;
    }
    // the menu also carries real Cmd* ids (Show In Toolbar), which
    // HandleReadAloudMenuSelection knows nothing about - let the frame have them
    if (HandleReadAloudMenuCommand(win, (int)selected)) {
        return;
    }
    HwndSendCommand(win->hwndFrame, (int)selected);
}
