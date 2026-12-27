/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/WinDynCalls.h"
#include "base/Win.h"
#include "base/Pixmap.h"
#include "base/UITask.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "Commands.h"
#include "Accelerators.h"
#include "SvgIcons.h"
#include "Toolbar.h"
#include "SearchAndDDE.h"
#include "FindWindow.h"
#include "Translations.h"
#include "Theme.h"
#include "DarkMode.h"
#include "FindBar.h"
#include "AppHelpersCommon.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "FindWindowCommon.h"

// the bar's buttons, in order; btns[], the icons and these must line up
constexpr int kFindBarBtnCmds[] = {CmdFindPrev,    CmdFindNext,   CmdFindToggleMatchCase, CmdFindToggleMatchWholeWord,
                                   CmdFindReplace, CmdFindRedact, kFindBarPinCmdId,       kFindBarCloseCmdId};
constexpr int kFindBarBtnCount = dimof(kFindBarBtnCmds);

// width of the "n / m" status slot, wide enough for the largest count it will
// show. Shared with the floating find window so both size it the same way.
int FindStatusDx(PlatformFont* font, int totalHits, bool capped) {
    int digits = DecimalDigits(std::max(totalHits, 0));
    int nChars = (2 * digits) + 3; // N, " / ", M
    if (capped) {
        nChars++; // the trailing '+' in e.g. "999 / 999+"
    }
    return nChars * font->averageCharWidth;
}

struct FindBarWnd : WindowBase {
    MainWindow* win = nullptr;
    // the status text and the buttons are virtual controls; the search field is
    // the only HWND child. Owned by `layout` once BuildLayout() runs
    DropDown* edit = nullptr;
    VirtText* status = nullptr;
    MinDxBox* statusBox = nullptr;
    // what statusBox->dx was sized for; the slot is fixed so the search field
    // next to it doesn't resize every time the count changes
    int statusTotalHits = 0;
    bool statusCapped = false;
    Spacer* gapAfterEdit = nullptr;
    Spacer* gapAfterStatus = nullptr;
    Padding* padLayout = nullptr;
    int layoutDpi = 96;
    // prev / next / match-case / match-whole-word / pop-out / close
    VirtIconButton* btns[kFindBarBtnCount]{};

    int barDx = 0;
    int barDy = 0;
    // when set, programmatic edits to the text don't kick off a search
    // (used while restoring text during a theme-change recreate)
    bool suppressTextChanged = false;
    // set while Layout() runs so the WM_SIZE its own SetWindowPos generates
    // doesn't re-enter Layout()
    bool inLayout = false;
    // set while UpdateDpi() runs: deleting the bar then is a use-after-free
    // (crash 2026-11-23-10-29-3b90)
    bool inUpdateDpi = false;
    Func1List<MainWindow*> onWindowMoved;

    FindBarWnd() = default;
    ~FindBarWnd() override;

    bool Create(MainWindow* win);
    void CreateButtons();
    void UpdateButtonIcons(int dpi = 0);
    void BuildLayout();
    void UpdateDpi(int dpi);
    // forceBarDx > 0: fit the bar into exactly that window width, giving the
    // slack to the edit box. 0: the default edit width.
    void Layout(int forceBarDx = 0);
    int MinBarDx() const;

    void OnTextChanged();
    void OnHistoryCommitted();

    void OnSize(WindowBase::SizeEvent* ev);
    void OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev);
    void OnNcHitTest(WindowBase::NcHitTestEvent* ev);
    void OnDpiChanged(WindowBase::DpiChangedEvent* ev);
    void OnKeyDown(KeyEvent* ev);
    void OnCommand(WindowBase::CommandEvent* ev);

    bool UpdateStatusWidth(int totalHits, bool capped);
};

// tooltip text for the bar's toolbar buttons
static TempStr FindBarButtonTooltip(int cmd) {
    switch (cmd) {
        case CmdFindPrev:
            return AppendCmdAccel(Tr("Find Previous"), cmd);
        case CmdFindNext:
            return AppendCmdAccel(Tr("Find Next"), cmd);
        case CmdFindToggleMatchCase:
            return AppendCmdAccel(Tr("Match Case"), cmd);
        case CmdFindToggleMatchWholeWord:
            return AppendCmdAccel(Tr("Match Whole Word"), cmd);
        case CmdFindReplace:
            return AppendCmdAccel(Tr("Find and Replace"), cmd);
        case CmdFindRedact:
            return Tr("Find and Redact");
        case kFindBarPinCmdId:
            return Tr("Open in a window");
        case kFindBarCloseCmdId:
            return Tr("Close");
    }
    return {};
}

FindBarWnd::~FindBarWnd() {
    if (win) {
        win->UnregisterOnWindowMoved(&onWindowMoved);
    }
    // edit, status and buttons are owned by `layout` (deleted in ~WindowBase)
}

// the icons come from the shared cache, which renders them for the current
// theme and size
void FindBarWnd::UpdateButtonIcons(int dpi) {
    static const char* icons[] = {gIconChevronUp,       gIconChevronDown, gIconMatchCase,      gIconMatchWholeWord,
                                  gIconEditAnnotations, gIconAnnotRedact, gIconArrowsDiagonal, gIconClose};
    if (dpi <= 0) {
        dpi = GetDpi();
    }
    int isz = RoundUp(DpiScaleByDpi(dpi, 16), 4);
    static_assert(dimof(icons) == kFindBarBtnCount);
    for (int i = 0; i < kFindBarBtnCount; i++) {
        if (btns[i]) {
            btns[i]->pixmap = GetCachedPixmapForSvg(Str(icons[i]), isz, isz);
        }
    }
}

static void FindBarButtonClicked(FindBarWnd* bar, VirtMouseEvent* ev) {
    auto* btn = (VirtIconButton*)ev->target;
    WindowBase::CommandEvent ce;
    ce.w = bar;
    ce.wparam = (WPARAM)btn->id;
    bar->OnCommand(&ce);
}

void FindBarWnd::CreateButtons() {
    const int* cmds = kFindBarBtnCmds;
    int pad = DpiScale(4);
    for (int i = 0; i < kFindBarBtnCount; i++) {
        auto* b = new VirtIconButton();
        b->id = cmds[i];
        b->padding = Insets{pad, pad, pad, pad};
        b->SetTooltip(FindBarButtonTooltip(cmds[i]));
        b->onClick = MkFunc1(FindBarButtonClicked, this);
        btns[i] = b;
    }
    UpdateButtonIcons();
}

bool FindBarWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    // Layout() sizes the HWND to content; don't let WM_SIZE DoLayout first
    autoLayout = false;

    auto colBg = ThemeWindowControlBackgroundColor();
    auto colTxt = ThemeWindowTextColor();

    {
        CreateCustomArgs args;
        args.visible = false;
        args.style = WS_POPUP | WS_BORDER;
        // WS_EX_TOOLWINDOW keeps it off the taskbar. Not topmost: we make the
        // frame our owner instead (below) so the bar floats above the frame but
        // not above other apps.
        args.exStyle = WS_EX_TOOLWINDOW;
        args.isRtl = IsUIRtl();
        CreateCustom(args);
    }
    if (!hwnd) {
        return false;
    }
    // make the frame our owner: an owned window always renders above its owner
    // (so it stays visible when the user clicks into the document) yet drops
    // behind when another application is activated.
    SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, (LONG_PTR)win->hwndFrame);
    SetColors(colTxt, colBg);

    {
        DropDown::CreateArgs args;
        args.parent = hwnd;
        args.font = GetAppFont();
        args.isRtl = IsUIRtl();
        args.isEditable = true;
        edit = new DropDown();
        edit->SetColors(colTxt, colBg);
        edit->Create(args);
        CbSetCueBanner(edit, Tr("Find"));
        edit->onTextChanged = MkMethod0<FindBarWnd, &FindBarWnd::OnTextChanged>(this);
        edit->onCloseUp = MkMethod0<FindBarWnd, &FindBarWnd::OnHistoryCommitted>(this);
        ApplyFindHistory(win, edit);
        if (!win->findEdit) {
            // don't steal it from the floating find window: this can run while
            // that one is up (RecreateFindBar on a theme change)
            win->findEdit = edit;
        }
    }

    // ellipsis: single line, vertically centered, so it lines up with the
    // (taller, bordered) edit box's text instead of sitting at the top
    status = NewVirtText({
        .font = GetAppFont(),
        .isRtl = IsUIRtl(),
        .ellipsis = true,
    });

    CreateButtons();

    BuildLayout();

    DarkModeApplyToPopupWindow(hwnd);
    Layout();

    onWindowMoved = MkFunc1Void(FindBarReposition);
    win->RegisterOnWindowMoved(&onWindowMoved);
    return true;
}

void FindBarWnd::BuildLayout() {
    int p = DpiScale(kFindBarPadding);
    int gap = DpiScale(kFindBarGap);
    // cap preferred width at the min so HBox flex, not the typed text, sets the
    // edit's size (a long query would otherwise blow out the bar)
    int minEditDx = DpiScale(kFindBarMinEditDx);
    edit->idealDx = minEditDx;
    edit->maxDx = minEditDx;

    auto* row = new HBox();
    row->alignCross = CrossAxisAlign::CrossCenter;
    row->rtl = IsUIRtl();
    row->AddChild(edit, 1);
    gapAfterEdit = new Spacer(gap, 0);
    row->AddChild(gapAfterEdit);
    statusBox = new MinDxBox(status, FindStatusDx(status->font, statusTotalHits, statusCapped));
    row->AddChild(statusBox);
    gapAfterStatus = new Spacer(gap, 0);
    row->AddChild(gapAfterStatus);
    for (VirtIconButton* b : btns) {
        row->AddChild(b);
    }
    padLayout = new Padding(row, Insets{p, p, p, p});
    layout = padLayout;
    layoutDpi = DpiGet();
}

int FindBarWnd::MinBarDx() const {
    if (!layout) {
        return 0;
    }
    int client = layout->MinIntrinsicWidth(0);
    Rect wr = HwndWindowRect(hwnd);
    Rect cr = HwndClientRect(hwnd);
    return client + (wr.dx - cr.dx);
}

void FindBarWnd::Layout(int forceBarDx) {
    // WM_SIZE can arrive from CreateCustom, before the tree exists
    if (!layout) {
        return;
    }
    for (auto* b : btns) {
        if (b && (b->id == CmdFindReplace || b->id == CmdFindRedact))
            b->SetIsVisible(win->CurrentTab() && IsPdfDoc(win->CurrentTab()));
    }
    if (forceBarDx > 0) {
        Rect wr = HwndWindowRect(hwnd);
        Rect cr = HwndClientRect(hwnd);
        int nonClientDx = wr.dx - cr.dx;
        int clientDx = std::max(forceBarDx - nonClientDx, layout->MinIntrinsicWidth(0));
        inLayout = true;
        LayoutAndSizeToContent(layout, clientDx, 0, hwnd);
        DoLayout();
        inLayout = false;
    } else {
        int extra = DpiScale(kFindBarDefaultEditDx - kFindBarMinEditDx);
        int minDx = layout->MinIntrinsicWidth(0) + extra;
        inLayout = true;
        LayoutAndSizeToContent(layout, minDx, 0, hwnd);
        DoLayout();
        inLayout = false;
    }
    Rect wr = HwndWindowRect(hwnd);
    barDx = wr.dx;
    barDy = wr.dy;
    HwndInvalidate(hwnd);
}

void FindBarWnd::OnTextChanged() {
    FindTextChanged(win, suppressTextChanged);
}

void FindTextChanged(MainWindow* win, bool suppressed) {
    if (suppressed) {
        return;
    }
    OnFindBarTextChanged(win);
}

namespace {
struct PickedTermData {
    MainWindow* win = nullptr;
    u64 tabId = 0;
    Str term;
    ~PickedTermData() { str::Free(term); }
};
} // namespace

static void StartPickedFindTask(PickedTermData* d) {
    AutoDelete del(d);
    MainWindow* win = d->win;
    if (!IsMainWindowValidAndNotClosing(win) || !win->findEdit) {
        return;
    }
    if (!win->CurrentTab() || win->CurrentTab()->lifetimeId != d->tabId) {
        return;
    }
    if (!str::Eq(win->findEdit->GetTextTemp(), d->term)) {
        win->findEdit->SetText(d->term);
    }
    CbEditSetModified(win->findEdit, false);
    FindTextOnThread(win, TextSearch::Direction::Forward, d->term, true, false);
}

// Run the search after the combo box is done closing its list. Starting it here
// would rebuild the history list from inside the combo's own notification, and
// the combo then finishes the close-up against a selection we just deleted -
// leaving the edit empty while the status still counted the old term.
void StartPickedFindTerm(MainWindow* win, Str term) {
    if (!win || !win->CurrentTab() || len(term) == 0) {
        return;
    }
    auto* d = new PickedTermData;
    d->tabId = win->CurrentTab()->lifetimeId;
    d->win = win;
    d->term = str::Dup(term);
    uitask::Post(MkFunc0<PickedTermData>(StartPickedFindTask, d), "TaskFindHistoryPick");
}

// picking an entry out of the open history list is a search request; walking
// the list with the arrow keys only fills the box, and waits for Enter
void FindHistoryCommitted(MainWindow* win, DropDown* edit, bool suppressed) {
    if (suppressed || !edit) {
        return;
    }
    int idx = CbGetCurrentSelection(edit);
    if (idx < 0 || idx >= len(edit->items)) {
        return;
    }
    // Take the term from the list item, not the edit: a combo box has not
    // necessarily copied the picked item into its edit yet when it says the
    // list closed.
    StartPickedFindTerm(win, edit->items[idx]);
}

void FindBarWnd::OnHistoryCommitted() {
    FindHistoryCommitted(win, edit, suppressTextChanged);
}

void FindBarWnd::OnSize(WindowBase::SizeEvent* ev) {
    if (ev->msg != WM_SIZE) {
        return;
    }
    // ignore the WM_SIZE our own SetWindowPos in Layout() generates
    if (!inLayout) {
        // window size (barDx), not client size from the size event
        Rect wr = HwndWindowRect(hwnd);
        Layout(wr.dx);
    }
}

void FindBarWnd::OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev) {
    if (barDy <= 0) {
        return;
    }
    // don't let the edit box be dragged away entirely, and keep the height
    // fixed: it comes from the font metrics, not from the user
    auto* mmi = ev->mmi;
    mmi->ptMinTrackSize.x = MinBarDx();
    mmi->ptMinTrackSize.y = barDy;
    mmi->ptMaxTrackSize.y = barDy;
}

// The bar goes to the far end of the window: the right edge, or the left one for
// a right-to-left UI, unless the sidebar is there (#6785)
static bool FindBarOnLeft(MainWindow* win) {
    bool sidebarOnRight = IsUIRtl() != gSettings->sidebarOnOppositeSide;
    const auto& ui = win->uiState;
    if (ui.sidebarTopVisible || ui.sidebarMiddleVisible || ui.sidebarBottomVisible) {
        return sidebarOnRight;
    }
    return IsUIRtl();
}

// One end of the bar is pinned to the frame, so only the other can be dragged;
// report that edge as a sizing border and the default handling turns a drag
// there into a resize.
void FindBarWnd::OnNcHitTest(WindowBase::NcHitTestEvent* ev) {
    Rect wr = HwndWindowRect(hwnd);
    int gripDx = DpiScale(kFindBarResizeGripDx);
    bool onLeft = FindBarOnLeft(win);
    bool inGrip = onLeft ? ev->screenPos.x >= wr.Right() - gripDx : ev->screenPos.x < wr.x + gripDx;
    if (inGrip) {
        ev->result = onLeft ? HTRIGHT : HTLEFT;
        ev->didHandle = true;
    }
}

// Keep the HWND. RecreateFindBar on every WM_DPICHANGED double-freed the
// layout tree when a nested DPI change arrived during DestroyWindow
// (DameWare / RDP oscillating 96 vs 120).
void FindBarWnd::UpdateDpi(int dpi) {
    if (dpi <= 0) {
        dpi = GetDpi();
    }
    if (!layout || !edit) {
        return;
    }
    logf("FindBarWnd::UpdateDpi: bar=0x%p dpi=%d layoutDpi=%d\n", this, dpi, layoutDpi);
    inUpdateDpi = true;
    int prevDpi = layoutDpi > 0 ? layoutDpi : 96;
    PlatformFont* appFont = GetAppFontForDpi(dpi);
    edit->SetFont(appFont);
    if (status) {
        status->font = appFont;
    }
    int p = DpiScaleByDpi(dpi, kFindBarPadding);
    int gap = DpiScaleByDpi(dpi, kFindBarGap);
    int minEditDx = DpiScaleByDpi(dpi, kFindBarMinEditDx);
    edit->idealDx = minEditDx;
    edit->maxDx = minEditDx;
    if (gapAfterEdit) {
        gapAfterEdit->dx = gap;
    }
    if (gapAfterStatus) {
        gapAfterStatus->dx = gap;
    }
    if (padLayout) {
        padLayout->insets = Insets{p, p, p, p};
    }
    if (statusBox && status) {
        statusBox->dx = FindStatusDx(status->font, statusTotalHits, statusCapped);
    }
    int buttonPad = DpiScaleByDpi(dpi, 4);
    for (VirtIconButton* b : btns) {
        if (b) {
            b->padding = Insets{buttonPad, buttonPad, buttonPad, buttonPad};
        }
    }
    int newBarDx = barDx > 0 ? MulDiv(barDx, dpi, prevDpi) : 0;
    layoutDpi = dpi;
    UpdateButtonIcons(dpi);
    if (newBarDx > 0) {
        Layout(newBarDx);
    } else {
        Layout();
    }
    inUpdateDpi = false;
}

void FindBarWnd::OnDpiChanged(WindowBase::DpiChangedEvent* ev) {
    // Don't apply the suggested rect: we pin ourselves to the frame. A hidden
    // popup is parked on the primary and WM_DPICHANGED would move it (#5998).
    if (!layout) {
        ev->didHandle = true;
        return;
    }
    UpdateDpi((int)ev->dpiX);
    if (win) {
        FindBarReposition(win);
    }
    ev->didHandle = true;
}

void FindBarWnd::OnKeyDown(KeyEvent* ev) {
    // the find keys that aren't shortcuts (Esc, Enter/Shift+Enter). F3 is one:
    // FindAcceleratorsForHwnd() gives this popup the edit table (#6722)
    switch (ev->vkey) {
        case 'F':
            if (ev->isCtrl && !ev->isAlt) {
                FocusFindEditSelectAll(win);
                ev->didHandle = true;
            }
            break;
        case VK_ESCAPE:
            HideFindBar(win);
            ev->didHandle = true;
            break;
        case VK_RETURN:
            // Enter forces a pending debounced search to start now (find the
            // first match) instead of advancing to the next one (issue #4626)
            if (FindFlushPendingSearch(win)) {
                ev->didHandle = true;
                break;
            }
            if (ev->isShift) {
                FindPrev(win);
            } else {
                FindNext(win);
            }
            ev->didHandle = true;
            break;
    }
}

void FindBarWnd::OnCommand(WindowBase::CommandEvent* ev) {
    int cmd = LOWORD(ev->wparam);
    switch (cmd) {
        case CmdFindPrev:
            FindPrev(win);
            break;
        case CmdFindNext:
            FindNext(win);
            break;
        case CmdFindToggleMatchCase:
            FindToggleMatchCase(win);
            break;
        case CmdFindToggleMatchWholeWord:
            FindToggleMatchWholeWord(win);
            break;
        case CmdFindReplace:
        case CmdFindRedact:
            HwndPostCommand(win->hwndFrame, cmd);
            break;
        case kFindBarPinCmdId:
            ToggleFloatingFindUI(win); // pop out into the floating window
            break;
        case kFindBarCloseCmdId:
            HideFindBar(win);
            break;
        default:
            return;
    }
    ev->didHandle = true;
}

//--- public API

// Chrome-style floating search bar. Created hidden together with the toolbar;
// owns win->findEdit. Shown via Ctrl+F or the toolbar search icon.
FindBarWnd* CreateFindBar(MainWindow* win) {
    auto* bar = new FindBarWnd();
    bar->onCommand = MkMethod1<FindBarWnd, WindowBase::CommandEvent*, &FindBarWnd::OnCommand>(bar);
    bar->onSize = MkMethod1<FindBarWnd, WindowBase::SizeEvent*, &FindBarWnd::OnSize>(bar);
    bar->onGetMinMaxInfo = MkMethod1<FindBarWnd, WindowBase::GetMinMaxInfoEvent*, &FindBarWnd::OnGetMinMaxInfo>(bar);
    bar->onNcHitTest = MkMethod1<FindBarWnd, WindowBase::NcHitTestEvent*, &FindBarWnd::OnNcHitTest>(bar);
    bar->onDpiChanged = MkMethod1<FindBarWnd, WindowBase::DpiChangedEvent*, &FindBarWnd::OnDpiChanged>(bar);
    bar->onKeyDown = MkMethod1<FindBarWnd, KeyEvent*, &FindBarWnd::OnKeyDown>(bar);
    if (!bar->Create(win)) {
        delete bar;
        return nullptr;
    }
    return bar;
}

void DeleteFindBar(MainWindow* win) {
    FindBarWnd* bar = win->findBar;
    if (!bar) {
        return;
    }
    logf("DeleteFindBar: bar=0x%p inUpdateDpi=%d inLayout=%d\n", bar, (int)bar->inUpdateDpi, (int)bar->inLayout);
    // the bar's own code is still on the stack: report to get the stack of
    // whatever nested call deletes it
    ReportIf(bar->inUpdateDpi || bar->inLayout);
    // Null first: DestroyWindow can re-enter RecreateFindBar / DeleteFindBar
    // (nested WM_DPICHANGED) and would otherwise double-free the bar.
    win->findBar = nullptr;
    // only if this bar is the active find UI; the floating find window's edit
    // must survive us (see ShowFindWindow)
    if (win->findEdit == bar->edit) {
        win->findEdit = nullptr;
    }
    if (bar->hwnd) {
        ShowWindow(bar->hwnd, SW_HIDE);
    }
    delete bar;
}

void FindBarUpdateDpi(MainWindow* win) {
    if (!win || !win->findBar) {
        return;
    }
    int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGet();
    win->findBar->UpdateDpi(dpi);
    FindBarReposition(win);
}

int FindBarFontHeight(MainWindow* win) {
    if (!win || !win->findBar || !win->findBar->edit) {
        return 0;
    }
    return PlatformFontLineHeight(win->findBar->edit->GetFont());
}

// Physical height of the compact bar, used by the focused DPI regression test.
int FindBarWindowHeight(MainWindow* win) {
    if (!win || !win->findBar || !win->findBar->hwnd) {
        return 0;
    }
    return HwndWindowRect(win->findBar->hwnd).dy;
}

// rebuild the bar so it picks up new theme colors / icons (called on theme change)
void RecreateFindBar(MainWindow* win) {
    if (!win->findBar) {
        return;
    }
    logf("RecreateFindBar: win=0x%p bar=0x%p\n", win, win->findBar);
    // stop any in-flight find/count that captured the old bar's state
    AbortFinding(win, true);
    FindBarWnd* oldBar = win->findBar;
    bool wasVisible = HwndIsVisible(oldBar->hwnd);
    bool wasActive = win->findEdit == oldBar->edit;
    TempStr text = wasActive ? str::DupTemp(oldBar->edit->GetTextTemp()) : TempStr();
    DeleteFindBar(win);
    win->findBar = CreateFindBar(win);
    if (!win->findBar) {
        return;
    }
    if (wasActive && win->findEdit == win->findBar->edit) {
        // Preserve the compact term even while the bar is hidden. F3 uses that
        // edit after a theme change, so dropping it silently changes searches.
        win->findBar->suppressTextChanged = true;
        win->findEdit->SetText(text);
        win->findBar->suppressTextChanged = false;
    }
    if (wasVisible) {
        ShowFindBar(win);
    }
}

// Position the bar at the far edge of the window so it doesn't cover the
// toolbar (issue #5739). The x is always the same as if the toolbar were hidden;
// only the y follows the toolbar: centered on the search icon when the toolbar
// is shown, else just below the frame top.
static void PositionFindBar(FindBarWnd* bar) {
    MainWindow* win = bar->win;
    Rect btn = GetToolbarButtonScreenRect(win, CmdFindFirst);
    Rect fr = HwndWindowRect(win->hwndFrame);
    // Align to the edge of the client area, not the outer window rect:
    // HwndWindowRect includes the resize border (and sits off-screen when maximized),
    // which pushed the bar a few pixels too far right (#5762).
    Rect frClient = HwndMapLtrClientRectToScreen(win->hwndFrame, HwndClientRect(win->hwndFrame));
    int cx = FindBarOnLeft(win) ? frClient.x : frClient.Right() - bar->barDx;
    int cy;
    if (btn.IsEmpty()) {
        cy = fr.y + bar->barDy;
    } else {
        cy = btn.y + (btn.dy / 2) - (bar->barDy / 2);
    }
    Rect r{cx, cy, bar->barDx, bar->barDy};
    r = ShiftRectToWorkArea(r, win->hwndFrame, true);
    SetWindowPos(bar->hwnd, HWND_TOP, r.x, r.y, r.dx, r.dy, SWP_NOACTIVATE);
}

void ShowCompactBar(MainWindow* win, bool focus) {
    // one find UI at a time: SearchUIFloating can change while the window is up
    if (IsFindWindowVisible(win)) {
        HideFindWindow(win);
    }
    TempStr term = CurrentFindTermTemp(win);
    if (!win->findBar) {
        win->findBar = CreateFindBar(win);
    }
    if (!win->findBar) {
        return;
    }
    FindBarWnd* bar = win->findBar;
    win->findEdit = bar->edit;    // make this the active find edit
    win->findPagesEdit = nullptr; // page range is only on the floating window
    if (len(term) > 0 && CbGetTextLen(win->findEdit) == 0) {
        bar->suppressTextChanged = true;
        win->findEdit->SetText(term);
        bar->suppressTextChanged = false;
    }
    // reflect the current match-case / whole-word state on the toggle buttons
    FindBarSetMatchCaseChecked(win, win->findMatchCase);
    FindBarSetMatchWholeWordChecked(win, win->findMatchWholeWord);
    PositionFindBar(bar);
    ShowWindow(bar->hwnd, focus ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (focus) {
        win->findEdit->SetFocus();
        CbEditSelectAll(win->findEdit);
    }
    // the restored term is only a starting point, not a search request: hitting
    // Ctrl+F must not re-run the last search behind the user's back
}

void HideFindBar(MainWindow* win, bool switchingTab) {
    win->searchStartMarked = false;
    // drop the cached results: they belong to this search/document and must not
    // be shown or navigated into after the find UI is reopened (e.g. on another
    // tab, which would carry the previous document's page/glyph coordinates)
    ClearFindMatches(win);
    if (win->ctrl) {
        // remove in-page find highlights in a chm / markdown webview
        // (no-op for other document types and the IE backend)
        win->ctrl->FindClear();
    }
    // drop the active TextSearch hit so closing find clears the highlight;
    // F3 still works (FindNext re-searches) and paints the new hit (#5802)
    if (DisplayModel* dm = win->AsFixed(); dm && !switchingTab) {
        if (dm->textSearch) {
            dm->textSearch->Reset();
        }
    }
    if (IsFindWindowVisible(win)) {
        HideFindWindow(win, switchingTab);
        return;
    }
    if (!win->findBar) {
        return;
    }
    AbortFinding(win, true);
    ShowWindow(win->findBar->hwnd, SW_HIDE);
    HwndSetFocus(win->hwndFrame);
    ScheduleRepaint(win, 0);
}

// note: the floating window is not anchored to the search icon, so "visible"
// here means specifically the compact bar (used to reposition it on move)
bool IsFindBarVisible(MainWindow* win) {
    return win->findBar && HwndIsVisible(win->findBar->hwnd);
}

// focus the find edit and select all text (Ctrl+F when find UI is already open)
// The find box under the names ng uses for its text field (FindBar.h).
TempStr FindEditTextTemp(MainWindow* win) {
    if (!win || !win->findEdit) {
        return {};
    }
    return win->findEdit->GetTextTemp();
}

int FindEditTextLen(MainWindow* win) {
    if (!win || !win->findEdit) {
        return 0;
    }
    return CbGetTextLen(win->findEdit);
}

void FindEditSetText(MainWindow* win, Str s) {
    if (win && win->findEdit) {
        win->findEdit->SetText(s);
    }
}

bool FindEditIsModified(MainWindow* win) {
    return win && win->findEdit && CbEditIsModified(win->findEdit);
}

void FindEditSetModified(MainWindow* win, bool modified) {
    if (win && win->findEdit) {
        CbEditSetModified(win->findEdit, modified);
    }
}

void FocusFindEditSelectAll(MainWindow* win) {
    if (!win->findEdit) {
        return;
    }
    win->findEdit->SetFocus();
    CbEditSelectAll(win->findEdit);
}

// drops the search field's history list; an empty one has nothing to show
void FindEditShowHistory(MainWindow* win) {
    if (win->findEdit && SendMessageW(win->findEdit->hwnd, CB_GETCOUNT, 0, 0) > 0) {
        SendMessageW(win->findEdit->hwnd, CB_SHOWDROPDOWN, TRUE, 0);
    }
}

bool IsFindHistoryOpen(MainWindow* win) {
    return win->findEdit && CbIsDropped(win->findEdit);
}

// Update both edits so changing between the compact and floating UI
// never resurrects the previous tab's query.
void SetTabFindInputs(MainWindow* win, Str text, Str pages) {
    if (!win->findEdit && len(text) > 0) {
        win->findBar = CreateFindBar(win);
    }
    if (auto* bar = win->findBar) {
        bar->suppressTextChanged = true;
        bar->edit->SetText(text);
        bar->suppressTextChanged = false;
    }
    SetTabFindWindowInputs(win, text, pages);
}

void FindBarSyncHistory(MainWindow* win) {
    if (win && win->findBar && win->findBar->edit) {
        ApplyFindHistory(win, win->findBar->edit);
    }
}

// switch the find UI between the compact toolbar overlay and the floating
// window (persists the choice in gSettings->searchUIFloating)
void ToggleFloatingFindUI(MainWindow* win) {
    struct FindUiSwitchState {
        MainWindow* win = nullptr;
        Str text;
        Str pages;
        int selStart = 0;
        int selEnd = 0;
        bool hasText = false;
    };
    Vec<FindUiSwitchState> states;
    for (MainWindow* w : gWindows) {
        if (!IsFindUIVisible(w)) {
            continue;
        }
        FindUiSwitchState state;
        state.win = w;
        if (w->findEdit) {
            state.hasText = true;
            state.text = str::Dup(w->findEdit->GetTextTemp());
            CbEditGetSelection(w->findEdit, state.selStart, state.selEnd);
        }
        if (w->findPagesEdit) {
            state.pages = str::Dup(w->findPagesEdit->GetTextTemp());
        }
        VecAppend(states, state);
    }

    for (FindUiSwitchState& state : states) {
        HideFindBar(state.win); // dispatches: hides whichever find UI is currently visible
    }

    gSettings->searchUIFloating = !gSettings->searchUIFloating;
    ScheduleSaveSettings();

    auto restore = [](FindUiSwitchState& state) {
        MainWindow* w = state.win;
        ShowFindBar(w); // shows the now-active UI and repoints win->findEdit
        if (state.hasText && w->findEdit) {
            w->findEdit->SetText(state.text); // restore text (re-runs the search)
        }
        if (len(state.pages) > 0 && w->findPagesEdit) {
            w->findPagesEdit->SetText(state.pages);
        }
        if (w->findEdit) {
            w->findEdit->SetFocus();
            // restore the caret/selection last, after Show/SetText reset it
            CbEditSelectText(w->findEdit, state.selStart, state.selEnd);
        }
    };
    // Restore the initiating window last so switching another window does not
    // steal focus from it.
    for (FindUiSwitchState& state : states) {
        if (state.win != win) {
            restore(state);
        }
    }
    for (FindUiSwitchState& state : states) {
        if (state.win == win) {
            restore(state);
        }
        str::Free(state.text);
        str::Free(state.pages);
    }
}

// Inspect the controls themselves, including hidden ones retained for reuse.
TempStr FindLanguageStateTemp(MainWindow* win) {
    WCHAR cue[256]{};
    bool ok = FindWindowLanguageMatches(win);
    if (auto* bar = win->findBar) {
        SendMessageW(bar->edit->hwnd, CB_GETCUEBANNER, (WPARAM)cue, dimof(cue));
        ok &= str::Eq(ToUtf8Temp(cue), Tr("Find"));
        for (auto* b : bar->btns) {
            ok &= str::Eq(b->tooltip, FindBarButtonTooltip(b->id));
        }
    }
    auto matches = [&](Edit* edit, Str expected) {
        if (!edit) {
            return true;
        }
        SendMessageW(edit->hwnd, EM_GETCUEBANNER, (WPARAM)cue, dimof(cue));
        return str::Eq(ToUtf8Temp(cue), expected);
    };
    ok &= matches(win->tocFilterEdit, Tr("Search Bookmarks"));
    ok &= matches(win->favFilterEdit, Tr("Search Favorites"));
    if (win->findEdit) {
        SendMessageW(win->findEdit->hwnd, CB_GETCUEBANNER, (WPARAM)cue, dimof(cue));
    }
    return fmt("cue=%s translated=%d\n", ToUtf8Temp(cue), ok ? 1 : 0);
}

void FindEditGetSelection(MainWindow* win, int& start, int& end) {
    start = end = 0;
    if (win->findEdit) {
        CbEditGetSelection(win->findEdit, start, end);
    }
}

void FindBarLanguageChanged(MainWindow* win) {
    auto* w = win->findBar;
    if (!w) {
        return;
    }
    CbSetCueBanner(w->edit, Tr("Find"));
    for (auto* b : w->btns) {
        b->SetTooltip(FindBarButtonTooltip(b->id));
    }
    // the bar is not a child of the frame, which changes its own direction
    if (WindowSetRtl(w, IsUIRtl())) {
        w->Layout(w->barDx);
        FindBarReposition(win);
    }
}

// reposition over the search toolbar icon (no-op if not visible)
void FindBarReposition(MainWindow* win) {
    if (!IsFindBarVisible(win)) {
        return;
    }
    // the current document may not support find (e.g. switched to an
    // image-only doc / CHM); don't leave an orphaned, inert bar floating
    if (!NeedsFindUI(win)) {
        HideFindBar(win);
        return;
    }
    PositionFindBar(win->findBar);
}

// Widen the status slot only when a bigger count needs it. Relaying out on
// every status change resized the search field, and a combo box re-sets its
// edit's text on WM_SIZE - selecting all of it under the typing user (#6068).
bool FindBarWnd::UpdateStatusWidth(int totalHits, bool capped) {
    if (!statusBox || totalHits < 0) {
        return false;
    }
    int dx = FindStatusDx(status->font, totalHits, capped);
    if (statusBox->dx == dx) {
        return false;
    }
    statusBox->dx = dx;
    statusTotalHits = totalHits;
    statusCapped = capped;
    return true;
}

// show n/m or "No matches" style status in the bar
void FindBarSetStatus(MainWindow* win, Str s, int totalHits) {
    if (gSettings->searchUIFloating) {
        FindWindowSetStatus(win, s, totalHits);
        return;
    }
    FindBarWnd* bar = win->findBar;
    if (!bar || !bar->status) {
        return;
    }
    Str text = s ? s : StrL("");
    bool capped = str::EndsWith(text, StrL("+"));
    bool widthChanged = bar->UpdateStatusWidth(totalHits, capped);
    bar->status->SetText(text);
    if (!widthChanged) {
        bar->status->Invalidate();
        return;
    }
    if (bar->barDx > 0) {
        bar->Layout(bar->barDx);
    } else {
        bar->Layout();
    }
}

// idx into FindBarWnd::btns
constexpr int kBtnMatchCase = 2;
constexpr int kBtnMatchWholeWord = 3;
static_assert(kFindBarBtnCmds[kBtnMatchCase] == CmdFindToggleMatchCase);
static_assert(kFindBarBtnCmds[kBtnMatchWholeWord] == CmdFindToggleMatchWholeWord);

static void FindBarSetBtnChecked(MainWindow* win, int idx, bool checked) {
    if (!win->findBar) {
        return;
    }
    VirtIconButton* b = win->findBar->btns[idx];
    if (!b || b->isSelected == checked) {
        return;
    }
    b->isSelected = checked;
    b->Invalidate();
}

// reflect match-case toggle state on the bar's button
void FindBarSetMatchCaseChecked(MainWindow* win, bool checked) {
    if (gSettings->searchUIFloating) {
        FindWindowSetMatchCaseChecked(win, checked);
        return;
    }
    FindBarSetBtnChecked(win, kBtnMatchCase, checked);
}

// reflect match-whole-word toggle state on the bar's button
void FindBarSetMatchWholeWordChecked(MainWindow* win, bool checked) {
    if (gSettings->searchUIFloating) {
        FindWindowSetMatchWholeWordChecked(win, checked);
        return;
    }
    FindBarSetBtnChecked(win, kBtnMatchWholeWord, checked);
}
