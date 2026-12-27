/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's FindBar.cpp - the Chrome-style compact find bar and the
// dispatcher that picks between it and the floating window (FindWindow.cpp)
// on SearchUIFloating. orig builds the bar as a WS_POPUP window owned by the
// frame, laid out with HBox / Padding and drawn with virtual controls; here it
// is one gpui card, absolutely positioned at the right edge of the frame the
// way orig's PositionFindBar places the popup. Same contents and order: find
// box, "n / m" status, previous, next, match case, match whole word, pop out,
// close.

#include "gui/GpuiBridge.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "TextSelection.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "Commands.h"
#include "ShortcutParse.h"
#include "Accelerators.h"
#include "Translations.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "SearchAndDDE.h"
#include "Toolbar.h"
#include "SvgIcons.h"
#include "FindBar.h"
#include "gui/Sidebar.h"
#include "FindWindow.h"
#include "AppHelpersCommon.h"
#include "PdfTools.h"
#include "FindWindowCommon.h"

#include "SumatraLog.h"

struct FindBarView;

// ng: one view entity per window (step 10b)
struct FindBarUI {
    gp::Entity<FindBarView> view;
    // orig's search field is an editable drop-down with the find history
    DialogSelect ddHistory;
    int historyLen = -1;
    Str historyFirst; // owned
    gp::Bounds cardBounds{};
    // where in the grip the drag started, so the edge does not jump to the cursor
    float gripGrabDx = 0;
    // Small-input font and the bar's pixel height at the current frame DPI
    int editFontPx = 14;
    int barDy = 0;
};

FindBar::~FindBar() {
    FindFreeUi(status, ui);
}

// --- the find box -----------------------------------------------------------

static gp::App* WinApp(MainWindow* win) {
    return win && win->gpuiWin ? win->gpuiWin->app : nullptr;
}

gp::InputState* EnsureFindEdit(MainWindow* win) {
    if (win->findEdit) {
        return win->findEdit;
    }
    auto* s = new gp::InputState();
    s->focus = gp::FocusHandleNew(WinApp(win));
    gp::InputSetPlaceholder(s, ToGpui(Tr("Find")));
    win->findEdit = s;
    return s;
}

TempStr FindEditTextTemp(MainWindow* win) {
    if (!win || !win->findEdit) {
        return {};
    }
    return str::DupTemp(FromGpui(gp::InputValue(win->findEdit)));
}

int FindEditTextLen(MainWindow* win) {
    if (!win || !win->findEdit) {
        return 0;
    }
    return gp::InputValue(win->findEdit).len;
}

void FindEditSetText(MainWindow* win, Str s) {
    gp::InputState* edit = EnsureFindEdit(win);
    if (str::Eq(FromGpui(gp::InputValue(edit)), s)) {
        return;
    }
    gp::InputSetValue(edit, ToGpui(s));
    // win32's WM_SETTEXT clears the edit's modify flag, and InputSetValue()
    // emits no change event, so the notification orig gets is sent here
    FindEditSetModified(win, false);
    OnFindBarTextChanged(win);
}

bool FindEditIsModified(MainWindow* win) {
    return win && win->findBar && win->findBar->editModified;
}

void FindEditSetModified(MainWindow* win, bool modified) {
    if (win && win->findBar) {
        win->findBar->editModified = modified;
    }
}

bool IsFindEditFocused(MainWindow* win) {
    gp::Window* host = FindWindowHostGpui(win);
    if (!win || !win->findEdit || !host || !FindWindowHasKeyboard(win)) {
        return false;
    }
    return gp::FocusHandleIsFocused(host, win->findEdit->focus);
}

// The find box is a gpui input. Tests set the text, place the caret, and
// press Enter through the same path as the bar.
TempStr FindEditTestTemp(MainWindow* win, Str action, Str arg, int* exitCodeOut) {
    auto fail = [&](Str msg) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return msg;
    };
    if (!win) {
        return fail(StrL("NOTREADY no-window"));
    }
    if (str::Eq(action, StrL("set"))) {
        if (!IsFindUIVisible(win)) {
            ShowFindBar(win);
        }
        FindEditSetText(win, arg);
    } else if (str::Eq(action, StrL("caret"))) {
        gp::InputState* edit = win->findEdit;
        if (!edit) {
            return fail(StrL("no find edit"));
        }
        int n = ParseInt(arg);
        int nChars = FindEditTextLen(win);
        if (n < 0) {
            n = 0;
        }
        if (n > nChars) {
            n = nChars;
        }
        edit->selectedRange = gp::Selection{n, n};
        edit->selectionReversed = false;
    } else if (str::Eq(action, StrL("enter"))) {
        // same as FindBarView::OnInput on PressEnter
        if (!FindFlushPendingSearch(win)) {
            FindNext(win);
        }
    } else {
        return fail(StrL("bad action"));
    }

    gp::InputState* edit = win->findEdit;
    int caret = edit ? gp::InputCursor(edit) : -1;
    int selStart = edit ? edit->selectedRange.start : -1;
    int selEnd = edit ? edit->selectedRange.end : -1;
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return fmt("text='%s' caret=%d sel=%d,%d visible=%d", FindEditTextTemp(win), caret, selStart, selEnd,
               IsFindUIVisible(win) ? 1 : 0);
}

// focus the find edit and select all text (Ctrl+F when find UI is already open)
void FocusFindEditSelectAll(MainWindow* win) {
    if (!win || !win->findBar) {
        return;
    }
    win->findBar->wantFocus = true;
    win->findBar->wantSelectAll = true;
    AppShellInvalidate(win);
}

// --- public API -------------------------------------------------------------

void DeleteFindBar(MainWindow* win) {
    delete win->findBar;
    win->findBar = nullptr;
    delete win->findEdit;
    win->findEdit = nullptr;
}

// the compact overlay half of ShowFindBar
void ShowCompactBar(MainWindow* win, bool focus) {
    // one find UI at a time: SearchUIFloating can change while the window is up
    if (IsFindWindowVisible(win)) {
        HideFindWindow(win);
    }
    TempStr term = CurrentFindTermTemp(win);
    if (!win->findBar) {
        win->findBar = new FindBar();
    }
    EnsureFindEdit(win);
    if (len(term) > 0 && FindEditTextLen(win) == 0) {
        // the restored term is only a starting point, not a search request:
        // hitting Ctrl+F must not re-run the last search behind the user's back
        gp::InputSetValue(win->findEdit, ToGpui(term));
    }
    win->findBar->visible = true;
    win->findBar->wantFocus = focus;
    win->findBar->wantSelectAll = focus;
    AppShellInvalidate(win);
}

void HideFindBar(MainWindow* win, bool switchingTab) {
    win->searchStartMarked = false;
    // drop the cached results: they belong to this search/document and must not
    // be shown or navigated into after the find UI is reopened (e.g. on another
    // tab, which would carry the previous document's page/glyph coordinates)
    ClearFindMatches(win);
    if (win->ctrl) {
        // remove in-page find highlights in a chm / markdown webview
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
    if (!win->findBar || !win->findBar->visible) {
        return;
    }
    AbortFinding(win, true);
    win->findBar->visible = false;
    win->findBar->wantFocus = false;
    if (win->findEdit && win->gpuiWin) {
        InputBlurWhereFocused(win->findEdit, win->gpuiWin);
    }
    AppShellInvalidate(win);
}

bool IsFindBarVisible(MainWindow* win) {
    return win && win->findBar && win->findBar->visible;
}

// switch the find UI between the compact overlay and the floating window
// (persists the choice in gSettings->searchUIFloating). orig carries the text,
// the selection and the page range across for every window that has find open.
void ToggleFloatingFindUI(MainWindow* win) {
    struct FindUiSwitchState {
        MainWindow* win = nullptr;
        Str text;
        Str pages;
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
            state.text = str::Dup(FindEditTextTemp(w));
        }
        if (w->findPagesEdit) {
            state.pages = str::Dup(FromGpui(gp::InputValue(w->findPagesEdit)));
        }
        VecAppend(states, state);
    }

    for (FindUiSwitchState& state : states) {
        HideFindBar(state.win); // dispatches: hides whichever find UI is up
    }

    gSettings->searchUIFloating = !gSettings->searchUIFloating;
    ScheduleSaveSettings();

    auto restore = [](FindUiSwitchState& state) {
        MainWindow* w = state.win;
        ShowFindBar(w); // shows the now-active UI
        if (state.hasText && w->findEdit) {
            FindEditSetText(w, state.text); // restores the text, re-runs the search
        }
        if (len(state.pages) > 0 && w->findPagesEdit) {
            gp::InputSetValue(w->findPagesEdit, ToGpui(state.pages));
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

// rebuild the bar's gpui view (theme change) without dropping the hidden term
void RecreateFindBar(MainWindow* win) {
    if (!win || !win->findBar) {
        return;
    }
    AbortFinding(win, true);
    bool wasVisible = win->findBar->visible;
    delete win->findBar->ui;
    win->findBar->ui = nullptr;
    if (wasVisible) {
        ShowFindBar(win);
    }
}

TempStr FindLanguageStateTemp(MainWindow* win) {
    auto* edit = win->findEdit;
    Str cue = edit ? FromGpui(edit->placeholder) : Str{};
    bool ok = str::Eq(cue, Tr("Find")) && SidebarLanguageMatches(win);
    return fmt("cue=%s translated=%d\n", cue, ok ? 1 : 0);
}

void FindEditGetSelection(MainWindow* win, int& start, int& end) {
    auto sel = win->findEdit ? win->findEdit->selectedRange : gp::Selection{};
    start = sel.start;
    end = sel.end;
}

void FindBarLanguageChanged(MainWindow* win) {
    // The compact bar and the floating window share this input.
    if (win->findEdit) {
        gp::InputSetPlaceholder(win->findEdit, ToGpui(Tr("Find")));
    }
}

// the current document may not support find (e.g. switched to an image-only
// doc); don't leave an orphaned, inert bar floating
void FindBarReposition(MainWindow* win) {
    if (!IsFindBarVisible(win)) {
        return;
    }
    if (!NeedsFindUI(win)) {
        HideFindBar(win);
    }
}

// show n/m or "No matches" style status in the bar
void FindBarSetStatus(MainWindow* win, Str s, int totalHits) {
    if (IsFindWindowVisible(win)) {
        FindWindowSetStatus(win, s, totalHits);
        return;
    }
    FindBar* bar = win->findBar;
    if (!bar) {
        return;
    }
    Str text = s ? s : StrL("");
    bar->statusCapped = str::EndsWith(text, StrL("+"));
    if (totalHits >= 0) {
        bar->statusTotalHits = totalHits;
    }
    str::ReplaceWithCopy(&bar->status, text);
    AppShellInvalidate(win);
}

// --- the gpui card ----------------------------------------------------------

// gpui's Small input font, and the Small icon button (1.5rem) at 96 DPI
constexpr int kFindBarFontPx = 14;
constexpr int kFindBarRowPx = 24;
struct FindBarView {
    MainWindow* win = nullptr;

    static void OnInput(FindBarView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnCmd(FindBarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId);
    static void OnCmdUp(FindBarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t cmdId);
    static void OnGripDown(FindBarView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev);
    static void OnGripDrag(FindBarView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
};

static int FindBarEditDx(FindBar* bar) {
    return bar->editDx > 0 ? bar->editDx : DpiScale(kFindBarDefaultEditDx);
}

// The bar goes to the far end of the window: the right edge, or the left one for
// a right-to-left UI, unless the sidebar is there (#6785)
static bool FindBarOnLeft(MainWindow* win) {
    const auto& ui = win->uiState;
    if (ui.tocVisible || ui.middleVisible || ui.favVisible) {
        return AppShellSidebarOnRight();
    }
    return IsUIRtl();
}

void FindBarView::OnGripDown(FindBarView* self, gp::Ctx*, const gp::MouseDownEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win) || !win->findBar || !win->findBar->ui) {
        return;
    }
    FindBarUI* ui = win->findBar->ui;
    ui->gripGrabDx = FindBarOnLeft(win) ? ui->cardBounds.Right() - ev->x : ev->x - ui->cardBounds.x;
}

// One end of the bar is pinned to the frame. Drag the other to resize.
void FindBarView::OnGripDrag(FindBarView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win) || !win->findBar || !win->findBar->ui) {
        return;
    }
    FindBar* bar = win->findBar;
    FindBarUI* ui = bar->ui;
    if (ui->cardBounds.w <= 0) {
        return;
    }
    int currDx = FindBarEditDx(bar);
    bool onLeft = FindBarOnLeft(win);
    float space = onLeft ? win->frameRc.dx - ui->cardBounds.Right() : ui->cardBounds.x;
    float mouse = onLeft ? win->frameRc.dx - ev->event.x : ev->event.x;
    int dx = currDx + (int)(space - mouse + ui->gripGrabDx);
    int maxDx = currDx + (int)space;
    dx = limitValue(dx, DpiScale(kFindBarMinEditDx), std::max(DpiScale(kFindBarMinEditDx), maxDx));
    if (dx == currDx) {
        return;
    }
    bar->editDx = dx;
    AppShellInvalidate(win);
    gp::Notify(cx);
}

void FindBarView::OnInput(FindBarView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (ev->kind == gp::InputEventKind::PressEnter) {
        // Enter forces a pending debounced search to start now (find the first
        // match) instead of advancing to the next one (issue #4626)
        if (!FindFlushPendingSearch(win)) {
            if (ev->shift) {
                FindPrev(win);
            } else {
                FindNext(win);
            }
        }
        gp::Notify(cx);
        return;
    }
    if (ev->kind != gp::InputEventKind::Change) {
        return;
    }
    FindEditSetModified(win, true);
    OnFindBarTextChanged(win);
    gp::Notify(cx);
}

void FindBarView::OnCmdUp(FindBarView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev, int64_t cmdId) {
    if (ev->button != gp::MouseButton::Right && ev->button != gp::MouseButton::Middle) {
        return;
    }
    gp::ClickEvent click;
    click.button = ev->button;
    OnCmd(self, cx, &click, cmdId);
}

void FindBarView::OnCmd(FindBarView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    switch ((int)cmdId) {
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
            ShowPdfLayoutDialog(win, (int)cmdId);
            break;
        case kFindBarPinCmdId:
            ToggleFloatingFindUI(win);
            break;
        case kFindBarCloseCmdId:
            HideFindBar(win);
            break;
        default:
            break;
    }
    gp::Notify(cx);
}

// tooltip text for the bar's buttons: "Find Next (F3)"
static TempStr AppendCmdAccel(Str base, int cmd) {
    TempStr accel = AppendAccelKeyToMenuStringTemp({}, cmd);
    if (len(accel) == 0) {
        return str::DupTemp(base);
    }
    return str::JoinTemp(base, fmt(" (%s)", Str(accel.s + 1, len(accel) - 1))); // +1 skips the leading \t
}

void FindBarApplyDpi(MainWindow* win) {
    if (!win || !win->findBar) {
        return;
    }
    FindBar* bar = win->findBar;
    if (!bar->ui) {
        bar->ui = new FindBarUI();
    }
    int row = AppShellDpiPx(win, kFindBarRowPx);
    int pad = AppShellDpiPx(win, kFindBarPadding);
    bar->ui->editFontPx = AppShellDpiPx(win, kFindBarFontPx);
    // 1px border on each side stays 1px; gpui does not scale Border()
    bar->ui->barDy = row + (2 * pad) + 2;
}

int FindBarFontHeight(MainWindow* win) {
    if (!IsFindBarVisible(win)) {
        return 0;
    }
    FindBarApplyDpi(win);
    return win->findBar->ui->editFontPx;
}

int FindBarWindowHeight(MainWindow* win) {
    if (!IsFindBarVisible(win)) {
        return 0;
    }
    FindBarApplyDpi(win);
    return win->findBar->ui->barDy;
}

static gp::El* BarButton(FindBar* bar, gp::Ctx* cx, Str id, gp::IconName icon, Str label, Str tooltip, int cmdId,
                         bool selected, int rowPx, const char* svg = nullptr) {
    gpc::Button* b = gpc::Button::New(cx, GpuiDup(cx->a, id))
                         ->Ghost()
                         ->Compact()
                         ->WithSize(gp::UiSize::Small)
                         ->Size((float)rowPx)
                         ->Selected(selected)
                         ->Tooltip(GpuiDup(cx->a, tooltip))
                         ->OnClick(gp::ListenTo(bar->ui->view, &FindBarView::OnCmd, (intptr_t)cmdId));
    if (svg) {
        b->Icon(gpc::ButtonIcon::New(cx, gpc::Icon::Empty(cx)->Data(ToGpui(Str(svg)))));
    } else if (icon != gp::IconName::None) {
        b->Icon(icon);
    } else {
        b->Label(GpuiDup(cx->a, label));
    }
    // orig's VirtButton fires for any mouse button
    return b->IntoEl()->OnMouseUp(gp::ListenTo(bar->ui->view, &FindBarView::OnCmdUp, (intptr_t)cmdId));
}

gp::El* FindBarBuild(MainWindow* win, gp::Ctx* cx) {
    FindBar* bar = win->findBar;
    if (!bar || !bar->visible) {
        return nullptr;
    }
    if (!bar->ui) {
        bar->ui = new FindBarUI();
    }
    if (!bar->ui->view.IsValid()) {
        bar->ui->view = gp::EntityNewState<FindBarView>(cx->app);
    }
    auto* view = (FindBarView*)gp::EntityGet(cx->app, bar->ui->view.id);
    view->win = win;

    gp::InputState* edit = EnsureFindEdit(win);
    edit->onChange = gp::ListenTo(bar->ui->view, &FindBarView::OnInput);

    const gp::Theme& th = gp::ThemeNow(cx->app);
    FindBarApplyDpi(win);
    int rowPx = AppShellDpiPx(win, kFindBarRowPx);
    float pad = (float)AppShellDpiPx(win, kFindBarPadding);
    float gap = (float)AppShellDpiPx(win, kFindBarGap);
    gp::El* card = gp::Div(cx->a)
                       ->FlexRowDir(cx->app)
                       ->ItemsCenter()
                       ->Gap(gap)
                       ->Pad(pad)
                       ->Bg(th.tokens.popover)
                       ->Border(1, th.border);

    // orig's ApplyFindHistory
    FindBarUI* ui = bar->ui;
    const StrVec& history = FindHistory(win);
    Str first = len(history) > 0 ? history[0] : Str{};
    if (!ui->ddHistory.app) {
        ui->ddHistory.Init(cx->app);
    }
    if (ui->historyLen != len(history) || !str::Eq(ui->historyFirst, first)) {
        ui->historyLen = len(history);
        str::ReplaceWithCopy(&ui->historyFirst, first);
        ui->ddHistory.SetItems(history, -1);
    }
    if (win->findHistoryWantOpen) {
        win->findHistoryWantOpen = false;
        ui->ddHistory.OpenCombo();
    }
    // picking an entry out of the open history list is a search request;
    // walking the list with the arrow keys only fills the box, and waits for
    // Enter
    if (ui->ddHistory.TakeComboListPick()) {
        FindEditSetModified(win, true);
        OnFindBarTextChanged(win);
        FindFlushPendingSearch(win);
    }
    ui->ddHistory.TakeComboPicked();
    card->Child(ui->ddHistory.BuildCombo(cx, StrL("find-edit"), edit, (float)FindBarEditDx(bar), false, (float)rowPx,
                                         (float)ui->editFontPx));

    float statusDx = FindStatusSlotDx(bar->statusTotalHits, bar->statusCapped);
    card->Child(gp::Div(cx->a)->MinW(statusDx)->Child(
        gp::TextEl(cx->a, GpuiDup(cx->a, bar->status))->Font(12)->Fg(th.mutedFg)));

    card->Child(BarButton(bar, cx, StrL("find-prev"), gp::IconName::ChevronUp, {},
                          AppendCmdAccel(Tr("Find Previous"), CmdFindPrev), CmdFindPrev, false, rowPx));
    card->Child(BarButton(bar, cx, StrL("find-next"), gp::IconName::ChevronDown, {},
                          AppendCmdAccel(Tr("Find Next"), CmdFindNext), CmdFindNext, false, rowPx));
    card->Child(BarButton(bar, cx, StrL("find-case"), gp::IconName::None, {},
                          AppendCmdAccel(Tr("Match Case"), CmdFindToggleMatchCase), CmdFindToggleMatchCase,
                          win->findMatchCase, rowPx, gIconMatchCase));
    card->Child(BarButton(bar, cx, StrL("find-word"), gp::IconName::None, {},
                          AppendCmdAccel(Tr("Match Whole Word"), CmdFindToggleMatchWholeWord),
                          CmdFindToggleMatchWholeWord, win->findMatchWholeWord, rowPx, gIconMatchWholeWord));
    if (!OS_WASM && win->CurrentTab() && IsPdfDoc(win->CurrentTab())) {
        card->Child(BarButton(bar, cx, StrL("find-replace"), gp::IconName::None, {},
                              AppendCmdAccel(Tr("Find and Replace"), CmdFindReplace), CmdFindReplace, false, rowPx,
                              gIconEditAnnotations));
        card->Child(BarButton(bar, cx, StrL("find-redact"), gp::IconName::None, {}, Tr("Find and Redact"),
                              CmdFindRedact, false, rowPx, gIconAnnotRedact));
    }
    card->Child(BarButton(bar, cx, StrL("find-pin"), gp::IconName::ExternalLink, {}, Tr("Open in a window"),
                          kFindBarPinCmdId, false, rowPx));
    card->Child(
        BarButton(bar, cx, StrL("find-close"), gp::IconName::Close, {}, Tr("Close"), kFindBarCloseCmdId, false, rowPx));

    // orig's PositionFindBar: an edge of the frame's client area, and
    // vertically centered on the toolbar's search button when there is one
    float top = (float)win->canvasRc.y + pad;
    Rect btn = GetToolbarButtonRect(win, CmdFindFirst);
    if (!btn.IsEmpty()) {
        // the bar is one row of small controls plus its padding
        float barDy = (float)bar->ui->barDy;
        top = (float)btn.y + ((float)btn.dy / 2) - (barDy / 2);
    }
    bool onLeft = FindBarOnLeft(win);
    card->Absolute()->Top(top)->BoundsOut(&bar->ui->cardBounds);
    if (onLeft) {
        card->Left(pad);
    } else {
        card->Right(pad);
    }

    // orig's HTLEFT / HTRIGHT strip: the edge that isn't pinned is a sizing border
    gp::El* grip = gp::Div(cx->a)
                       ->W((float)AppShellDpiPx(win, kFindBarResizeGripDx))
                       ->H(gp::kFill)
                       ->Cursor(gp::CursorKind::ResizeLeftRight)
                       ->PathClick(GStrL("find-grip"))
                       ->OnMouseDown(gp::ListenTo(bar->ui->view, &FindBarView::OnGripDown))
                       ->OnDrag(GStrL("sumatra-find-grip"))
                       ->OnDragMove(gp::ListenTo(bar->ui->view, &FindBarView::OnGripDrag));
    grip->Absolute()->Top(0);
    if (onLeft) {
        grip->Right(0);
    } else {
        grip->Left(0);
    }
    card->Child(grip);

    if (bar->wantFocus) {
        bar->wantFocus = false;
        gp::InputFocus(edit, cx->app, cx->win);
        if (bar->wantSelectAll) {
            bar->wantSelectAll = false;
            gp::InputSelectAll(edit, cx->app, cx->win);
        }
    }
    return card;
}

// orig pushes the toggle state and the history into its win32 controls; the
// gpui bar is rebuilt from MainWindow state every frame
void FindBarSetMatchCaseChecked(MainWindow*, bool) {}

void FindBarSetMatchWholeWordChecked(MainWindow*, bool) {}

void FindEditShowHistory(MainWindow* win) {
    win->findHistoryWantOpen = true;
    AppShellInvalidate(win);
}

bool IsFindHistoryOpen(MainWindow* win) {
    if (win->findBar && win->findBar->ui && win->findBar->ui->ddHistory.comboOpen) {
        return true;
    }
    return FindWindowHistoryOpen(win);
}

void FindBarSyncHistory(MainWindow* win) {
    if (win->findBar && win->findBar->ui) {
        win->findBar->ui->historyLen = -1;
    }
}
