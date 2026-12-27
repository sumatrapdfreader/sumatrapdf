/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's AnnotFilterToolbar.cpp - the annotation list: a filter box, the
// annotations that match it and the Delete / Discard / Save / Save As buttons,
// with the filter-syntax cheat sheet under them. orig puts it in a resizable
// tool window; so does this where the platform can (gui/ToolWindow.h), and
// elsewhere it is a card centered in the frame, with the same rows, the same
// buttons and the same debounced "selecting a row selects the annotation on
// the page" behaviour. The list is orig's VirtListBox in
// multi-select mode: its selection functions are ported below under their
// names, and only the rows in view are built, in a gpui scroll container.

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"
#include "base/File.h"
#include "base/UITask.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "Annotation.h"
#include "PdfDate.h"
#include "AnnotSearch.h"
#include "FilterUtil.h"
#include "FilterHighlightDraw.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "Translations.h"
#include "Commands.h"
#include "SvgIcons.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Toolbar.h"
#include "Menu.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "AnnotFilterToolbarCommon.h"
#include "AnnotationsExport.h"
#include "AppHelpersCommon.h"

#include "SumatraLog.h"

// ng: the card gives up rows before it grows past a short frame
constexpr int kMinListLines = 3;
// everything in the card but the list: caption, filter, buttons, help, margins
constexpr int kCardChromeDy = 340;
// orig's sizes: the app font (9 pt), a list row 4 taller than its text, an
// edit, a button 2 above and below its text, a line of the cheat sheet
constexpr int kRowDy = 19;
constexpr float kListFontSize = 12;
constexpr float kEditDy = 17;
constexpr float kBtnDy = 19;
constexpr float kNoteLineDy = 15;
// the eye and "?" beside the filter; not commands, so OnCmd tells them apart
constexpr int kNoteToggleCmdId = -2;
constexpr int kSyntaxHelpCmdId = -3;
constexpr int kExpandToggleCmdId = -4;
constexpr int kFollowToggleCmdId = -5;
constexpr float kListBorderDx = 1;
// orig's window: 360 x 540 beside the frame, never smaller than its content
constexpr int kFloatWinDx = 360;
constexpr int kFloatWinDy = 540;
constexpr int kFloatWinMinClientDx = 256;
constexpr int kFloatWinMinClientDy = 2 * kFloatWinPadding + 300;
constexpr int kScrollbarDx = 10;

// which part of the card a key was typed into
enum class AnnotListFocus {
    List,
    Filter
};

struct AnnotFilterToolbar : AnnotFilterToolbarBase {
    bool visible = false;
    bool wantFocus = false;
    // orig's list is a focusable control; here it is drawn, not focused, so
    // the frame has the focus and this flag sends the keys to the list
    bool listFocused = false;
    // orig's window, where the platform can have one; null: a card in the frame
    ToolWindow* tw = nullptr;
    gp::InputState* edit = nullptr;
    Str filterText; // owned
    AnnotMatchOpts filter;
    StrVec filterWords;
    // orig's VirtListBox: the caret, the Shift anchor and one flag per row
    int sel = -1;
    int anchor = -1;
    Vec<u8> selected;
    // per-row heights in dips while the expanded view is on (AnnotationsWindowExpanded),
    // measured each build; empty rows mean uniform RowDy() rows
    Vec<float> rowHeights;
    float rowsTotalDy = 0;
    float scrollY = 0;
    int viewRows = kMaxListLines;
    // the page the list was last scrolled to by AnnotationsWindowFollowPage,
    // and the scroll position that left (-1: none)
    int followedPage = 0;
    float followedScrollY = -1;
    gp::Bounds listBounds{};
    gp::Bounds cardBounds{};
    gp::Bounds noteBounds{};
    // the splitter bar above the note preview
    gp::Bounds splitterBounds{};
    gp::Bounds saveNewBounds{};
    Countdown selectPending;
    // the row context menu, and the row it is for
    MenuModel* menu = nullptr;
    int menuIdx = -1;
    gp::Entity<gp::PopupMenuState> menuPopup;

    ~AnnotFilterToolbar() {
        str::Free(filterText);
        DeleteMenuModel(menu);
    }
};

static void OnListSelectionChanged(AnnotFilterToolbar*);

static AnnotFilterToolbar* GetOrCreate(MainWindow* win) {
    if (!win) {
        return nullptr;
    }
    if (!win->annotFilterToolbar) {
        auto* f = new AnnotFilterToolbar();
        f->win = win;
        win->annotFilterToolbar = f;
    }
    return win->annotFilterToolbar;
}

// the gpui window the list is drawn in: its own, or the frame's
static gp::Window* HostWindow(AnnotFilterToolbar* f) {
    if (!f || !f->win) {
        return nullptr;
    }
    return f->tw ? ToolWindowGpui(f->tw) : f->win->gpuiWin;
}

// the edit is the focused element of its window (which may not be the active
// window)
static bool FilterHasHostFocus(AnnotFilterToolbar* f) {
    gp::Window* host = HostWindow(f);
    if (!f || !f->edit || !f->visible || !host) {
        return false;
    }
    return gp::FocusHandleIsFocused(host, f->edit->focus);
}

// orig's edit->IsFocused(): it has the keyboard
static bool IsFilterFocused(AnnotFilterToolbar* f) {
    if (!FilterHasHostFocus(f)) {
        return false;
    }
    return !f->tw || ToolWindowIsActive(f->tw);
}

// orig's list takes the focus when pressed. ng: it is drawn, not focused, so
// the edit loses the focus and a flag sends the keys to the list
static void FocusList(AnnotFilterToolbar* f) {
    if (!f->tw) {
        if (!f->listFocused) {
            AppShellFocusFrame(f->win);
        }
        f->listFocused = true;
        return;
    }
    gp::Window* host = HostWindow(f);
    if (host && host->input) {
        gp::InputBlur(host->input, host->app, host);
    }
    f->listFocused = true;
}

// orig's HwndSetFocus(hwndCanvas): the document takes the keys. The list
// stays open; the filter edit must not keep them.
static void FocusDocument(AnnotFilterToolbar* f) {
    gp::Window* host = HostWindow(f);
    if (f->tw && host && host->input) {
        gp::InputBlur(host->input, host->app, host);
        AppShellActivateWindow(f->win);
    }
    AppShellFocusFrame(f->win);
}

// --- the list: orig's VirtListBox with multiSelect ----------------------------

static int ItemsCount(AnnotFilterToolbar* f) {
    return len(f->visibleAnnots);
}

static float RowDy() {
    return (float)DpiScale(kRowDy);
}

// whole rows only, like orig's UsableDy()
static float ViewDy(AnnotFilterToolbar* f) {
    return (float)f->viewRows * RowDy();
}

// orig's VirtListBox var-row helpers: the measured heights, when the expanded
// view has them for every row
static bool ExpandedRows(AnnotFilterToolbar* f) {
    return gSettings->annotationsWindowExpanded && len(f->rowHeights) == ItemsCount(f);
}

static float ContentDy(AnnotFilterToolbar* f) {
    return ExpandedRows(f) ? f->rowsTotalDy : (float)ItemsCount(f) * RowDy();
}

static float RowTopAt(AnnotFilterToolbar* f, int idx) {
    if (!ExpandedRows(f)) {
        return (float)idx * RowDy();
    }
    float y = 0;
    for (int i = 0; i < idx; i++) {
        y += f->rowHeights[i];
    }
    return y;
}

static float RowDyAt(AnnotFilterToolbar* f, int idx) {
    return ExpandedRows(f) ? f->rowHeights[idx] : RowDy();
}

// the row at content offset y; ItemsCount() when y is below the last row
static int RowFromY(AnnotFilterToolbar* f, float y) {
    if (!ExpandedRows(f)) {
        return (int)(y / RowDy());
    }
    float top = 0;
    int n = ItemsCount(f);
    for (int i = 0; i < n; i++) {
        top += f->rowHeights[i];
        if (y < top) {
            return i;
        }
    }
    return n;
}

static float MaxScrollY(AnnotFilterToolbar* f) {
    return std::max(ContentDy(f) - ViewDy(f), 0.f);
}

static void ScrollTo(AnnotFilterToolbar* f, float y) {
    f->scrollY = std::max(0.f, std::min(y, MaxScrollY(f)));
}

static void EnsureVisible(AnnotFilterToolbar* f, int idx) {
    if (idx < 0 || idx >= ItemsCount(f)) {
        return;
    }
    float top = RowTopAt(f, idx);
    float dy = RowDyAt(f, idx);
    if (top < f->scrollY) {
        ScrollTo(f, top);
        return;
    }
    if (top + dy > f->scrollY + ViewDy(f)) {
        // a row taller than the view scrolls to its top
        ScrollTo(f, dy > ViewDy(f) ? top : top + dy - ViewDy(f));
    }
}

// orig's FollowCurrentPage (AnnotationsWindowFollowPage): scroll the first
// annotation on the page being read (or the next one) to the top; the
// selection stays, and a selected row on that page isn't moved
static void FollowCurrentPage(AnnotFilterToolbar* f, bool force) {
    if (!f || !f->visible || !gSettings->annotationsWindowFollowPage) {
        return;
    }
    WindowTab* tab = FilterTab(f);
    DocController* ctrl = tab ? tab->ctrl : nullptr;
    int pageNo = ctrl ? ctrl->CurrentPageNo() : 0;
    if (pageNo <= 0 || (pageNo == f->followedPage && !force)) {
        return;
    }
    f->followedPage = pageNo;
    int n = ItemsCount(f);
    if (n == 0) {
        return;
    }
    Annotation* caret = VisibleAnnotAt(f, f->sel);
    if (caret && caret->pageNo == pageNo) {
        EnsureVisible(f, f->sel);
        f->followedScrollY = f->scrollY;
        return;
    }
    int idx = n - 1;
    for (int i = 0; i < n; i++) {
        if (f->visibleAnnots[i]->pageNo >= pageNo) {
            idx = i;
            break;
        }
    }
    ScrollTo(f, RowTopAt(f, idx));
    f->followedScrollY = f->scrollY;
}

static void ClearSelected(AnnotFilterToolbar* f) {
    int n = ItemsCount(f);
    VecReset(f->selected);
    if (n <= 0) {
        return;
    }
    u8* p = VecAppendBlanks(f->selected, n);
    if (p) {
        memset(p, 0, (size_t)n);
    }
}

static void EnsureSelectedSize(AnnotFilterToolbar* f) {
    int n = ItemsCount(f);
    if (len(f->selected) == n) {
        return;
    }
    ClearSelected(f);
    if (f->sel >= 0 && f->sel < n) {
        f->selected[f->sel] = 1;
    }
}

static bool IsSelected(AnnotFilterToolbar* f, int idx) {
    if (idx < 0 || idx >= ItemsCount(f)) {
        return false;
    }
    EnsureSelectedSize(f);
    return f->selected[idx] != 0;
}

static int SelectedCount(AnnotFilterToolbar* f) {
    EnsureSelectedSize(f);
    int n = 0;
    for (u8 v : f->selected) {
        if (v) {
            n++;
        }
    }
    return n;
}

static void GetSelectedIndices(AnnotFilterToolbar* f, Vec<int>& out) {
    VecReset(out);
    EnsureSelectedSize(f);
    int n = ItemsCount(f);
    for (int i = 0; i < n; i++) {
        if (f->selected[i]) {
            VecAppend(out, i);
        }
    }
}

static void ToggleSelected(AnnotFilterToolbar* f, int idx) {
    if (idx < 0 || idx >= ItemsCount(f)) {
        return;
    }
    EnsureSelectedSize(f);
    f->selected[idx] = f->selected[idx] ? 0 : 1;
}

// Exclusive of other items; caret at `to`, anchor at `from`.
static void SelectRange(AnnotFilterToolbar* f, int from, int to) {
    int n = ItemsCount(f);
    if (n == 0) {
        return;
    }
    from = limitValue(from, 0, n - 1);
    to = limitValue(to, 0, n - 1);
    EnsureSelectedSize(f);
    int a = std::min(from, to);
    int b = std::max(from, to);
    for (int i = 0; i < n; i++) {
        f->selected[i] = (i >= a && i <= b) ? 1 : 0;
    }
    f->anchor = from;
    f->sel = to;
    EnsureVisible(f, to);
}

static void SelectAll(AnnotFilterToolbar* f) {
    int n = ItemsCount(f);
    if (n == 0) {
        return;
    }
    EnsureSelectedSize(f);
    for (int i = 0; i < n; i++) {
        f->selected[i] = 1;
    }
    if (f->sel < 0) {
        f->sel = 0;
    }
    if (f->anchor < 0) {
        f->anchor = f->sel;
    }
    OnListSelectionChanged(f);
}

// -1 clears the selection; doesn't call OnListSelectionChanged
static bool SetCurrentSelection(AnnotFilterToolbar* f, int idx) {
    if (idx < 0) {
        idx = -1;
    } else if (idx >= ItemsCount(f)) {
        return false;
    }
    f->sel = idx;
    f->anchor = idx;
    ClearSelected(f);
    if (idx >= 0) {
        f->selected[idx] = 1;
    }
    EnsureVisible(f, idx);
    return true;
}

static void ApplyClick(AnnotFilterToolbar* f, int idx, bool ctrl, bool shift) {
    if (shift) {
        if (f->anchor < 0) {
            f->anchor = (f->sel >= 0) ? f->sel : idx;
        }
        SelectRange(f, f->anchor, idx);
    } else if (ctrl) {
        ToggleSelected(f, idx);
        f->sel = idx;
        EnsureVisible(f, idx);
    } else {
        SetCurrentSelection(f, idx);
    }
    OnListSelectionChanged(f);
}

static void ApplyNav(AnnotFilterToolbar* f, int idx, bool ctrl, bool shift) {
    if (shift) {
        if (f->anchor < 0) {
            f->anchor = (f->sel >= 0) ? f->sel : idx;
        }
        SelectRange(f, f->anchor, idx);
    } else if (ctrl) {
        f->sel = idx;
        EnsureVisible(f, idx);
    } else {
        SetCurrentSelection(f, idx);
    }
    OnListSelectionChanged(f);
}

// orig's SetModel(): the rows are new
static void ResetListState(AnnotFilterToolbar* f) {
    f->sel = -1;
    f->anchor = -1;
    VecReset(f->selected);
    f->scrollY = 0;
}

// orig's VirtListBox::OnKeyDown
static bool ListOnKeyDown(AnnotFilterToolbar* f, int vkey, bool isCtrl, bool isShift, bool isAlt) {
    int n = ItemsCount(f);
    if (n == 0) {
        return false;
    }
    if (vkey == 'A' && isCtrl && !isAlt) {
        SelectAll(f);
        return true;
    }
    if (vkey == VK_SPACE && isCtrl) {
        if (f->sel >= 0) {
            ToggleSelected(f, f->sel);
            OnListSelectionChanged(f);
        }
        return true;
    }
    int perPage = std::max(f->viewRows, 1);
    int idx = f->sel;
    switch (vkey) {
        case VK_UP:
            idx = (idx < 0) ? 0 : idx - 1;
            break;
        case VK_DOWN:
            idx = (idx < 0) ? 0 : idx + 1;
            break;
        case VK_PRIOR:
            idx = (idx < 0) ? 0 : idx - perPage;
            break;
        case VK_NEXT:
            idx = (idx < 0) ? 0 : idx + perPage;
            break;
        case VK_HOME:
            idx = 0;
            break;
        case VK_END:
            idx = n - 1;
            break;
        default:
            return false;
    }
    idx = limitValue(idx, 0, n - 1);
    ApplyNav(f, idx, isCtrl, isShift);
    return true;
}

// --- the filter and what the list selects --------------------------------------

// orig's ApplyVisibleToList: the caret, the selected rows and the scroll
// position survive a rebuild when their annotations are still listed
static void RebuildList(AnnotFilterToolbar* f) {
    Annotation* caret = VisibleAnnotAt(f, f->sel);
    float prevScrollY = f->scrollY;
    Vec<Annotation*> keepSel;
    Vec<int> idxs;
    GetSelectedIndices(f, idxs);
    for (int i : idxs) {
        if (Annotation* a = VisibleAnnotAt(f, i)) {
            VecAppend(keepSel, a);
        }
    }
    VecReset(f->visibleAnnots);
    for (Annotation* annot : f->annotations) {
        if (AnnotMatches(annot, f->filter)) {
            VecAppend(f->visibleAnnots, annot);
        }
    }
    ResetListState(f);
    ScrollTo(f, prevScrollY);
    int caretIdx = caret ? VecFind(f->visibleAnnots, caret) : -1;
    if (caretIdx < 0) {
        Annotation* keep = FilterTab(f) ? FilterTab(f)->selectedAnnotation : nullptr;
        caretIdx = keep ? VecFind(f->visibleAnnots, keep) : -1;
    }
    if (len(keepSel) > 0) {
        if (caretIdx < 0) {
            caretIdx = VecFind(f->visibleAnnots, keepSel[0]);
        }
        if (caretIdx >= 0) {
            SetCurrentSelection(f, caretIdx);
        }
        for (Annotation* a : keepSel) {
            int i = VecFind(f->visibleAnnots, a);
            if (i >= 0 && !IsSelected(f, i)) {
                ToggleSelected(f, i);
            }
        }
        return;
    }
    if (caretIdx >= 0) {
        SetCurrentSelection(f, caretIdx);
    }
}

static void CancelPendingSelection(AnnotFilterToolbar* f) {
    f->selectPending.Cancel();
}

static void ApplySelectionNow(AnnotFilterToolbar* f) {
    CancelPendingSelection(f);
    WindowTab* tab = FilterTab(f);
    if (!tab) {
        return;
    }
    Annotation* annot = VisibleAnnotAt(f, f->sel);
    if (!annot || annot == tab->selectedAnnotation) {
        return;
    }
    SetSelectedAnnotation(tab, annot, true);
}

static void ScheduleSelection(AnnotFilterToolbar* f) {
    WindowTab* tab = FilterTab(f);
    if (!tab) {
        return;
    }
    Annotation* annot = VisibleAnnotAt(f, f->sel);
    CancelPendingSelection(f);
    if (annot == tab->selectedAnnotation) {
        return;
    }
    f->selectPending.Arm(kSelectionDebounceMs);
}

// the buttons are rebuilt from the selection every frame
static void OnListSelectionChanged(AnnotFilterToolbar* f) {
    ScheduleSelection(f);
    AppShellInvalidate(f->win);
}

static void OnFilterTextChanged(AnnotFilterToolbar* f) {
    WindowTab* tab = FilterTab(f);
    Annotation* keep = tab ? tab->selectedAnnotation : nullptr;
    Str text = FromGpui(gp::InputValue(f->edit));
    str::ReplaceWithCopy(&f->filterText, text);
    SetAnnotFilter(f->filter, f->filterWords, f->filterText);
    LoadAnnotations(f);
    RebuildList(f);
    AppShellInvalidate(f->win);
    int idx = keep ? VecFind(f->visibleAnnots, keep) : -1;
    if (idx >= 0) {
        SetCurrentSelection(f, idx);
        return;
    }
    if (len(f->visibleAnnots) > 0) {
        SetCurrentSelection(f, 0);
        ScheduleSelection(f);
        return;
    }
    if (tab) {
        SetSelectedAnnotation(tab, nullptr);
    }
}

// ng: orig waits out a WM_TIMER; the shell's tick counts it down instead
void AnnotFilterTick(MainWindow* win, int elapsedMs) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->selectPending.Tick(elapsedMs)) {
        return;
    }
    ApplySelectionNow(f);
    AppShellInvalidate(win);
}

bool IsFloatingAnnotListVisible(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    return f && f->visible;
}

static void AnnotFilterOpenToolWindow(AnnotFilterToolbar* f);

void ShowAnnotFilterWindow(MainWindow* win) {
    AnnotFilterToolbar* f = GetOrCreate(win);
    if (!f || !win->gpuiWin) {
        return;
    }
    if (!f->edit) {
        f->edit = new gp::InputState();
        f->edit->focus = gp::FocusHandleNew(win->gpuiWin->app);
    }
    StartLoadingAnnotationsForUi(win->CurrentTab());
    LoadAnnotations(f);
    RebuildList(f);
    f->visible = true;
    f->wantFocus = true;
    f->listFocused = false;
    logf("AnnotFilterList: %d annotations, %d shown\n", len(f->annotations), len(f->visibleAnnots));
    FollowCurrentPage(f, true);
    AnnotFilterOpenToolWindow(f);
    AppShellInvalidate(win);
}

void HideAnnotFilterWindow(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->visible) {
        return;
    }
    bool hadKeyboard = f->tw ? ToolWindowIsActive(f->tw) : (f->listFocused || IsFilterFocused(f));
    gp::Window* host = HostWindow(f);
    if (f->tw && host && host->input) {
        gp::InputBlur(host->input, host->app, host);
    }
    f->visible = false;
    f->listFocused = false;
    if (f->tw) {
        // orig hides its window; this one is made again where it was
        ToolWindowClose(f->tw);
        f->tw = nullptr;
    }
    if (hadKeyboard) {
        AppShellFocusFrame(win);
    }
    AppShellInvalidate(win);
}

// orig's window has closeOnEsc = gSettings->escToExit; without it Esc is the
// frame's
bool AnnotFilterOnEscape(MainWindow* win) {
    if (!IsFloatingAnnotListVisible(win) || !gSettings->escToExit) {
        return false;
    }
    // a window of its own closes on its own Esc, not on the frame's
    if (win->annotFilterToolbar->tw) {
        return false;
    }
    HideAnnotFilterWindow(win);
    return true;
}

// orig's HandleEscape: Esc in the filter clears it, then gives the focus to
// the document
static void HandleEscape(AnnotFilterToolbar* f) {
    if (gp::InputValue(f->edit).len > 0) {
        gp::InputSetValue(f->edit, gp::Str{});
        // ng: orig's EN_CHANGE re-applies the (now empty) filter
        OnFilterTextChanged(f);
        return;
    }
    FocusDocument(f);
}

// Home / End move the list only when the caret has nowhere to go in the text
static bool FilterHomeEndMovesList(AnnotFilterToolbar* f, int vkey, bool isCtrl) {
    if (vkey != VK_HOME && vkey != VK_END) {
        return true;
    }
    if (isCtrl) {
        return true;
    }
    gp::Selection sel = f->edit->selectedRange;
    int textLen = (int)gp::InputValue(f->edit).len;
    bool toEnd = (vkey == VK_END);
    return sel.IsEmpty() && (toEnd ? sel.end == textLen : sel.start == 0);
}

static void DeleteListSelection(AnnotFilterToolbar* f);

// orig's OnFilterWndProc (the filter has the focus) and
// AnnotFilterWindow::OnKeyDown (the list has it), plus its closeOnCtrlW
static bool AnnotFilterKey(AnnotFilterToolbar* f, int vkey, bool isCtrl, bool isShift, bool isAlt,
                           AnnotListFocus focus) {
    if (vkey == 'W' && isCtrl && !isShift && !isAlt) {
        HideAnnotFilterWindow(f->win);
        return true;
    }
    if (focus == AnnotListFocus::Filter) {
        if (vkey == VK_ESCAPE) {
            // orig's closeOnEsc comes before the edit sees the key
            if (gSettings->escToExit) {
                HideAnnotFilterWindow(f->win);
                return true;
            }
            HandleEscape(f);
            return true;
        }
        if (vkey == VK_RETURN) {
            ApplySelectionNow(f);
            return true;
        }
        if (!IsListNavKey(vkey) || !FilterHomeEndMovesList(f, vkey, isCtrl)) {
            return false;
        }
        ListOnKeyDown(f, vkey, isCtrl, isShift, isAlt);
        return true;
    }
    // macOS Delete is Backspace. The filter box returned above; this is the list.
    bool macDelete = false;
#if OS_DARWIN
    macDelete = vkey == VK_BACK && !isCtrl && !isAlt;
#endif
    if (vkey == VK_DELETE || macDelete) {
        DeleteListSelection(f);
        return true;
    }
    if ((vkey == 'A' && isCtrl && !isAlt) || (vkey == VK_SPACE && isCtrl) || IsListNavKey(vkey)) {
        ListOnKeyDown(f, vkey, isCtrl, isShift, isAlt);
        return true;
    }
    // ng: orig's list is in a window of its own, so the plain arrows it does
    // not use never turn the document's pages
    return (vkey == VK_LEFT || vkey == VK_RIGHT) && !isCtrl && !isAlt;
}

// the keys the list takes while it has the keyboard; the filter gets its own
// in OnCaptureKey, before the edit does
bool AnnotFilterOnKeyDown(MainWindow* win, int vk, bool ctrl, bool shift, bool alt) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    // a window of its own has its own keys (AnnotFilterToolOnKey)
    if (!f || !f->visible || !f->listFocused || f->tw) {
        return false;
    }
    gp::Window* gw = win->gpuiWin;
    if (gw && gw->input && gw->input->focused) {
        return false;
    }
    return AnnotFilterKey(f, vk, ctrl, shift, alt, AnnotListFocus::List);
}

// ng: orig's list takes the focus when it is pressed and keeps it while its
// window is the active one; a press in the filter or outside the card takes
// it away (the buttons do not: they are not focusable in orig either)
void AnnotFilterOnMouseDown(MainWindow* win, float x, float y) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->visible || f->tw) {
        return;
    }
    gp::Point pt{x, y};
    if (!f->cardBounds.Contains(pt)) {
        f->listFocused = false;
        return;
    }
    if (!f->listBounds.Contains(pt)) {
        return;
    }
    if (!f->listFocused) {
        AppShellFocusFrame(win);
    }
    f->listFocused = true;
}

void UpdateAnnotFilterToolbar(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    if (!win->pdfAnnotationsToolbarEnabled) {
        HideAnnotFilterWindow(win);
        return;
    }
    if (!IsFilterFocused(f)) {
        WindowTab* tab = FilterTab(f);
        Annotation* keep = tab ? tab->selectedAnnotation : nullptr;
        int idx = keep ? VecFind(f->visibleAnnots, keep) : -1;
        if (idx >= 0 && f->sel != idx) {
            SetCurrentSelection(f, idx);
        }
    }
    if (f->visible) {
        AppShellInvalidate(win);
    }
}

// The cached Annotation* belong to an engine the caller is about to destroy.
// Drop them now - a paint between here and the refresh below would otherwise
// read freed annotations - and re-read once the close has finished.
void ClearAnnotFilterAnnotations(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    CancelPendingSelection(f);
    VecReset(f->annotations);
    VecReset(f->visibleAnnots);
    ResetListState(f);
    // another document's list: the refresh follows its page
    f->followedPage = 0;
    f->followedScrollY = f->scrollY;
    PostForWindow(win, PostedRefreshAnnots, "RefreshAnnotFilterAnnots");
}

void RefreshAnnotFilterAnnotations(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    LoadAnnotations(f);
    RebuildList(f);
    // more annotations loaded (or one changed): follow again unless the user
    // has scrolled the list away from where following left it
    if (f->scrollY == f->followedScrollY) {
        FollowCurrentPage(f, true);
    }
    if (f->visible) {
        AppShellInvalidate(win);
    }
}

void AnnotFilterPageChanged(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    float prevScrollY = f ? f->scrollY : 0;
    FollowCurrentPage(f, false);
    if (f && f->scrollY != prevScrollY) {
        AppShellInvalidate(win);
    }
}

void DeleteAnnotFilterToolbar(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    win->annotFilterToolbar = nullptr;
    if (f->tw) {
        ToolWindowClose(f->tw);
        f->tw = nullptr;
    }
    delete f->edit;
    delete f;
}

void ApplyAnnotFilterText(MainWindow* win, Str text) {
    AnnotFilterToolbar* f = GetOrCreate(win);
    if (!f) {
        return;
    }
    str::ReplaceWithCopy(&f->filterText, text);
    SetAnnotFilter(f->filter, f->filterWords, text);
    LoadAnnotations(f);
    RebuildList(f);
    if (f->edit) {
        gp::InputSetValue(f->edit, ToGpui(text));
    }
    AppShellInvalidate(win);
}

// orig's nSel in UpdateFloatButtons: what the Delete button would delete
static int DeleteCount(AnnotFilterToolbar* f) {
    WindowTab* tab = FilterTab(f);
    int nSel = SelectedCount(f);
    if (nSel == 0 && f->sel >= 0) {
        nSel = 1;
    }
    if (nSel == 0 && tab && tab->selectedAnnotation) {
        nSel = 1;
    }
    return nSel;
}

// orig's DeleteFloatSelected: every selected row, else the caret's, else the
// page's selection
static void DeleteListSelection(AnnotFilterToolbar* f) {
    WindowTab* tab = FilterTab(f);
    if (!tab) {
        return;
    }
    Vec<int> idxs;
    GetSelectedIndices(f, idxs);
    if (len(idxs) == 0 && f->sel >= 0) {
        VecAppend(idxs, f->sel);
    }
    Vec<Annotation*> toDelete;
    for (int idx : idxs) {
        if (Annotation* a = VisibleAnnotAt(f, idx)) {
            VecAppend(toDelete, a);
        }
    }
    if (len(toDelete) == 0 && tab->selectedAnnotation) {
        VecAppend(toDelete, tab->selectedAnnotation);
    }
    if (len(toDelete) == 0) {
        return;
    }
    Annotation* keepSelected = tab->selectedAnnotation;
    if (VecContains(toDelete, keepSelected)) {
        keepSelected = nullptr;
    }
    MainWindow* win = f->win;
    for (Annotation* annot : toDelete) {
        DeleteAnnotationFromUI(annot);
    }
    RefreshAnnotationLists(tab);
    SetSelectedAnnotation(tab, keepSelected, tab->selectedFromList);
    if (IsMainWindowValidAndNotClosing(win)) {
        MainWindowRerender(win);
        ToolbarUpdateStateForWindow(win, true);
    }
}

// a press on a row; a double-click selects that row alone and applies it now.
// On an expanded row it also opens the comment editor (orig edits in place;
// ng's comment editor is the annotation toolbar's card)
static void ListRowClick(AnnotFilterToolbar* f, int idx, bool ctrl, bool shift, int clickCount) {
    if (!VecIsValidIndex(f->visibleAnnots, idx)) {
        return;
    }
    if (clickCount < 2) {
        ApplyClick(f, idx, ctrl, shift);
        return;
    }
    SetCurrentSelection(f, idx);
    OnListSelectionChanged(f);
    ApplySelectionNow(f);
    if (gSettings->annotationsWindowExpanded) {
        PostForWindow(f->win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
    }
}

// --- the gpui card ----------------------------------------------------------

struct AnnotFilterView {
    MainWindow* win = nullptr;

    static void OnFilter(AnnotFilterView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnRow(AnnotFilterView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnScroll(AnnotFilterView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnCaptureKey(AnnotFilterView* self, gp::Ctx* cx, const gp::KeyEvent* ev);
    static void OnCmd(AnnotFilterView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId);
    static void OnClose(AnnotFilterView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnListDown(AnnotFilterView* self, gp::Ctx* cx, const gp::MouseDownEvent*);
    static void OnListUp(AnnotFilterView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev);
    static void OnMenuAction(AnnotFilterView* self, gp::Ctx* cx, const gp::ActionEvent* ev);
    static void OnNoteResize(AnnotFilterView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
};

static gp::Entity<AnnotFilterView> gAnnotFilterView;

// ng: gp::Notify() wakes this view, not the shell that renders it
static void AnnotFilterNotify(AnnotFilterView* self, gp::Ctx* cx) {
    gp::Notify(cx);
    if (IsMainWindowValidAndNotClosing(self->win)) {
        AppShellInvalidate(self->win);
    }
}

void AnnotFilterView::OnFilter(AnnotFilterView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f || ev->kind != gp::InputEventKind::Change) {
        return;
    }
    OnFilterTextChanged(f);
    AnnotFilterNotify(self, cx);
}

void AnnotFilterView::OnRow(AnnotFilterView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    ListRowClick(f, (int)idx, ev->modifiers.control, ev->modifiers.shift, ev->clickCount);
    AnnotFilterNotify(self, cx);
}

void AnnotFilterView::OnScroll(AnnotFilterView* self, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    f->scrollY = ev->offsetY;
    AnnotFilterNotify(self, cx);
}

// a press on the list of a window of its own (the frame's card hears of it
// through AnnotFilterOnMouseDown)
void AnnotFilterView::OnListDown(AnnotFilterView* self, gp::Ctx* cx, const gp::MouseDownEvent* ev) {
    // ng: the ContextMenu would open from the press; orig's opens on release
    if (IsContextClick(ev->button, ev->modifiers)) {
        gp::WindowStopPropagation(cx);
        return;
    }
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f || !f->tw) {
        return;
    }
    FocusList(f);
    AnnotFilterNotify(self, cx);
}

static uint32_t ActAnnotListMenu() {
    static uint32_t act = gp::ActionOf(GStrL("sumatra::AnnotListMenu"));
    return act;
}

// orig's OnListContextMenu: right-click on a row; copy / edit / delete (#6365)
void AnnotFilterView::OnListUp(AnnotFilterView* self, gp::Ctx* cx, const gp::MouseUpEvent* ev) {
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f || !IsContextClick(ev->button, ev->modifiers)) {
        return;
    }
    float y = ev->y - f->listBounds.y - kListBorderDx + f->scrollY;
    int idx = y < 0 ? -1 : RowFromY(f, y);
    Annotation* annot = VisibleAnnotAt(f, idx);
    if (!annot) {
        return;
    }
    // like Explorer: right-click outside the selection selects that row
    if (!IsSelected(f, idx)) {
        SetCurrentSelection(f, idx);
        OnListSelectionChanged(f);
        ApplySelectionNow(f);
    }
    int nSel = std::max(SelectedCount(f), 1);

    Vec<AnnotListMenuItem> items;
    AnnotListMenuItems(f->win, annot, nSel, items);
    DeleteMenuModel(f->menu);
    f->menu = new MenuModel();
    for (const AnnotListMenuItem& it : items) {
        MenuItemModel mi;
        mi.title = str::Dup(it.title);
        mi.titleOwned = true;
        mi.cmdId = (int)it.id;
        mi.disabled = it.disabled;
        VecAppend(f->menu->items, mi);
    }
    f->menuIdx = idx;
    OpenPopupMenuAt(cx, f->menuPopup, ev->x - f->listBounds.x, ev->y - f->listBounds.y);
    AnnotFilterNotify(self, cx);
}

struct AnnotListMenuCmd {
    MainWindow* win;
    int cmdId;
};

static void RunAnnotListMenuCmd(AnnotListMenuCmd* c) {
    MainWindow* win = c->win;
    int cmdId = c->cmdId;
    delete c;
    logf("RunAnnotListMenuCmd: %d\n", cmdId);
    AnnotFilterToolbar* f = IsMainWindowValidAndNotClosing(win) ? win->annotFilterToolbar : nullptr;
    WindowTab* tab = FilterTab(f);
    Annotation* annot = f ? VisibleAnnotAt(f, f->menuIdx) : nullptr;
    if (!tab || !annot) {
        return;
    }
    if (RunReviewMenu(tab, annot, (AnnotListMenu)cmdId)) return;
    switch ((AnnotListMenu)cmdId) {
        case AnnotListMenu::CopyComment:
            CopyTextToClipboard(win, Contents(annot));
            break;
        case AnnotListMenu::Edit:
            SetSelectedAnnotation(tab, annot);
            PostForWindow(win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
            break;
        case AnnotListMenu::Delete:
            DeleteListSelection(f);
            break;
    }
    AppShellInvalidate(win);
}

// a command from a gpui popup runs while the popup still owns the mouse and
// the keyboard, so it goes through the ui task queue
void AnnotFilterView::OnMenuAction(AnnotFilterView* self, gp::Ctx* cx, const gp::ActionEvent* ev) {
    auto* c = new AnnotListMenuCmd{self->win, (int)ev->arg};
    uitask::Post(MkFunc0(RunAnnotListMenuCmd, c), "AnnotListMenuCmd");
    AnnotFilterNotify(self, cx);
}

void AnnotFilterView::OnCaptureKey(AnnotFilterView* self, gp::Ctx* cx, const gp::KeyEvent* ev) {
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f || !FilterHasHostFocus(f) || IsTrackedPopupOpen(cx)) {
        return;
    }
    if (!AnnotFilterKey(f, ev->vk, ev->ctrl, ev->shift, ev->alt, AnnotListFocus::Filter)) {
        return;
    }
    const_cast<gp::KeyEvent*>(ev)->propagate = false;
    AnnotFilterNotify(self, cx);
}

void AnnotFilterView::OnCmd(AnnotFilterView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t cmdId) {
    MainWindow* win = self->win;
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    if (cmdId == CmdDeleteAnnotation) {
        DeleteListSelection(f);
    } else if (cmdId == kNoteToggleCmdId) {
        ToggleAnnotFilterNote(win);
    } else if (cmdId == kExpandToggleCmdId) {
        ToggleAnnotFilterExpanded(win);
    } else if (cmdId == kFollowToggleCmdId) {
        ToggleAnnotFilterFollow(win);
    } else if (cmdId == kSyntaxHelpCmdId) {
        LaunchDocumentation(StrL(kAnnotSearchSyntaxDocUri));
    } else {
        ExecuteCmd(win, (int)cmdId);
    }
    AnnotFilterNotify(self, cx);
}

void AnnotFilterView::OnClose(AnnotFilterView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    HideAnnotFilterWindow(self->win);
    gp::Notify(cx);
}

// orig's VirtIconButton beside the filter: the eye (a toggle) and the "?"
static gp::El* NoteIconButton(gp::Ctx* cx, Str id, const char* svg, Str tooltip, int cmdId, bool selected,
                              float sizePx) {
    gpc::Button* b = gpc::Button::New(cx, GpuiDup(cx->a, id))
                         ->Ghost()
                         ->Compact()
                         ->WithSize(gp::UiSize::Small)
                         ->Size(sizePx)
                         ->Selected(selected)
                         ->Tooltip(GpuiDup(cx->a, tooltip))
                         ->OnClick(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnCmd, (intptr_t)cmdId));
    b->Icon(gpc::ButtonIcon::New(cx, gpc::Icon::Empty(cx)->Data(ToGpui(Str(svg)))));
    return b->IntoEl()->Shrink0();
}

// the note preview's height in lines (AnnotationsWindowNoteLines), clamped
static int NoteLines() {
    return limitValue(gSettings->annotationsWindowNoteLines, 1, 40);
}

static float NotePreviewDy() {
    return (float)NoteLines() * kNoteLineDy + 8;
}

// orig's VirtFixedLinesText: the selected annotation's note, always
// kAnnotNotePreviewLines tall, cut off past the last line
static gp::El* BuildNotePreview(AnnotFilterToolbar* f, gp::Ctx* cx, Color colText, float fontScale) {
    Annotation* annot = VisibleAnnotAt(f, f->sel);
    Str text = annot ? Contents(annot) : Str{};
    float font = kListFontSize * fontScale;
    gp::El* box = gp::Div(cx->a)
                      ->FlexCol()
                      ->W(gp::kFill)
                      ->H(NotePreviewDy())
                      ->Shrink0()
                      ->Pad(4)
                      ->Border(1, ToGpui(ThemeEdgeColor()))
                      ->ClipY()
                      ->BoundsOut(&f->noteBounds);
    box->Child(gp::TextEl(cx->a, GpuiDup(cx->a, text))
                   ->Font(font)
                   ->Fg(ToGpui(colText))
                   ->Wrap()
                   ->W(gp::kFill)
                   ->Flex1()
                   ->MinH(0)
                   ->ClipY());
    // the author and the date, muted at the bottom of the box
    Str author = annot ? Author(annot) : Str{};
    TempStr date = annot ? FormatPdfDateLocalTimeTemp(ModificationDate(annot)) : TempStr{};
    if (len(author) > 0 || len(date) > 0) {
        Color muted = EnsureContrast(ThemeWindowTextDisabledColor(), ThemeWindowControlBackgroundColor());
        gp::El* meta = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->Gap(8);
        meta->Child(
            gp::TextEl(cx->a, GpuiDup(cx->a, author))->Font(font)->Fg(ToGpui(muted))->Flex1()->MinW(0)->Truncate());
        meta->Child(gp::TextEl(cx->a, GpuiDup(cx->a, date))->Font(font)->Fg(ToGpui(muted))->Shrink0());
        box->Child(meta);
    }
    return box;
}

// orig's note splitter: dragging the bar above the note preview resizes it,
// snapped to whole lines, persisted (AnnotationsWindowNoteLines)
void AnnotFilterView::OnNoteResize(AnnotFilterView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    AnnotFilterToolbar* f = self->win ? self->win->annotFilterToolbar : nullptr;
    if (!f || f->noteBounds.h <= 0) {
        return;
    }
    float bottom = f->noteBounds.y + f->noteBounds.h; // the bottom edge stays put
    float wantDy = bottom - ev->event.y;
    int lines = (int)((wantDy - 8) / kNoteLineDy + 0.5f);
    lines = limitValue(lines, 1, 40);
    if (lines == NoteLines()) {
        return;
    }
    gSettings->annotationsWindowNoteLines = lines;
    ScheduleSaveSettings();
    AnnotFilterNotify(self, cx);
}

// orig's MeasureAnnotListRowExpanded: a header line, an author / date line
// when there is one, the whole comment wrapped to the row's width, in dips
static void MeasureExpandedRows(AnnotFilterToolbar* f, gp::Ctx* cx, float font, float textW) {
    VecReset(f->rowHeights);
    f->rowsTotalDy = 0;
    gp::PaintCtx* paint = &cx->win->paint;
    float lineDy = ceilf(gp::MeasureText(paint, GStrL("Ag"), font, 0).h);
    float padY = (float)DpiScale(kExpandedRowPadY);
    for (Annotation* annot : f->visibleAnnots) {
        float dy = 2 * padY + lineDy;
        TempStr date = FormatPdfDateLocalTimeTemp(ModificationDate(annot));
        if (len(Author(annot)) > 0 || len(date) > 0) {
            dy += lineDy;
        }
        TempStr s = AnnotListRowTextTemp(annot);
        str::NormalizeNewlinesToLFInPlace(s);
        if (len(s) > 0 && textW > 0) {
            float textDy = gp::MeasureText(paint, ToGpui(Str(s)), font, textW, true).h;
            dy += (float)DpiScale(kExpandedTextGap) + ceilf(textDy) + 2;
        }
        dy += 1; // the rule under the row
        VecAppend(f->rowHeights, dy);
        f->rowsTotalDy += dy;
    }
}

// orig's DrawAnnotListRowExpanded: type + page, author + date muted, the
// whole comment wrapped
static gp::El* AnnotRowExpandedEl(AnnotFilterToolbar* f, gp::Ctx* cx, int idx, Color colBg, Color colText,
                                  float fontScale, float rowH) {
    float font = kListFontSize * fontScale;
    Annotation* annot = f->visibleAnnots[idx];
    if (IsSelected(f, idx)) {
        colBg = AccentColor(colBg, 30);
    }
    Color muted = EnsureContrast(ThemeWindowTextDisabledColor(), colBg);
    gp::El* row = gp::Div(cx->a)
                      ->FlexCol()
                      ->W(gp::kFill)
                      ->H(rowH)
                      ->Shrink0()
                      ->PadX(6)
                      ->PadY((float)DpiScale(kExpandedRowPadY))
                      ->Bg(ToGpui(colBg))
                      ->BorderB(1, ToGpui(ThemeEdgeColor()))
                      ->ClipY()
                      ->PathClick(GpuiDup(cx->a, fmt("annot-row-%d", idx)))
                      ->OnClick(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnRow, (intptr_t)idx));
    gp::El* head = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->Gap(8);
    Str typeName = AnnotationReadableNameTemp(annot->type);
    head->Child(
        gp::TextEl(cx->a, GpuiDup(cx->a, typeName))->Font(font)->Fg(ToGpui(colText))->Flex1()->MinW(0)->Truncate());
    head->Child(gp::TextEl(cx->a, GpuiDup(cx->a, fmt("%d", annot->pageNo)))->Font(font)->Fg(ToGpui(muted))->Shrink0());
    row->Child(head);
    Str author = Author(annot);
    TempStr date = FormatPdfDateLocalTimeTemp(ModificationDate(annot));
    if (len(author) > 0 || len(date) > 0) {
        gp::El* meta = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->Gap(8);
        meta->Child(
            gp::TextEl(cx->a, GpuiDup(cx->a, author))->Font(font)->Fg(ToGpui(muted))->Flex1()->MinW(0)->Truncate());
        meta->Child(gp::TextEl(cx->a, GpuiDup(cx->a, date))->Font(font)->Fg(ToGpui(muted))->Shrink0());
        row->Child(meta);
    }
    TempStr s = AnnotListRowTextTemp(annot);
    str::NormalizeNewlinesToLFInPlace(s);
    if (len(s) > 0) {
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, Str(s)))
                       ->Font(font)
                       ->Fg(ToGpui(colText))
                       ->Wrap()
                       ->W(gp::kFill)
                       ->PadT((float)DpiScale(kExpandedTextGap)));
    }
    return row;
}

// orig's DrawAnnotationListRow: type on the left, the contents in a muted
// color with the filter's matches highlighted, the page number on the right
static gp::El* AnnotRowEl(AnnotFilterToolbar* f, gp::Ctx* cx, int idx, Color colBg, Color colText, float fontScale) {
    float font = kListFontSize * fontScale;
    Annotation* annot = f->visibleAnnots[idx];
    if (IsSelected(f, idx)) {
        colBg = AccentColor(colBg, 30);
    }
    gp::El* row = gp::Div(cx->a)
                      ->FlexRow()
                      ->ItemsCenter()
                      ->W(gp::kFill)
                      ->H(RowDy())
                      ->Shrink0()
                      ->PadX(6)
                      ->Gap(8)
                      ->Bg(ToGpui(colBg))
                      ->PathClick(GpuiDup(cx->a, fmt("annot-row-%d", idx)))
                      ->OnClick(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnRow, (intptr_t)idx));
    Str typeName = AnnotationReadableNameTemp(annot->type);
    row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, typeName))->Font(font)->Fg(ToGpui(colText))->Shrink0());
    TempStr oneLine = str::NormalizeWSTemp(AnnotListRowTextTemp(annot));
    if (len(oneLine) > 0) {
        Color colContents = EnsureContrast(ThemeWindowTextDisabledColor(), colBg);
        row->Child(
            FilterHighlightText(cx, oneLine, f->filterWords, ToGpui(colContents), font)->Flex1()->MinW(0)->ClipX());
    } else {
        row->Child(gp::Div(cx->a)->Flex1());
    }
    row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, fmt("%d", annot->pageNo)))->Font(font)->Fg(ToGpui(colText))->Shrink0());
    return row;
}

static gp::El* AnnotFilterContentEl(MainWindow* win, gp::Ctx* cx, bool ownWindow);

gp::El* AnnotFilterListBuild(MainWindow* win, gp::Ctx* cx) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->visible || f->tw) {
        return nullptr;
    }
    return AnnotFilterContentEl(win, cx, false);
}

// --- a window of its own (Windows) ------------------------------------------

static Str AnnotFilterToolTitle() {
    return Tr("Annotations");
}

static gp::El* AnnotFilterToolBuild(MainWindow* win, gp::Ctx* cx) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->visible || !f->tw) {
        return nullptr;
    }
    return AnnotFilterContentEl(win, cx, true);
}

// orig's WindowBase::PreTranslateMessage for this window: the list's keys
// (AnnotFilterWindow::OnKeyDown), then closeOnEsc and closeOnCtrlW. The keys
// of the filter were taken before the edit saw them (OnCaptureKey)
static bool AnnotFilterToolOnKey(MainWindow* win, gp::Ctx* cx, const gp::KeyEvent* ev) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    // an open row menu has the arrows, Enter and Esc
    if (!f || !f->visible || IsTrackedPopupOpen(cx)) {
        return false;
    }
    if (ev->vk == VK_ESCAPE) {
        // Esc only with EscToExit (issue #6124)
        if (gSettings->escToExit) {
            HideAnnotFilterWindow(win);
        }
        return true;
    }
    if (cx->win->input && cx->win->input->focused) {
        return false;
    }
    return AnnotFilterKey(f, ev->vk, ev->ctrl, ev->shift, ev->alt, AnnotListFocus::List);
}

// the caption's close box (orig hides the window) or the frame went away
static void AnnotFilterToolOnClosed(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    f->tw = nullptr;
    f->visible = false;
    f->listFocused = false;
}

// orig's SavePos: where the window is, for the next time it is shown
static void AnnotFilterToolOnMoved(MainWindow* win, Rect outer) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (f && f->visible && f->tw) {
        win->annotListFloatPos = outer;
    }
}

// orig's WM_EXITSIZEMOVE: a place the user chose wins over the default one
static void AnnotFilterToolOnExitSizeMove(MainWindow* win, Rect outer) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (f && f->visible && f->tw) {
        win->annotListFloatPos = outer;
        win->annotListFloatPosUserSet = true;
        // remembered across sessions; SaveSettings() writes it out
        gSettings->annotationsWindowPos = outer;
    }
}

static ToolWindowDesc AnnotFilterToolDesc() {
    // orig: WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME,
    // WS_EX_TOOLWINDOW, owned by the frame
    ToolWindowDesc desc;
    desc.name = "annotlist";
    desc.title = AnnotFilterToolTitle;
    desc.frame = ToolWinFrame::Caption;
    desc.resize = ToolWinResize::Resizable;
    desc.owner = ToolWinOwner::Owned;
    desc.style = ToolWinStyle::Tool;
    desc.minClient = Size(kFloatWinMinClientDx, kFloatWinMinClientDy);
    desc.build = AnnotFilterToolBuild;
    desc.onKey = AnnotFilterToolOnKey;
    desc.onClosed = AnnotFilterToolOnClosed;
    desc.onMoved = AnnotFilterToolOnMoved;
    desc.onExitSizeMove = AnnotFilterToolOnExitSizeMove;
    return desc;
}

static bool FrameIsMaxOrFullscreen(MainWindow* win) {
    bool zoomed = win->isMaximized || (win->gpuiWin && win->gpuiWin->maximized);
#if OS_WIN
    zoomed = zoomed || IsZoomed(AppShellNativeHwnd(win));
#endif
    return win->IsFullScreenOrPresentation() || zoomed;
}

// orig's AnnotFilterDefaultRect: beside the frame on the side with more room,
// at its top; at the right edge of the screen when the frame fills it
static Rect AnnotFilterDefaultRect(MainWindow* win, int dx, int dy) {
    Rect fr = AppShellWindowScreenRect(win);
    int gap = MulDiv(kFloatWinGap, std::max(AppShellWindowDpi(win), 96), 96);
    Rect area = (win->IsFullScreenOrPresentation()) ? AppShellMonitorRect(win) : AppShellWorkArea(win);
    dx = std::min(dx, std::max(area.dx, 1));
    dy = std::min(dy, std::max(area.dy, 1));

    if (FrameIsMaxOrFullscreen(win)) {
        int x = area.x + area.dx - dx;
        int y = area.y + ((area.dy - dy) / 2);
        return {x, y, dx, dy};
    }

    int spaceRight = area.x + area.dx - (fr.x + fr.dx);
    int spaceLeft = fr.x - area.x;
    int x = spaceRight >= spaceLeft ? fr.x + fr.dx + gap : fr.x - gap - dx;
    return AppShellShiftToWorkArea({x, fr.y, dx, dy}, nullptr, true);
}

// orig's AnnotFilterWindowPlacementRect
static Rect AnnotFilterToolRect(MainWindow* win) {
    int dpi = std::max(AppShellWindowDpi(win), 96);
    int dx = MulDiv(kFloatWinDx, dpi, 96);
    int dy = MulDiv(kFloatWinDy, dpi, 96);
    // where the user last moved / resized it, in this window or, for a new
    // window or session, in any window (AnnotationsWindowPos, #6675)
    Rect userPos = win->annotListFloatPosUserSet ? win->annotListFloatPos : gSettings->annotationsWindowPos;
    if (!userPos.IsEmpty()) {
        return AppShellShiftToWorkArea(userPos, nullptr, true);
    }
    Rect saved = win->annotListFloatPos;
    if (saved.dx > 0) {
        dx = saved.dx;
    }
    if (saved.dy > 0) {
        dy = saved.dy;
    }
    if (FrameIsMaxOrFullscreen(win) || saved.IsEmpty()) {
        return AnnotFilterDefaultRect(win, dx, dy);
    }
    return AppShellShiftToWorkArea(saved, nullptr, true);
}

static void AnnotFilterOpenToolWindow(AnnotFilterToolbar* f) {
    if (f->tw || !ToolWindowsAvailable()) {
        return;
    }
    Rect r = AnnotFilterToolRect(f->win);
    f->win->annotListFloatPos = r;
    f->tw = ToolWindowOpen(AnnotFilterToolDesc(), f->win, r);
}

static gp::El* AnnotFilterContentEl(MainWindow* win, gp::Ctx* cx, bool ownWindow) {
    AnnotFilterToolbar* f = win->annotFilterToolbar;
    if (!gAnnotFilterView.IsValid()) {
        gAnnotFilterView = gp::EntityNewState<AnnotFilterView>(cx->app);
    }
    auto* view = (AnnotFilterView*)gp::EntityGet(cx->app, gAnnotFilterView.id);
    view->win = win;
    f->edit->onChange = gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnFilter);
    if (FilterHasHostFocus(f)) {
        f->listFocused = false;
    }
    // in its own window the edit and the buttons are in orig's 12 px
    float fontScale = ownWindow ? ToolWindowSetUiFontPx(cx, kListFontSize) : 1;
    // orig's UpdateCue
    gp::InputSetPlaceholder(f->edit, GpuiDup(cx->a, fmt(Tr("filter %d annotations").s, len(f->annotations))));

    const gp::Theme& th = gp::ThemeNow(cx->app);
    Color colBg = ThemeWindowControlBackgroundColor();
    Color colText = ThemeWindowTextColor();
    Color muted = EnsureContrast(ThemeWindowTextDisabledColor(), colBg);
    WindowTab* tab = FilterTab(f);
    bool dirty = tab && tab->AsFixed() && EngineHasUnsavedAnnotations(tab->AsFixed()->GetEngine());
    float pad = (float)DpiScale(kFloatWinPadding);
    float gap = (float)DpiScale(kFloatWinGap);
    gp::WinSize ws = gp::WindowSize(cx->win);

    gp::El* card = gp::Div(cx->a)
                       ->FlexCol()
                       ->Gap(gap)
                       ->Pad(pad)
                       ->Bg(ToGpui(colBg))
                       ->CaptureKeyDown(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnCaptureKey));
    if (ownWindow) {
        card->W(gp::kFill)->Flex1()->MinH(0);
    } else {
        card->W((float)DpiScale(380))->Radius(th.radius)->Border(1, th.border)->BoundsOut(&f->cardBounds);
        // ng: orig's window caption and its close box
        gp::El* caption = gp::Div(cx->a)->FlexRow()->ItemsCenter()->Gap(gap)->W(gp::kFill);
        caption->Child(gp::TextEl(cx->a, ToGpui(Tr("Annotations")))
                           ->Font(kListFontSize)
                           ->Bold()
                           ->Fg(ToGpui(colText))
                           ->Flex1()
                           ->MinW(0)
                           ->Truncate());
        caption->Child(gpc::Button::New(cx, GStrL("annot-filter-close"))
                           ->Icon(gp::IconName::Close)
                           ->Ghost()
                           ->Compact()
                           ->WithSize(gp::UiSize::XSmall)
                           ->Tooltip(ToGpui(Tr("Close")))
                           ->OnClick(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnClose))
                           ->IntoEl());
        card->Child(caption);
    }
    gp::El* editEl = EditStyle(
        cx, gpc::Input::New(cx, GStrL("annot-filter"), f->edit)->WithSize(gp::UiSize::Small)->W(gp::kFill)->IntoEl(),
        f->edit, EditLook::Frame);
    if (ownWindow) {
        editEl->H(kEditDy);
    }
    bool showNote = gSettings->annotationsWindowShowNote;
    float iconPx = ownWindow ? kEditDy : 22;
    card->Child(gp::Div(cx->a)
                    ->FlexRow()
                    ->ItemsCenter()
                    ->Gap(gap / 2)
                    ->W(gp::kFill)
                    ->Shrink0()
                    ->Child(editEl->Flex1()->MinW(0))
                    ->Child(NoteIconButton(cx, StrL("annot-follow"), gIconCurrentLocation,
                                           Tr("Scroll to the annotations of the current page"), kFollowToggleCmdId,
                                           gSettings->annotationsWindowFollowPage, iconPx))
                    ->Child(NoteIconButton(cx, StrL("annot-expand"), gIconListDetails,
                                           Tr("Show author, date and the whole comment"), kExpandToggleCmdId,
                                           gSettings->annotationsWindowExpanded, iconPx))
                    ->Child(NoteIconButton(cx, StrL("annot-note"), gIconEye, Tr("Show the selected annotation's note"),
                                           kNoteToggleCmdId, showNote, iconPx))
                    ->Child(NoteIconButton(cx, StrL("annot-help"), gIconHelpCircle, Tr("Search syntax"),
                                           kSyntaxHelpCmdId, false, iconPx)));

    float rowDy = RowDy();
    int viewRows = limitValue((int)((ws.dipH - (float)kCardChromeDy) / rowDy), kMinListLines, kMaxListLines);
    if (ownWindow) {
        // the list takes what the window has left, in whole rows; the note
        // brings its splitter bar and one more gap
        float noteDy = showNote ? NotePreviewDy() + 4 + 2 * gap : 0;
        float chromeDy = 2 * pad + kEditDy + 4 * kBtnDy + 5 * gap + noteDy + 2 * kListBorderDx;
        viewRows = std::max((int)((ws.dipH - chromeDy) / rowDy), 1);
    }
    if (viewRows != f->viewRows) {
        f->viewRows = viewRows;
        ScrollTo(f, f->scrollY);
    }
    int n = ItemsCount(f);
    VecReset(f->rowHeights);
    f->rowsTotalDy = 0;
    if (gSettings->annotationsWindowExpanded) {
        // the width always leaves the scrollbar's strip out, so the scrollbar
        // appearing cannot re-wrap the rows; listBounds is last frame's
        float listW = f->listBounds.w > 0 ? f->listBounds.w : (float)DpiScale(380) - 2 * pad;
        float textW = listW - 2 * kListBorderDx - 12 - (float)DpiScale(kScrollbarDx);
        MeasureExpandedRows(f, cx, kListFontSize * fontScale, textW);
        ScrollTo(f, f->scrollY);
    }
    struct AnnotRowsUser {
        AnnotFilterToolbar* f = nullptr;
        Color colBg = 0;
        Color colText = 0;
        float fontScale = 1;
        float rowDy = 0;
        float padR = 0;
    };
    auto* rowsUser = gp::ArenaNew<AnnotRowsUser>(cx->a);
    rowsUser->f = f;
    rowsUser->colBg = colBg;
    rowsUser->colText = colText;
    rowsUser->fontScale = fontScale;
    rowsUser->rowDy = rowDy;
    // orig's ScrollbarDx(): the rows keep clear of the scrollbar's strip;
    // expanded rows always do, since their wrap width assumed it
    if (ExpandedRows(f) || MaxScrollY(f) > 0) {
        rowsUser->padR = (float)DpiScale(kScrollbarDx);
    }
    auto rowFn = [](void* user, gp::Ctx* cx, int i) -> gp::El* {
        auto* u = (AnnotRowsUser*)user;
        bool expanded = ExpandedRows(u->f);
        gp::El* row = expanded ? AnnotRowExpandedEl(u->f, cx, i, u->colBg, u->colText, u->fontScale, RowDyAt(u->f, i))
                               : AnnotRowEl(u->f, cx, i, u->colBg, u->colText, u->fontScale);
        if (u->padR <= 0) {
            return row;
        }
        float dy = expanded ? RowDyAt(u->f, i) : u->rowDy;
        return gp::Div(cx->a)->W(gp::kFill)->H(dy)->Shrink0()->PadR(u->padR)->Child(row);
    };
    const float* sizes = nullptr;
    if (ExpandedRows(f) && n > 0) {
        float* hs = (float*)gp::Alloc(cx->a, n * (int)sizeof(float));
        for (int i = 0; i < n; i++) {
            hs[i] = f->rowHeights[i];
        }
        sizes = hs;
    }
    // orig draws a dashed outline while the list has the keys
    gp::Rgba colRing = f->listFocused ? ToGpui(colText) : th.border;
    gp::El* list = VirtualRows(cx, GStrL("annot-filter-list"), n, rowDy, 0, f->scrollY, rowFn, rowsUser, sizes)
                       ->W(gp::kFill)
                       ->H(ViewDy(f) + 2 * kListBorderDx)
                       ->Shrink0()
                       ->Border(kListBorderDx, colRing)
                       ->OnScroll(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnScroll))
                       ->BoundsOut(&f->listBounds)
                       ->OnMouseDown(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnListDown))
                       ->OnMouseUp(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnListUp));

    // ng: the ContextMenu wraps a box around the list, so the list's own
    // right-press listener can keep the press from it
    gpc::PopupMenu* popup = TrackPopup(cx, gpc::PopupMenu::New(cx, GStrL("annot-list-menu"))->MinW(200));
    if (f->menu) {
        for (const MenuItemModel& it : f->menu->items) {
            popup->MenuWithAction(GpuiDup(cx->a, it.title), ActAnnotListMenu(), (intptr_t)it.cmdId);
            popup->Disabled(it.disabled);
        }
    }
    f->menuPopup = popup->state;
    gp::El* listBox = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Shrink0()->Child(list);
    gp::El* listEl = BuildContextMenu(gpc::ContextMenu::New(cx, GStrL("annot-list-ctx"))->Child(listBox)->Menu(popup));
    listEl->OnAction(ActAnnotListMenu(), gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnMenuAction));
    if (ownWindow) {
        // what the whole rows leave of the window is under the list
        card->Child(gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Flex1()->MinH(0)->Child(listEl));
    } else {
        card->Child(listEl);
    }
    if (showNote) {
        // the splitter above the preview; the card's Gap pads it on both sides
        card->Child(gp::Div(cx->a)
                        ->W(gp::kFill)
                        ->H(4)
                        ->Shrink0()
                        ->Bg(th.border)
                        ->Cursor(gp::CursorKind::RowResize)
                        ->PathClick(GStrL("annot-note-splitter"))
                        ->BoundsOut(&f->splitterBounds)
                        ->OnDrag(GStrL("sumatra-annot-note-splitter"))
                        ->OnDragMove(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnNoteResize)));
        card->Child(BuildNotePreview(f, cx, colText, fontScale));
    }

    // orig's VirtButton: disabled text is ThemeWindowTextDisabledColor on the
    // lifted button fill, then EnsureContrast so it does not vanish (issue #6123)
    Color btnBg = AccentColor(colBg, 14);
    Color btnDisabled = EnsureContrast(ThemeWindowTextDisabledColor(), btnBg);
    auto button = [&](Str id, Str label, int cmdId, bool enabled) {
        gpc::Button* b = gpc::Button::New(cx, GpuiDup(cx->a, id))
                             ->Label(GpuiDup(cx->a, label))
                             ->WithSize(gp::UiSize::Small)
                             ->Disabled(!enabled);
        if (enabled) {
            b->OnClick(gp::ListenTo(gAnnotFilterView, &AnnotFilterView::OnCmd, (intptr_t)cmdId));
        } else {
            gp::StateStyle dis;
            dis.Bg(ToGpui(btnBg));
            dis.Fg(ToGpui(btnDisabled));
            b->DisabledStyle(dis);
        }
        gp::El* el = b->IntoEl()->W(gp::kFill);
        if (ownWindow) {
            el->H(kBtnDy)->Shrink0();
        }
        return el;
    };
    Str saveLabel = AnnotSaveLabelTemp(tab);
    // orig's UpdateFloatButtons
    int nSel = DeleteCount(f);
    Str delLabel = Tr("Delete Annotation");
    if (nSel > 1) {
        delLabel = fmt(Tr("Delete %d annotations").s, nSel);
    }
    card->Child(button(StrL("annot-del"), delLabel, CmdDeleteAnnotation, nSel > 0));
    card->Child(button(StrL("annot-discard"), Tr("Discard changes"), CmdDiscardChanges, dirty));
    card->Child(button(StrL("annot-save"), saveLabel, CmdSaveAnnotations, dirty));
    gp::El* saveNewEl =
        button(StrL("annot-save-new"), Tr("Save changes to a new PDF"), CmdSaveAnnotationsNewFile, dirty);
    saveNewEl->BoundsOut(&f->saveNewBounds);
    card->Child(saveNewEl);

    if (f->wantFocus) {
        // orig's edit has selectAllOnFocus
        f->wantFocus = false;
        gp::InputFocus(f->edit, cx->app, cx->win);
        gp::InputSelectAll(f->edit, cx->app, cx->win);
    }
    if (ownWindow) {
        return card;
    }
    // centered in the frame, like the other floating cards in this port
    gp::El* overlay =
        gp::Div(cx->a)->Absolute()->Left(0)->Top(0)->W(ws.dipW)->H(ws.dipH)->FlexRow()->ItemsCenter()->JustifyCenter();
    overlay->Child(card);
    return overlay;
}

// --- -dbg-control ---------------------------------------------------------------

constexpr int kTestModCtrl = 1;
constexpr int kTestModShift = 2;
constexpr int kTestModAlt = 4;

// ng: not orig's: what a script cannot post as input. `click` / `dblclick`
// press row `arg`, `key` sends the virtual key `arg` to whichever of the
// filter and the list has the keyboard, `delete` is the Delete button and
// `scroll` sets the scroll position; mods is a kTestMod* mask
void AnnotFilterTestAction(MainWindow* win, Str action, int arg, int mods) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->visible) {
        return;
    }
    bool ctrl = (mods & kTestModCtrl) != 0;
    bool shift = (mods & kTestModShift) != 0;
    bool alt = (mods & kTestModAlt) != 0;
    if (str::EqI(action, StrL("click")) || str::EqI(action, StrL("dblclick"))) {
        FocusList(f);
        ListRowClick(f, arg, ctrl, shift, str::EqI(action, StrL("click")) ? 1 : 2);
    } else if (str::EqI(action, StrL("key"))) {
        AnnotListFocus focus = FilterHasHostFocus(f) ? AnnotListFocus::Filter : AnnotListFocus::List;
        AnnotFilterKey(f, arg, ctrl, shift, alt, focus);
    } else if (str::EqI(action, StrL("delete"))) {
        DeleteListSelection(f);
    } else if (str::EqI(action, StrL("scroll"))) {
        ScrollTo(f, (float)arg);
    } else if (str::EqI(action, StrL("note"))) {
        ToggleAnnotFilterNote(win);
    } else if (str::EqI(action, StrL("expand"))) {
        ToggleAnnotFilterExpanded(win);
    } else if (str::EqI(action, StrL("follow"))) {
        ToggleAnnotFilterFollow(win);
    }
    AppShellInvalidate(win);
}

// what the eye button does; tests call it over -dbg-control. The expanded
// rows show the whole comment already, so the preview and they exclude each
// other; the next build re-reads both settings
void ToggleAnnotFilterNote(MainWindow* win) {
    gSettings->annotationsWindowShowNote = !gSettings->annotationsWindowShowNote;
    if (gSettings->annotationsWindowShowNote && gSettings->annotationsWindowExpanded) {
        gSettings->annotationsWindowExpanded = false;
    }
    ScheduleSaveSettings();
    AppShellInvalidate(win);
}

// what the expand button does: every row shows author, date and the whole
// comment (AnnotationsWindowExpanded); the rows are re-measured next build
void ToggleAnnotFilterExpanded(MainWindow* win) {
    gSettings->annotationsWindowExpanded = !gSettings->annotationsWindowExpanded;
    if (gSettings->annotationsWindowExpanded) {
        gSettings->annotationsWindowShowNote = false;
    }
    ScheduleSaveSettings();
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (f) {
        VecReset(f->rowHeights);
        f->rowsTotalDy = 0;
        ScrollTo(f, f->scrollY);
        EnsureVisible(f, f->sel);
    }
    AppShellInvalidate(win);
}

// what the follow button does (AnnotationsWindowFollowPage); turning it on
// scrolls to the current page right away
void ToggleAnnotFilterFollow(MainWindow* win) {
    gSettings->annotationsWindowFollowPage = !gSettings->annotationsWindowFollowPage;
    ScheduleSaveSettings();
    FollowCurrentPage(win ? win->annotFilterToolbar : nullptr, true);
    AppShellInvalidate(win);
}

TempStr AnnotFilterToolbarStateTemp(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    bool visible = f && f->visible;
    int nAll = f ? len(f->annotations) : 0;
    int nVisible = f ? len(f->visibleAnnots) : 0;
    int sel = f ? f->sel : -1;
    Rect wr;
    if (visible && f->tw) {
        wr = ToolWindowRect(f->tw);
    }
    str::Builder out;
    out.Append(fmt("annotFilter floatVisible=%d floatRect=%d,%d,%d,%d nAll=%d nVisible=%d sel=%d filter=%s\n",
                   visible ? 1 : 0, wr.x, wr.y, wr.dx, wr.dy, nAll, nVisible, sel, f ? f->filterText : Str{}));
    if (!f) {
        return ToStrTemp(out);
    }
    if (visible) {
        bool showNote = gSettings->annotationsWindowShowNote;
        Annotation* noteAnnot = showNote ? VisibleAnnotAt(f, f->sel) : nullptr;
        out.Append(fmt("note=%d noteText=%s\n", showNote ? 1 : 0, noteAnnot ? Contents(noteAnnot) : Str{}));
        // orig's noteLines and noteRect: the preview in the window's client
        // pixels, where a test presses the mouse to drag the splitter above it
        if (showNote) {
            gp::Window* gw = f->tw ? ToolWindowGpui(f->tw) : nullptr;
            float k = gw ? gp::WindowScaleFactor(gw) : 1.0f;
            gp::Bounds b = f->noteBounds;
            gp::Bounds sb = f->splitterBounds;
            out.Append(fmt("noteLines=%d noteRect=%d,%d,%d,%d splitterRect=%d,%d,%d,%d\n", NoteLines(), (int)(b.x * k),
                           (int)(b.y * k), (int)(b.w * k), (int)(b.h * k), (int)(sb.x * k), (int)(sb.y * k),
                           (int)(sb.w * k), (int)(sb.h * k)));
        }
    }
    WindowTab* tab = FilterTab(f);
    int dirty = tab && tab->AsFixed() && EngineHasUnsavedAnnotations(tab->AsFixed()->GetEngine()) ? 1 : 0;
    int pageSel = tab && tab->selectedAnnotation ? VecFind(f->visibleAnnots, tab->selectedAnnotation) : -1;
    // ng: the first four are orig's; it also reports pixel rectangles
    Color btnBg = AccentColor(ThemeWindowControlBackgroundColor(), 14);
    Color saveNewTxt = dirty ? ThemeWindowTextColor() : EnsureContrast(ThemeWindowTextDisabledColor(), btnBg);
    Rect saveNewRc = FromGpui(f->saveNewBounds);
    out.Append(fmt(
        "deleteEnabled=%d discardEnabled=%d saveEnabled=%d nSel=%d deleteCount=%d anchor=%d scrollY=%d "
        "viewRows=%d listFocused=%d filterFocused=%d pending=%d pageSel=%d\n",
        DeleteCount(f) > 0 ? 1 : 0, dirty, dirty, SelectedCount(f), DeleteCount(f), f->anchor, (int)f->scrollY,
        f->viewRows, f->listFocused ? 1 : 0, IsFilterFocused(f) ? 1 : 0, f->selectPending.IsArmed() ? 1 : 0, pageSel));
    // a second fmt: one call's instruction list tops out at 32
    out.Append(fmt("saveNewRect=%d,%d,%d,%d saveNewText=%s saveNewBg=%s\n", saveNewRc.x, saveNewRc.y, saveNewRc.dx,
                   saveNewRc.dy, SerializeColorTemp(saveNewTxt), SerializeColorTemp(btnBg)));
    // in dips of the window the list is in, and the last row menu's labels
    Rect listRc = FromGpui(f->listBounds);
    str::Builder menu;
    for (int i = 0; f->menu && i < len(f->menu->items); i++) {
        if (i > 0) {
            menu.AppendChar('|');
        }
        menu.Append(f->menu->items[i].title);
    }
    out.Append(fmt("listRect=%d,%d,%d,%d rowDy=%d menu=%s\n", listRc.x, listRc.y, listRc.dx, listRc.dy, (int)RowDy(),
                   ToStrTemp(menu)));
    // the expanded view and the first rows' measured heights, like orig's
    str::Builder rowDys;
    for (int i = 0; i < std::min(nVisible, 8); i++) {
        if (i > 0) {
            rowDys.AppendChar(',');
        }
        rowDys.Append(fmt("%d", (int)RowDyAt(f, i)));
    }
    out.Append(fmt("expanded=%d rowDys=%s\n", gSettings->annotationsWindowExpanded ? 1 : 0, ToStrTemp(rowDys)));
    for (int i = 0; i < nVisible; i++) {
        out.Append(fmt("annot=%d sel=%d page=%d %s\n", i, IsSelected(f, i) ? 1 : 0, f->visibleAnnots[i]->pageNo,
                       AnnotationListRowTextTemp(f->visibleAnnots[i])));
    }
    int topRow = ItemsCount(f) > 0 ? std::min(RowFromY(f, f->scrollY), ItemsCount(f) - 1) : -1;
    out.Append(AnnotFilterFollowStateTemp(f, topRow));
    return ToStrTemp(out);
}
