/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "base/Timer.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Commands.h"
#include "Translations.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "FindBar.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "Canvas.h"
#include "SumatraPDF.h"
#include "ReadingBar.h"
#include "ReadingAutoScroll.h"
#include "ReadAloudBarCommon.h"
#include "ReadingAutoScrollCommon.h"
#include "SumatraLog.h"

// Hands-free continuous pan (Acrobat / Foxit Automatically Scroll): a stored
// speed, not cursor offset. Middle-click auto-scroll is a separate mode.

struct ReadingAutoScrollBar : WindowBase {
    ReadingAutoScrollBar() = default;
    ~ReadingAutoScrollBar() override = default;

    HWND Create(HWND parentCanvas);
    void BuildLayout();
    void SyncLabels();
    void SyncColors();
    void SyncPopupChrome();
    void UpdateTheme() override;
    void UpdateLayout(bool forceLayout = false);
    void OnPaint(WindowBase::PaintEvent* ev);

    HWND hwndCanvas = nullptr;
    VirtButton* btnPause = nullptr;
    VirtButton* btnStop = nullptr;
    VirtButton* btnReverse = nullptr;
    VirtButton* btnFocus = nullptr;
    VirtSlider* speedSlider = nullptr;
    VirtText* speedLabel = nullptr;
    VirtText* status = nullptr;
    VirtText* help = nullptr;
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

void StopMiddleClickScroll(MainWindow* win) {
    if (!win || win->mouseAction != MouseAction::Scrolling) {
        return;
    }
    win->mouseAction = MouseAction::None;
    win->xScrollSpeed = 0;
    win->yScrollSpeed = 0;
    win->xScrollAccum = 0;
    win->yScrollAccum = 0;
    if (win->hwndCanvas) {
        // with the mode gone, this stops the screen frames that moved it
        StopSmoothScroll(win);
        SetCursorCached(IDC_ARROW);
    }
}

void KillReadingTimer(MainWindow* win) {
    if (win && win->hwndCanvas) {
        KillTimer(win->hwndCanvas, kReadingAutoScrollTimerID);
    }
}

void ArmReadingTimer(MainWindow* win, WindowTab* tab) {
    if (!win || !win->hwndCanvas || !tab) {
        return;
    }
    tab->autoScroll.lastQpc = TimeGet().QuadPart;
    tab->autoScroll.accum = 0;
    SetTimer(win->hwndCanvas, kReadingAutoScrollTimerID, USER_TIMER_MINIMUM, nullptr);
}

// Seconds since the previous tick of this run, 0 on its first: orig times its
// own timer.
float ReadingTickSeconds(WindowTab* tab, int) {
    TimeStamp now = TimeGet();
    float dt = 0;
    if (tab->autoScroll.lastQpc != 0) {
        TimeStamp start{};
        start.QuadPart = tab->autoScroll.lastQpc;
        dt = (float)(TimeSinceInMs(start) / 1000.0);
    }
    tab->autoScroll.lastQpc = now.QuadPart;
    return dt;
}

void ReadingAutoScrollTick(MainWindow* win) {
    ReadingAutoScrollTick(win, 0);
}

static MainWindow* WinFromBar(ReadingAutoScrollBar* bar) {
    if (!bar || !bar->hwndCanvas) {
        return nullptr;
    }
    return FindMainWindowByHwnd(bar->hwndCanvas);
}

static void OnPauseClickedBar(ReadingAutoScrollBar* bar, VirtMouseEvent*) {
    ReadingAutoScrollPause(WinFromBar(bar));
}

static void OnStopClickedBar(ReadingAutoScrollBar* bar, VirtMouseEvent*) {
    ReadingAutoScrollStop(WinFromBar(bar));
}

static void OnFocusClickedBar(ReadingAutoScrollBar* bar, VirtMouseEvent*) {
    ReadingBarToggle(WinFromBar(bar));
}

static void OnReverseClickedBar(ReadingAutoScrollBar* bar, VirtMouseEvent*) {
    ReadingAutoScrollReverse(WinFromBar(bar));
}

static void SyncSpeedLabel(ReadingAutoScrollBar* bar) {
    bar->speedLabel->SetText(ReadingAutoScrollLabelTemp(ReadingAutoScrollSessionTab(WinFromBar(bar))));
}

static void OnSpeedSliderDrag(ReadingAutoScrollBar* bar) {
    int idx = limitValue(bar->speedSlider->value, 0, ReadingAutoScrollSpeedCount() - 1);
    ReadingAutoScrollSetSpeed(ReadingAutoScrollSessionTab(WinFromBar(bar)), ReadingAutoScrollSpeedAt(idx));
    SyncSpeedLabel(bar);
    HwndInvalidate(bar->hwnd);
}

static void OnSpeedSliderCommit(ReadingAutoScrollBar* bar) {
    OnSpeedSliderDrag(bar);
}

static void OnSpeedSliderTooltip(ReadingAutoScrollBar* bar, VirtTooltipEvent* ev) {
    int idx = bar->speedSlider->ValueFromLocalX(ev->ptLocal.x);
    idx = limitValue(idx, 0, ReadingAutoScrollSpeedCount() - 1);
    ev->tip = fmt("%d px/s", (int)lroundf(ReadingAutoScrollSpeedAt(idx)));
}

HWND ReadingAutoScrollBar::Create(HWND parentCanvas) {
    onPaint = MkMethod1<ReadingAutoScrollBar, WindowBase::PaintEvent*, &ReadingAutoScrollBar::OnPaint>(this);
    hwndCanvas = parentCanvas;
    CreateCustomArgs args;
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

void ReadingAutoScrollBar::BuildLayout() {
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
    btnPause->onClick = MkFunc1(OnPauseClickedBar, this);

    btnStop = new VirtButton(Tr("Stop"), pf);
    btnStop->textPadding = btnPad;
    btnStop->flags &= ~vwfFocusable;
    btnStop->flags |= vwfCapturesMouse;
    btnStop->onClick = MkFunc1(OnStopClickedBar, this);

    btnReverse = new VirtButton(Tr("Reverse"), pf);
    btnReverse->textPadding = btnPad;
    btnReverse->flags &= ~vwfFocusable;
    btnReverse->flags |= vwfCapturesMouse;
    btnReverse->onClick = MkFunc1(OnReverseClickedBar, this);

    btnFocus = new VirtButton(Tr("Focus"), pf);
    btnFocus->textPadding = btnPad;
    btnFocus->flags &= ~vwfFocusable;
    btnFocus->flags |= vwfCapturesMouse;
    btnFocus->onClick = MkFunc1(OnFocusClickedBar, this);

    speedSlider = new VirtSlider();
    speedSlider->minVal = 0;
    speedSlider->maxVal = ReadingAutoScrollSpeedCount() - 1;
    speedSlider->value =
        ReadingAutoScrollSpeedIdx(ReadingAutoScrollCurSpeed(ReadingAutoScrollSessionTab(WinFromBar(this))));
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

    help = NewVirtText({
        .s = Tr("\xE2\x86\x91\xE2\x86\x93 speed \xC2\xB7 0-9 \xC2\xB7 \xE2\x88\x92 reverse \xC2\xB7 Space pause "
                "\xC2\xB7 Esc stop"),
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
    row->AddChild(btnReverse);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(btnFocus);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(speedSlider);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(speedLabel);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(status);
    row->AddChild(new Spacer(gap, 0));
    row->AddChild(help, 1);
    layout = new Padding(row, Insets{padY, padX, padY, padX});
}

void ReadingAutoScrollBar::SyncLabels() {
    WindowTab* tab = ReadingAutoScrollSessionTab(WinFromBar(this));
    bool paused = tab && tab->autoScroll.IsStopped();
    btnPause->SetText(paused ? Tr("Resume") : Tr("Pause"));
    if (speedSlider && !speedSlider->IsAdjusting()) {
        speedSlider->SetValue(ReadingAutoScrollSpeedIdx(ReadingAutoScrollCurSpeed(tab)), false);
    }
    SyncSpeedLabel(this);
    status->SetText(ReadingAutoScrollStatusTemp(tab));
}

void ReadingAutoScrollBar::SyncPopupChrome() {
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

void ReadingAutoScrollBar::UpdateTheme() {
    WindowBase::UpdateTheme();
    SyncPopupChrome();
    SyncColors();
    HwndInvalidate(hwnd);
}

void ReadingAutoScrollBar::SyncColors() {
    Color colBg = ThemeIsWin11() ? Win11FlyoutBgColor() : ThemeNotificationsBackgroundColor();
    Color colTxt = ThemeNotificationsTextColor();
    Color colMuted = ThemeWindowDarkerTextColor();
    int dpi = hwnd ? DpiGetForHwnd(hwnd) : DpiGet();
    if (ThemeIsWin11()) {
        VirtButton* btns[] = {btnPause, btnStop, btnReverse, btnFocus};
        for (VirtButton* b : btns) {
            SetVirtButtonStyle(b, VirtButtonStyle::Outline);
            b->cornerRadius = DpiScaleByDpi(dpi, 4);
        }
        speedSlider->SetColor(kColSliderTrack, kColorUnset);
        speedSlider->SetColor(kColSliderFill, kColorUnset);
        speedSlider->SetColor(kColSliderThumb, kColorUnset);
        speedSlider->SetColor(kColSliderThumbHover, kColorUnset);
        speedLabel->SetColor(kColText, colTxt);
        status->SetColor(kColText, colTxt);
        help->SetColor(kColText, colMuted);
        return;
    }
    Color colBorder = kColGray;
    Color colBtnBg = AccentColor(colBg, 8, -8);
    Color colBtnHover = AccentColor(colBg, 16, -16);
    VirtButton* btns[] = {btnPause, btnStop, btnReverse, btnFocus};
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
    help->SetColor(kColText, colMuted);
}

void ReadingAutoScrollBar::UpdateLayout(bool forceLayout) {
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
        SetWindowPos(hwnd, HWND_TOP, x, y, barDx, barDy, SWP_NOACTIVATE);
    }
    if (!samePos || forceLayout) {
        DoLayout({barDx, barDy});
    }
}

void ReadingAutoScrollBar::OnPaint(WindowBase::PaintEvent* ev) {
    SyncColors();
    if (ThemeIsWin11()) {
        PaintBorderedBar(this, ev->hdc, Win11FlyoutBgColor(), kColorTransparent);
        return;
    }
    PaintBorderedBar(this, ev->hdc, ThemeNotificationsBackgroundColor(), kColGray);
}

static void BarOnWindowMoved(ReadingAutoScrollBar* bar, MainWindow*) {
    RelayoutIfVisible(bar);
}

ReadingAutoScrollBar* ReadingAutoScrollBarEnsure(MainWindow* win) {
    if (!win || !win->hwndCanvas) {
        return nullptr;
    }
    if (!win->readingAutoScrollBar) {
        auto* bar = new ReadingAutoScrollBar();
        bar->Create(win->hwndCanvas);
        bar->onWindowMoved = MkFunc1(BarOnWindowMoved, bar);
        win->RegisterOnWindowMoved(&bar->onWindowMoved);
        win->readingAutoScrollBar = bar;
    }
    ReadingAutoScrollBar* bar = win->readingAutoScrollBar;
    if (bar && bar->hwnd && !HwndIsVisible(bar->hwnd)) {
        SetWindowPos(bar->hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    return bar;
}

void ReadingAutoScrollBarHide(MainWindow* win) {
    if (!win || !win->readingAutoScrollBar || !win->readingAutoScrollBar->hwnd) {
        return;
    }
    win->readingAutoScrollTab = nullptr;
    SetWindowPos(win->readingAutoScrollBar->hwnd, nullptr, 0, 0, 0, 0,
                 SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
}

void ReadingAutoScrollBarUpdate(MainWindow* win, bool forceLayout) {
    if (!win || !win->readingAutoScrollBar || !win->readingAutoScrollBar->hwnd) {
        return;
    }
    if (!HwndIsVisible(win->readingAutoScrollBar->hwnd)) {
        return;
    }
    win->readingAutoScrollBar->UpdateLayout(forceLayout);
    HwndInvalidate(win->readingAutoScrollBar->hwnd);
}

void ReadingAutoScrollRelayout(HWND hwndCanvas) {
    MainWindow* win = FindMainWindowByHwnd(hwndCanvas);
    if (!win || !ReadingAutoScrollActiveTab(win)) {
        return;
    }
    ReadingAutoScrollBarUpdate(win);
}

void ReadingAutoScrollDestroy(MainWindow* win) {
    if (!win || !win->readingAutoScrollBar) {
        return;
    }
    KillReadingTimer(win);
    win->UnregisterOnWindowMoved(&win->readingAutoScrollBar->onWindowMoved);
    delete win->readingAutoScrollBar;
    win->readingAutoScrollBar = nullptr;
    win->readingAutoScrollTab = nullptr;
}

TempStr ReadingAutoScrollBarStateTemp(int* exitCodeOut) {
    str::Builder out;
    auto finish = [&](int code) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        out.Append(StrL("NOTREADY no-window\n"));
        return finish(2);
    }
    MainWindow* win = gWindows[0];
    WindowTab* tab = ReadingAutoScrollActiveTab(win);
    DisplayModel* dm = tab ? tab->AsFixed() : win->AsFixed();
    int scrollY = dm ? dm->viewPort.y : -1;
    int page = dm ? dm->CurrentPageNo() : 0;
    int pages = dm ? dm->PageCount() : 0;
    ReadingAutoScrollBar* bar = win->readingAutoScrollBar;
    bool on = tab != nullptr;
    if (!on || !bar || !bar->hwnd || !HwndIsVisible(bar->hwnd) || !bar->btnPause || !bar->btnStop ||
        !bar->speedSlider) {
        out.Append(fmt("NOTREADY no-bar on=%d scrollY=%d\n", (int)on, scrollY));
        return finish(2);
    }

    Rect pause = bar->btnPause->bounds;
    Rect stop = bar->btnStop->bounds;
    Rect reverse = bar->btnReverse->bounds;
    Rect speed = bar->speedSlider->bounds;
    out.Append(fmt("OK visible=1 paused=%d atEnd=%d dir=%d speed=%d scrollY=%d page=%d pages=%d hwnd=%d\n",
                   (int)tab->autoScroll.IsStopped(), (int)(tab->autoScroll.stop == AutoScrollStop::AtEnd),
                   tab->autoScroll.dir, (int)lroundf(ReadingAutoScrollCurSpeed(tab)), scrollY, page, pages,
                   (int)(uintptr_t)bar->hwnd));
    out.Append(fmt("pause=%d,%d,%d,%d\n", pause.x, pause.y, pause.dx, pause.dy));
    out.Append(fmt("stop=%d,%d,%d,%d\n", stop.x, stop.y, stop.dx, stop.dy));
    out.Append(fmt("reverse=%d,%d,%d,%d\n", reverse.x, reverse.y, reverse.dx, reverse.dy));
    out.Append(fmt("speed=%d,%d,%d,%d\n", speed.x, speed.y, speed.dx, speed.dy));
    out.Append(fmt("speedIdx=%d speedCount=%d label=%s\n", bar->speedSlider->value, ReadingAutoScrollSpeedCount(),
                   bar->speedLabel ? bar->speedLabel->s : Str{}));
    out.Append(fmt("status=%s\n", bar->status ? bar->status->s : Str{}));
    return finish(0);
}
