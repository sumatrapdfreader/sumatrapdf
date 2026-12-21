/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Win.h"
#include "base/UITask.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"
#include "gui/VirtHost.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Annotation.h"
#include "PdfDate.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "Theme.h"
#include "Translations.h"
#include "SvgIcons.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "Toolbar.h"
#include "FilterUtil.h"
#include "AnnotSearch.h"
#include "AnnotEditToolbar.h"
#include "AnnotEditToolbarCommon.h"
#include "DarkMode.h"

#include "AnnotFilterToolbar.h"
#include "AnnotFilterToolbarCommon.h"
#include "AppHelpersCommon.h"

constexpr const WCHAR* kAnnotFilterFloatClassName = L"SUMATRA_ANNOT_FILTER_WND";
constexpr int kSelectionDebounceTimerId = 1;
struct AnnotFilterToolbar;
struct AnnotFilterWindow;

static void RebuildList(AnnotFilterToolbar*);
static void UpdateCue(AnnotFilterToolbar*);
static void ApplySelectionNow(AnnotFilterToolbar*);
static void ScheduleSelection(AnnotFilterToolbar*);
static AnnotFilterToolbar* GetOrCreate(MainWindow*);
void ShowAnnotFilterWindow(MainWindow*);
void HideAnnotFilterWindow(MainWindow*);
static bool FilterHomeEndMovesList(AnnotFilterToolbar*, int vkey, bool isCtrl);
static void KillSelectionTimer(AnnotFilterToolbar*);
static void UpdateFloatButtons(AnnotFilterToolbar*);
static void OnListContextMenu(AnnotFilterToolbar*, VirtMouseEvent*);
// which field of an expanded row the in-place editor edits
enum class AnnotRowField {
    Contents,
    Author,
    Date,
};

static void StartInlineEdit(AnnotFilterToolbar*);
static void EndInlineEdit(AnnotFilterToolbar*, bool accept);
static void QueueEndInlineEdit(AnnotFilterToolbar*, bool accept);

struct AnnotFilterWindow : WindowBase {
    MainWindow* win = nullptr;
    Edit* edit = nullptr;
    VirtListBox* listBox = nullptr;
    VirtButton* btnDelete = nullptr;
    VirtButton* btnDiscard = nullptr;
    VirtButton* btnSave = nullptr;
    VirtButton* btnSaveNew = nullptr;
    // shows / hides the note preview; the "?" opens the search syntax in the manual
    VirtIconButton* btnNote = nullptr;
    VirtIconButton* btnHelp = nullptr;
    // expands the rows to author, date and the full comment
    VirtIconButton* btnExpand = nullptr;
    // keeps the list scrolled to the page being read (AnnotationsWindowFollowPage)
    VirtIconButton* btnFollow = nullptr;
    // the in-place editor over an expanded row (double-click): the comment,
    // or the author / date on their line
    Edit* inlineEdit = nullptr;
    Annotation* inlineAnnot = nullptr;
    bool inlineClosing = false;
    AnnotRowField inlineField = AnnotRowField::Contents;
    // what the next StartInlineEdit edits (set at double-click time; the open
    // editor's inlineField must survive until its queued end has run)
    AnnotRowField pendingField = AnnotRowField::Contents;
    // the selected annotation's note, under the list (AnnotationsWindowShowNote);
    // the splitter above it resizes it (AnnotationsWindowNoteLines), the muted
    // line under it shows the author and the date
    VirtFixedLinesText* notePreview = nullptr;
    VirtSplitter* noteSplitter = nullptr;
    VirtText* noteMeta = nullptr;
    Padding* rootPadding = nullptr;
    HBox* header = nullptr;
    Spacer* headerListGap = nullptr;
    Spacer* listButtonsGap = nullptr;
    VBox* buttonsBox = nullptr;
    int layoutDpi = 96;

    bool Create(MainWindow* mainWin);
    void SavePos();
    void UpdateTheme() override;
    void ApplyDarkMode() override;
    void UpdateDpi(int dpi);
    void UpdateIcons(int dpi);
    void ApplyNoteVisibility();
    void BuildLayout();
    void OnClose(WindowBase::CloseEvent* ev);
    void OnKeyDown(KeyEvent* ev);
    void OnSize(WindowBase::SizeEvent* ev);
    void OnTimer(WindowBase::TimerEvent* ev);
    void OnDpiChanged(WindowBase::DpiChangedEvent* ev);
    void OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev);
};

struct AnnotFilterToolbar : AnnotFilterToolbarBase {
    AnnotFilterWindow* floatWnd = nullptr;
    // words to highlight in the list; the ":" conditions are not among them
    StrVec filterWords;
    AnnotMatchOpts filter;
    Vec<u8> filterHlScratch;
    bool suppressFilterChanged = false;
    // bumped on each list caret change / cancel so a late uitask apply is dropped
    int selEpoch = 0;
    int applyEpoch = 0;
    // the page the list was last scrolled to by AnnotationsWindowFollowPage,
    // and the scroll position that left (-1: none)
    int followedPage = 0;
    int followedScrollY = -1;
};

static Edit* ActiveEdit(AnnotFilterToolbar* f) {
    return (f && f->floatWnd) ? f->floatWnd->edit : nullptr;
}

static VirtListBox* ActiveList(AnnotFilterToolbar* f) {
    return (f && f->floatWnd) ? f->floatWnd->listBox : nullptr;
}

static void UpdateCue(AnnotFilterToolbar* f) {
    if (!f) {
        return;
    }
    if (!f->floatWnd) {
        return;
    }
    EditSetCueText(f->floatWnd->edit, fmt(Tr("filter %d annotations").s, len(f->annotations)));
}

static void ApplyListColorsTo(VirtListBox* lb) {
    if (!lb) {
        return;
    }
    lb->SetColor(kColListBg, ThemeWindowControlBackgroundColor());
    lb->SetColor(kColListText, ThemeWindowTextColor());
}

static void ApplyListColors(AnnotFilterToolbar* f) {
    if (!f) {
        return;
    }
    if (f->floatWnd) {
        ApplyListColorsTo(f->floatWnd->listBox);
    }
}

static ListBoxModelStrings* NewAnnotListModel(AnnotFilterToolbar* f) {
    auto* model = new ListBoxModelStrings();
    for (Annotation* annot : f->visibleAnnots) {
        model->strings.Append(AnnotationReadableNameTemp(annot->type));
    }
    return model;
}

static void ApplyVisibleToList(AnnotFilterToolbar* f, VirtListBox* lb, Annotation* caret,
                               const Vec<Annotation*>& keepSel, int prevScrollY) {
    if (!lb) {
        return;
    }
    lb->SetModel(NewAnnotListModel(f));
    lb->ScrollTo(prevScrollY);
    int caretIdx = caret ? VecFind(f->visibleAnnots, caret) : -1;
    if (caretIdx < 0) {
        Annotation* keep = FilterTab(f) ? FilterTab(f)->selectedAnnotation : nullptr;
        caretIdx = keep ? VecFind(f->visibleAnnots, keep) : -1;
    }
    if (lb->multiSelect && len(keepSel) > 0) {
        if (caretIdx < 0) {
            caretIdx = VecFind(f->visibleAnnots, keepSel[0]);
        }
        if (caretIdx >= 0) {
            lb->SetCurrentSelection(caretIdx);
        }
        for (Annotation* a : keepSel) {
            int i = VecFind(f->visibleAnnots, a);
            if (i >= 0 && !lb->IsSelected(i)) {
                lb->ToggleSelected(i);
            }
        }
        lb->Invalidate();
        return;
    }
    if (caretIdx >= 0) {
        lb->SetCurrentSelection(caretIdx);
    }
}

static void RebuildList(AnnotFilterToolbar* f) {
    if (!f) {
        return;
    }
    EndInlineEdit(f, true);
    Annotation* caret = nullptr;
    int prevScrollY = 0;
    Vec<Annotation*> keepSel;
    VirtListBox* active = ActiveList(f);
    if (active) {
        caret = VisibleAnnotAt(f, active->GetCurrentSelection());
        prevScrollY = active->scrollY;
        if (active->multiSelect) {
            Vec<int> idxs;
            active->GetSelectedIndices(idxs);
            for (int i : idxs) {
                if (Annotation* a = VisibleAnnotAt(f, i)) {
                    VecAppend(keepSel, a);
                }
            }
        }
    }
    VecReset(f->visibleAnnots);
    for (Annotation* annot : f->annotations) {
        if (AnnotMatches(annot, f->filter)) {
            VecAppend(f->visibleAnnots, annot);
        }
    }
    if (f->floatWnd) {
        ApplyVisibleToList(f, f->floatWnd->listBox, caret, keepSel, prevScrollY);
    }
    UpdateCue(f);
    if (f->floatWnd && f->floatWnd->listBox) {
        f->floatWnd->listBox->Invalidate();
    }
    UpdateFloatButtons(f);
}

static void KillSelectionTimer(AnnotFilterToolbar* f) {
    if (!f) {
        return;
    }
    if (f->floatWnd && f->floatWnd->hwnd) {
        KillTimer(f->floatWnd->hwnd, kSelectionDebounceTimerId);
    }
}

static void CancelPendingSelection(AnnotFilterToolbar* f) {
    if (!f) {
        return;
    }
    f->selEpoch++;
    KillSelectionTimer(f);
}

static void ApplySelectionNow(AnnotFilterToolbar* f) {
    CancelPendingSelection(f);
    VirtListBox* lb = ActiveList(f);
    if (!f || !lb) {
        return;
    }
    WindowTab* tab = FilterTab(f);
    if (!tab) {
        return;
    }
    int itemNo = lb->GetCurrentSelection();
    if (itemNo < 0) {
        return;
    }
    Annotation* annot = VisibleAnnotAt(f, itemNo);
    if (!annot || annot == tab->selectedAnnotation) {
        return;
    }
    SetSelectedAnnotation(tab, annot, true);
}

static void PostedApplySelection(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    AnnotFilterToolbar* f = win->annotFilterToolbar;
    if (!f || f->selEpoch != f->applyEpoch) {
        return;
    }
    ApplySelectionNow(f);
}

static void ScheduleSelection(AnnotFilterToolbar* f) {
    if (!f) {
        return;
    }
    VirtListBox* lb = ActiveList(f);
    if (!lb) {
        return;
    }
    WindowTab* tab = FilterTab(f);
    if (!tab) {
        return;
    }
    int itemNo = lb->GetCurrentSelection();
    Annotation* annot = itemNo >= 0 ? VisibleAnnotAt(f, itemNo) : nullptr;
    if (annot == tab->selectedAnnotation) {
        CancelPendingSelection(f);
        return;
    }
    CancelPendingSelection(f);
    if (f->floatWnd && f->floatWnd->hwnd) {
        SetTimer(f->floatWnd->hwnd, kSelectionDebounceTimerId, kSelectionDebounceMs, nullptr);
        return;
    }
    f->applyEpoch = f->selEpoch;
    if (f->win) {
        uitask::Post(MkFunc0(PostedApplySelection, f->win), "ApplyAnnotFilterSelection");
    }
}

static void OnListTimer(AnnotFilterToolbar* f, int timerId) {
    if (!f || !f->win || timerId != (int)kSelectionDebounceTimerId) {
        return;
    }
    KillSelectionTimer(f);
    f->applyEpoch = f->selEpoch;
    uitask::Post(MkFunc0(PostedApplySelection, f->win), "ApplyAnnotFilterSelection");
}

static void OnListSelectionChanged(AnnotFilterToolbar* f) {
    UpdateFloatButtons(f);
    ScheduleSelection(f);
}

// AnnotationsWindowFollowPage: when the page being read changes, scroll the
// list so the first annotation on that page (or the next one after it) is at
// the top. The selection stays: selecting would also select on the page. A
// selected row on the current page (e.g. the one just clicked) isn't moved.
static void FollowCurrentPage(AnnotFilterToolbar* f, bool force) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    VirtListBox* lb = ActiveList(f);
    if (!gSettings->annotationsWindowFollowPage || !w || !lb || !HwndIsVisible(w->hwnd) || w->inlineEdit) {
        return;
    }
    WindowTab* tab = FilterTab(f);
    DocController* ctrl = tab ? tab->ctrl : nullptr;
    int pageNo = ctrl ? ctrl->CurrentPageNo() : 0;
    if (pageNo <= 0 || (pageNo == f->followedPage && !force)) {
        return;
    }
    f->followedPage = pageNo;
    int n = len(f->visibleAnnots);
    if (n == 0) {
        return;
    }
    Annotation* caret = VisibleAnnotAt(f, lb->GetCurrentSelection());
    if (caret && caret->pageNo == pageNo) {
        lb->EnsureVisible(lb->GetCurrentSelection());
        f->followedScrollY = lb->scrollY;
        return;
    }
    int idx = n - 1;
    for (int i = 0; i < n; i++) {
        if (f->visibleAnnots[i]->pageNo >= pageNo) {
            idx = i;
            break;
        }
    }
    if (lb->ScrollTo(lb->RowTop(idx))) {
        lb->Invalidate();
    }
    f->followedScrollY = lb->scrollY;
}

// "author — date" for the line under the note preview; empty parts drop out
static TempStr AnnotAuthorDateLineTemp(Annotation* annot) {
    Str author = Author(annot);
    TempStr date = FormatPdfDateLocalTimeTemp(ModificationDate(annot));
    if (len(author) > 0 && len(date) > 0) {
        return fmt("%s — %s", author, Str(date));
    }
    return len(author) > 0 ? str::DupTemp(author) : date;
}

static void PostedStartInlineEdit(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    StartInlineEdit(win->annotFilterToolbar);
}

// a double-click selects; on an expanded row it also opens the in-place
// editor: on the author / date line that field, elsewhere the comment
// (posted: creating a focused child mid mouse-handling misroutes the click's
// remaining messages)
static void OnListDoubleClick(AnnotFilterToolbar* f, Point pt) {
    ApplySelectionNow(f);
    if (!f || !f->win || !gSettings->annotationsWindowExpanded) {
        return;
    }
    AnnotFilterWindow* w = f->floatWnd;
    VirtListBox* lb = ActiveList(f);
    AnnotRowField field = AnnotRowField::Contents;
    if (w && lb) {
        int idx = lb->GetCurrentSelection();
        Rect rc = lb->ItemRect(idx);
        Annotation* annot = VisibleAnnotAt(f, idx);
        if (annot && !rc.IsEmpty()) {
            int lineDy = PlatformFontLineHeight(lb->font);
            bool hasMeta = len(Author(annot)) > 0 || len(FormatPdfDateLocalTimeTemp(ModificationDate(annot))) > 0;
            int metaTop = rc.y + DpiScale(kExpandedRowPadY) + lineDy;
            if (hasMeta && pt.y >= metaTop && pt.y < metaTop + lineDy) {
                field = pt.x < rc.x + rc.dx / 2 ? AnnotRowField::Author : AnnotRowField::Date;
            }
        }
    }
    if (w) {
        w->pendingField = field;
    }
    uitask::Post(MkFunc0(PostedStartInlineEdit, f->win), "StartAnnotInlineEdit");
}

static void OnListDrawItem(AnnotFilterToolbar* f, VirtListBox::DrawItemEvent* ev) {
    if (!f || !ev) {
        return;
    }
    Annotation* annot = VisibleAnnotAt(f, ev->itemIndex);
    if (!annot || !ev->listBox) {
        return;
    }
    Color colBg = ev->listBox->GetColor(kColListBg);
    Color colText = ev->listBox->GetColor(kColListText);
    if (gSettings->annotationsWindowExpanded) {
        DrawAnnotListRowExpanded(ev->gfx, ev->listBox->font, ev->itemRect, annot, f->filterWords, f->filterHlScratch,
                                 colBg, colText, ev->selected);
        return;
    }
    DrawAnnotationListRow(ev->gfx, ev->listBox->font, ev->itemRect, annot, f->filterWords, f->filterHlScratch, colBg,
                          colText, ev->selected);
}

static void OnListMeasureItems(AnnotFilterToolbar* f, VirtListBox::MeasureItemsEvent* ev) {
    if (!f || !ev || !gSettings->annotationsWindowExpanded) {
        return;
    }
    PlatformFont* font = ev->listBox->font;
    for (Annotation* annot : f->visibleAnnots) {
        VecAppend(*ev->heights, MeasureAnnotListRowExpanded(font, ev->itemsDx, annot));
    }
}

// the rows moved under the editor: the comment the user sees is still the one
// being edited, so keep the text (same as clicking away)
static void OnListScrolled(AnnotFilterToolbar* f) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    if (w && w->inlineEdit) {
        QueueEndInlineEdit(f, true);
    }
}

static void WireListBox(AnnotFilterToolbar* f, VirtListBox* lb, int dpi) {
    lb->dpi = dpi;
    lb->font = GetAppFont();
    lb->padding = DpiScaledInsets(1, 1);
    lb->idealSizeLines = 1;
    lb->SetModel(new ListBoxModelStrings());
    lb->onSelectionChanged = MkFunc0(OnListSelectionChanged, f);
    lb->onDoubleClick = MkFunc1(OnListDoubleClick, f);
    lb->onDrawItem = MkFunc1(OnListDrawItem, f);
    lb->onMeasureItems = MkFunc1(OnListMeasureItems, f);
    lb->onScrolled = MkFunc0(OnListScrolled, f);
    lb->onContextMenu = MkFunc1(OnListContextMenu, f);
    lb->SetFlag(vwfFocusable, false);
    ApplyListColorsTo(lb);
}

static bool FilterHomeEndMovesList(AnnotFilterToolbar* f, int vkey, bool isCtrl) {
    if (vkey != VK_HOME && vkey != VK_END) {
        return true;
    }
    if (isCtrl) {
        return true;
    }
    Edit* e = ActiveEdit(f);
    if (!e) {
        return true;
    }
    int selStart = 0;
    int selEnd = 0;
    EditGetSelection(e, selStart, selEnd);
    int textLen = EditGetTextLen(e);
    bool toEnd = (vkey == VK_END);
    return (selStart == selEnd) && (toEnd ? selEnd == textLen : selStart == 0);
}

static void HandleEscape(AnnotFilterToolbar* f) {
    Edit* e = ActiveEdit(f);
    if (!f || !e) {
        return;
    }
    if (len(e->GetTextTemp()) > 0) {
        e->SetText({});
        return;
    }
    if (f->win && f->win->hwndCanvas) {
        HwndSetFocus(f->win->hwndCanvas);
    }
}

static void OnFilterTextChanged(AnnotFilterToolbar* f) {
    if (!f || f->suppressFilterChanged) {
        return;
    }
    Edit* e = ActiveEdit(f);
    if (!e) {
        return;
    }
    WindowTab* tab = FilterTab(f);
    Annotation* keep = tab ? tab->selectedAnnotation : nullptr;
    SetAnnotFilter(f->filter, f->filterWords, e->GetTextTemp());
    LoadAnnotations(f);
    RebuildList(f);
    VirtListBox* lb = ActiveList(f);
    if (!lb) {
        return;
    }
    int idx = keep ? VecFind(f->visibleAnnots, keep) : -1;
    if (idx >= 0) {
        lb->SetCurrentSelection(idx);
        return;
    }
    if (len(f->visibleAnnots) > 0) {
        lb->SetCurrentSelection(0);
        ScheduleSelection(f);
        return;
    }
    if (tab) {
        SetSelectedAnnotation(tab, nullptr);
    }
}

static void OnFilterWndProc(AnnotFilterToolbar* f, ControlBase::WndProcEvent* ev) {
    if (!f || !ev) {
        return;
    }
    if (ev->msg == WM_CHAR &&
        (ev->wparam == VK_ESCAPE || ev->wparam == VK_RETURN || ev->wparam == '\r' || ev->wparam == '\n')) {
        ev->didHandle = true;
        ev->result = 0;
        return;
    }
    if (ev->msg == WM_KEYDOWN) {
        int vkey = (int)ev->wparam;
        bool isCtrl = IsCtrlPressed();
        bool isShift = IsShiftPressed();
        bool isAlt = IsAltPressed();
        if (vkey == VK_ESCAPE) {
            HandleEscape(f);
            ev->didHandle = true;
            ev->result = 0;
            return;
        }
        if (vkey == VK_RETURN) {
            ApplySelectionNow(f);
            ev->didHandle = true;
            ev->result = 0;
            return;
        }
        if (IsListNavKey(vkey) && ((vkey != VK_HOME && vkey != VK_END) || FilterHomeEndMovesList(f, vkey, isCtrl))) {
            VirtListBox* lb = ActiveList(f);
            if (!lb || lb->ItemsCount() == 0) {
                ev->didHandle = true;
                ev->result = 0;
                return;
            }
            VirtKeyEvent ke;
            ke.vkey = vkey;
            ke.isCtrl = isCtrl;
            ke.isShift = isShift;
            ke.isAlt = isAlt;
            lb->OnKeyDown(&ke);
            ev->didHandle = ke.didHandle;
            ev->result = 0;
            return;
        }
    }
    // Create() installs Edit::WndProc as onWndProc; we replaced it, so forward
    // NC paint / frame / Ctrl+Backspace to the edit itself.
    auto* e = (Edit*)ev->w;
    if (e) {
        e->WndProc(ev);
    }
}

static void WireFilterEdit(AnnotFilterToolbar* f, Edit* e) {
    if (!f || !e) {
        return;
    }
    e->onTextChanged = MkFunc0(OnFilterTextChanged, f);
    e->onWndProc = MkFunc1(OnFilterWndProc, f);
}

static AnnotFilterToolbar* GetOrCreate(MainWindow* win) {
    if (!win) {
        return nullptr;
    }
    if (win->annotFilterToolbar) {
        return win->annotFilterToolbar;
    }
    auto* f = new AnnotFilterToolbar();
    f->win = win;
    win->annotFilterToolbar = f;
    return f;
}

static int FilterEditPadR() {
    return UiEdgeDx() + DpiScale(4);
}

static bool FrameIsMaxOrFullscreen(MainWindow* win) {
    if (!win || !win->hwndFrame) {
        return false;
    }
    return win->IsFullScreenOrPresentation() || IsZoomed(win->hwndFrame);
}

static Rect AnnotFilterDefaultRect(MainWindow* win, int dx, int dy) {
    HWND hwnd = win->hwndFrame;
    Rect fr = HwndWindowRect(hwnd);
    int dpi = DpiGetForHwnd(hwnd);
    int gap = DpiScaleByDpi(dpi, kFloatWinGap);
    Rect area = (win->IsFullScreenOrPresentation()) ? HwndGetFullscreenRect(hwnd) : GetWorkAreaRect(fr, nullptr);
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
    return ShiftRectToWorkArea({x, fr.y, dx, dy}, nullptr, true);
}

// Placement must use the size Windows will give the window: SetWindowPos
// enforces OnGetMinMaxInfo's minimum and would widen it past the clamped spot.
static Rect AnnotFilterWindowPlacementRect(MainWindow* win, Size minSize) {
    if (!win || !win->hwndFrame) {
        return {};
    }
    int dpi = DpiGetForHwnd(win->hwndFrame);
    int dx = DpiScaleByDpi(dpi, 360);
    int dy = DpiScaleByDpi(dpi, 540);
    // where the user last moved / resized it, in this window or, for a new
    // window or session, in any window (AnnotationsWindowPos, #6675)
    Rect userPos = win->annotListFloatPosUserSet ? win->annotListFloatPos : gSettings->annotationsWindowPos;
    if (!userPos.IsEmpty()) {
        userPos.dx = std::max(userPos.dx, minSize.dx);
        userPos.dy = std::max(userPos.dy, minSize.dy);
        return ShiftRectToWorkArea(userPos, nullptr, true);
    }
    Rect saved = win->annotListFloatPos;
    if (saved.dx > 0) {
        dx = saved.dx;
    }
    if (saved.dy > 0) {
        dy = saved.dy;
    }
    dx = std::max(dx, minSize.dx);
    dy = std::max(dy, minSize.dy);
    // an empty saved rect means none was saved: keep it empty
    if (!saved.IsEmpty()) {
        saved.dx = std::max(saved.dx, minSize.dx);
        saved.dy = std::max(saved.dy, minSize.dy);
    }
    if (FrameIsMaxOrFullscreen(win) || saved.IsEmpty()) {
        return AnnotFilterDefaultRect(win, dx, dy);
    }
    return ShiftRectToWorkArea(saved, nullptr, true);
}

static void PositionAnnotFilterWindow(AnnotFilterWindow* w) {
    if (!w || !w->hwnd || !w->win) {
        return;
    }
    MINMAXINFO mmi{};
    WindowBase::GetMinMaxInfoEvent ev;
    ev.mmi = &mmi;
    w->OnGetMinMaxInfo(&ev);
    Size minSize = {(int)mmi.ptMinTrackSize.x, (int)mmi.ptMinTrackSize.y};
    Rect r = AnnotFilterWindowPlacementRect(w->win, minSize);
    SetWindowPos(w->hwnd, HWND_TOP, r.x, r.y, r.dx, r.dy, SWP_NOACTIVATE);
}

static void DeleteFloatSelected(AnnotFilterWindow* w) {
    if (!w || !w->win || !w->listBox) {
        return;
    }
    WindowTab* tab = w->win->CurrentTab();
    AnnotFilterToolbar* f = w->win->annotFilterToolbar;
    if (!tab || !f) {
        return;
    }
    // the comment editor may sit on an annotation about to be deleted
    EndInlineEdit(f, false);
    Vec<int> idxs;
    w->listBox->GetSelectedIndices(idxs);
    if (len(idxs) == 0) {
        int idx = w->listBox->GetCurrentSelection();
        if (idx >= 0) {
            VecAppend(idxs, idx);
        }
    }
    Vec<Annotation*> toDelete;
    for (int idx : idxs) {
        if (Annotation* a = VisibleAnnotAt(f, idx)) {
            VecAppend(toDelete, a);
        }
    }
    if (len(toDelete) == 0) {
        if (tab->selectedAnnotation) {
            VecAppend(toDelete, tab->selectedAnnotation);
        }
    }
    if (len(toDelete) == 0) {
        return;
    }
    Annotation* keepSelected = tab->selectedAnnotation;
    if (VecContains(toDelete, keepSelected)) {
        keepSelected = nullptr;
    }
    for (Annotation* annot : toDelete) {
        DeleteAnnotationFromUI(annot);
    }
    RefreshAnnotationLists(tab);
    SetSelectedAnnotation(tab, keepSelected, tab->selectedFromList);
    if (IsMainWindowValidAndNotClosing(w->win)) {
        MainWindowRerender(w->win);
    }
}

static void OnFloatDelete(AnnotFilterWindow* w, VirtMouseEvent*) {
    DeleteFloatSelected(w);
}

// right-click on a row: copy / edit / delete (#6365)
static void OnListContextMenu(AnnotFilterToolbar* f, VirtMouseEvent* ev) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    VirtListBox* lb = ActiveList(f);
    WindowTab* tab = FilterTab(f);
    if (!w || !lb || !tab) {
        return;
    }
    int idx = lb->ItemFromPoint(ev->pt);
    Annotation* annot = VisibleAnnotAt(f, idx);
    if (!annot) {
        return;
    }
    ev->didHandle = true;

    // like Explorer: right-click outside the selection selects that row
    if (!lb->IsSelected(idx)) {
        lb->SetCurrentSelection(idx);
        ApplySelectionNow(f);
    }
    int nSel = std::max(lb->SelectedCount(), 1);

    Vec<AnnotListMenuItem> items;
    AnnotListMenuItems(f->win, annot, nSel, items);
    HMENU menu = CreatePopupMenu();
    for (const AnnotListMenuItem& it : items) {
        UINT flags = MF_STRING | (it.disabled ? MF_GRAYED : 0);
        AppendMenuW(menu, flags, (UINT)it.id, ToWStrTemp(it.title).s);
    }

    Point pt = HwndClientToScreen(w->hwnd, ev->ptWindow);
    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, w->hwnd, nullptr);
    DestroyMenu(menu);

    switch ((AnnotListMenu)cmd) {
        case AnnotListMenu::CopyComment:
            CopyTextToClipboard(Contents(annot));
            break;
        case AnnotListMenu::Edit:
            SetSelectedAnnotation(tab, annot);
            uitask::Post(MkFunc0(StartSelectedAnnotContentsEdit, f->win), "StartAnnotContentsEdit");
            break;
        case AnnotListMenu::Delete:
            DeleteFloatSelected(w);
            break;
    }
}

// --- the in-place comment editor over an expanded row -----------------------

static void PostedAcceptInlineEdit(MainWindow* win) {
    if (IsMainWindowValid(win)) {
        EndInlineEdit(win->annotFilterToolbar, true);
    }
}

static void PostedCancelInlineEdit(MainWindow* win) {
    if (IsMainWindowValid(win)) {
        EndInlineEdit(win->annotFilterToolbar, false);
    }
}

// destroying a focused edit from inside its own wndproc is asking for trouble:
// end it from a posted task, like the page's contents editor does
static void QueueEndInlineEdit(AnnotFilterToolbar* f, bool accept) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    if (!w || !w->inlineEdit || w->inlineClosing || !f->win) {
        return;
    }
    w->inlineClosing = true;
    if (accept) {
        uitask::Post(MkFunc0(PostedAcceptInlineEdit, f->win), "AcceptAnnotInlineEdit");
    } else {
        uitask::Post(MkFunc0(PostedCancelInlineEdit, f->win), "CancelAnnotInlineEdit");
    }
}

static void EndInlineEdit(AnnotFilterToolbar* f, bool accept) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    if (!w || !w->inlineEdit) {
        return;
    }
    Annotation* annot = w->inlineAnnot;
    AnnotRowField field = w->inlineField;
    TempStr newText{};
    if (accept && annot) {
        newText = w->inlineEdit->GetTextTemp();
        str::NormalizeNewlinesToLFInPlace(newText);
    }
    Edit* edit = w->inlineEdit;
    w->inlineEdit = nullptr;
    w->inlineAnnot = nullptr;
    w->inlineClosing = false;
    delete edit;
    if (!accept || !annot || !AnnotationIsLive(annot)) {
        return;
    }
    bool changed = false;
    switch (field) {
        case AnnotRowField::Contents:
            changed = SetContents(annot, newText);
            break;
        case AnnotRowField::Author:
            changed = SetAuthor(annot, newText);
            break;
        case AnnotRowField::Date: {
            // text that is not a date leaves the timestamp as it was
            time_t t = 0;
            changed = ParsePdfDateLocalTime(newText, &t) && SetModificationDate(annot, t);
            break;
        }
    }
    if (changed) {
        AnnotChanged(FilterTab(f));
        // the comment is part of the row: its height may have changed
        RebuildList(f);
    }
}

static void OnInlineEditWndProc(AnnotFilterToolbar* f, ControlBase::WndProcEvent* ev) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    if (!w || !w->inlineEdit) {
        return;
    }
    if (ev->msg == WM_CHAR && ev->wparam == VK_ESCAPE) {
        // eat it so the edit doesn't beep after KEYDOWN queued the close
        ev->didHandle = true;
        ev->result = 0;
        return;
    }
    if (ev->msg == WM_KEYDOWN && ev->wparam == VK_ESCAPE) {
        ev->didHandle = true;
        ev->result = 0;
        QueueEndInlineEdit(f, false);
        return;
    }
    // the single-line author / date editors commit on plain Enter too
    if (ev->msg == WM_KEYDOWN && ev->wparam == VK_RETURN &&
        (IsCtrlPressed() || w->inlineField != AnnotRowField::Contents)) {
        ev->didHandle = true;
        ev->result = 0;
        QueueEndInlineEdit(f, true);
        return;
    }
    if (ev->msg == WM_KILLFOCUS) {
        // clicking anywhere else is "done", like the page's contents editor
        QueueEndInlineEdit(f, true);
    }
    auto* e = (Edit*)ev->w;
    if (e) {
        e->WndProc(ev);
    }
}

// Opens an editor in place over the selected expanded row: multi-line over
// the comment area, single-line over the author or the date. Esc cancels,
// (Ctrl+)Enter and clicking away commit.
static void StartInlineEdit(AnnotFilterToolbar* f) {
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    VirtListBox* lb = ActiveList(f);
    WindowTab* tab = FilterTab(f);
    if (!w || !lb || !tab || !gSettings->annotationsWindowExpanded) {
        return;
    }
    EndInlineEdit(f, true);
    AnnotRowField field = w->pendingField;
    int idx = lb->GetCurrentSelection();
    Annotation* annot = VisibleAnnotAt(f, idx);
    if (!annot || Type(annot) == AnnotationType::Widget) {
        return;
    }
    lb->EnsureVisible(idx);
    Rect rc = lb->ItemRect(idx);
    if (rc.IsEmpty()) {
        return;
    }

    int lineDy = PlatformFontLineHeight(lb->font);
    int headerLines = 1;
    if (len(Author(annot)) > 0 || len(FormatPdfDateLocalTimeTemp(ModificationDate(annot))) > 0) {
        headerLines = 2;
    }
    Rect lbRc = lb->ContentRectInWindow();
    Rect editRc;
    TempStr initial{};
    if (field == AnnotRowField::Contents) {
        // over the comment area: below the type and author / date lines
        int top = rc.y + DpiScale(kExpandedRowPadY) + (headerLines * lineDy) + DpiScale(kExpandedTextGap);
        int bottom = rc.Bottom() - DpiScale(kExpandedRowPadY);
        int minDy = (3 * lineDy) + DpiScale(10);
        int dy = std::max(bottom - top, minDy);
        dy = std::min(dy, lbRc.dy);
        if (top + dy > lbRc.Bottom()) {
            top = std::max(lbRc.y, lbRc.Bottom() - dy);
        }
        editRc = {rc.x, top, rc.dx, dy};
        initial = str::DupTemp(Contents(annot));
        str::NormalizeNewlinesToLFInPlace(initial);
        initial = str::LFToCRLFTemp(initial);
    } else {
        // over the author (left half) or the date (right half) of the meta line
        int top = rc.y + DpiScale(kExpandedRowPadY) + lineDy - DpiScale(2);
        int dy = lineDy + DpiScale(6);
        int half = rc.dx / 2;
        int x = field == AnnotRowField::Author ? rc.x : rc.x + half;
        editRc = {x, top, half, dy};
        initial = field == AnnotRowField::Author ? str::DupTemp(Author(annot))
                                                 : FormatPdfDateLocalTimeTemp(ModificationDate(annot));
    }

    Edit::CreateArgs args;
    args.parent = w->hwnd;
    args.isMultiLine = field == AnnotRowField::Contents;
    args.withFrame = true;
    args.textPadding = 3;
    args.font = GetAppFont();
    args.isRtl = IsUIRtl();
    auto* edit = new Edit();
    edit->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
    if (!edit->Create(args)) {
        delete edit;
        return;
    }
    edit->SetText(initial);
    edit->onWndProc = MkFunc1(OnInlineEditWndProc, f);

    w->inlineEdit = edit;
    w->inlineAnnot = annot;
    w->inlineField = field;
    w->inlineClosing = false;
    edit->SetBounds(editRc);
    edit->SetFocus();
    EditSetCursorPosAtEnd(edit);
}

static void OnFloatDiscard(AnnotFilterWindow* w, VirtMouseEvent*) {
    if (w && w->win) {
        HwndPostCommand(w->win->hwndFrame, CmdDiscardChanges);
    }
}

static void OnFloatSave(AnnotFilterWindow* w, VirtMouseEvent*) {
    if (w && w->win) {
        HwndPostCommand(w->win->hwndFrame, CmdSaveAnnotations);
    }
}

static void OnFloatSaveNew(AnnotFilterWindow* w, VirtMouseEvent*) {
    if (w && w->win) {
        HwndPostCommand(w->win->hwndFrame, CmdSaveAnnotationsNewFile);
    }
}

static VirtButton* NewFloatActionButton(HWND hwnd, Str text, bool enabled) {
    auto* b = NewThemedButton(hwnd, text, GetAppFont(), false);
    b->textPadding = DpiScaledInsets(2, 12);
    b->SetIsEnabled(enabled);
    return b;
}

static void UpdateFloatButtons(AnnotFilterToolbar* f) {
    if (!f || !f->floatWnd) {
        return;
    }
    if (f->win && f->win->isBeingClosed) {
        return;
    }
    AnnotFilterWindow* w = f->floatWnd;
    WindowTab* tab = FilterTab(f);
    int nSel = 0;
    if (w->listBox) {
        nSel = w->listBox->SelectedCount();
        if (nSel == 0 && w->listBox->GetCurrentSelection() >= 0) {
            nSel = 1;
        }
    }
    if (nSel == 0 && tab && tab->selectedAnnotation) {
        nSel = 1;
    }
    if (w->notePreview && w->listBox) {
        Annotation* annot = VisibleAnnotAt(f, w->listBox->GetCurrentSelection());
        w->notePreview->SetText(annot ? Contents(annot) : Str{});
        if (w->noteMeta) {
            w->noteMeta->SetText(annot ? AnnotAuthorDateLineTemp(annot) : Str{});
            w->noteMeta->RequestLayout();
        }
    }
    if (w->btnDelete) {
        w->btnDelete->SetIsEnabled(nSel > 0);
        if (nSel > 1) {
            w->btnDelete->SetText(fmt(Tr("Delete %d annotations").s, nSel));
        } else {
            w->btnDelete->SetText(Tr("Delete Annotation"));
        }
        w->btnDelete->RequestLayout();
    }
    bool dirty = false;
    if (tab && tab->AsFixed()) {
        dirty = EngineHasUnsavedAnnotations(tab->AsFixed()->GetEngine());
    }
    if (w->btnDiscard) {
        w->btnDiscard->SetIsEnabled(dirty);
    }
    if (w->btnSave) {
        w->btnSave->SetIsEnabled(dirty);
        w->btnSave->SetText(AnnotSaveLabelTemp(tab));
        w->btnSave->RequestLayout();
    }
    if (w->btnSaveNew) {
        w->btnSaveNew->SetIsEnabled(dirty);
    }
}

// re-reads AnnotationsWindowExpanded: the button, the row heights, the caret
static void ApplyExpanded(AnnotFilterWindow* w) {
    AnnotFilterToolbar* f = (w && w->win) ? w->win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    EndInlineEdit(f, true);
    if (w->btnExpand) {
        w->btnExpand->isSelected = gSettings->annotationsWindowExpanded;
    }
    VirtListBox* lb = ActiveList(f);
    if (lb) {
        lb->RemeasureItems();
        int sel = lb->GetCurrentSelection();
        if (sel >= 0) {
            lb->EnsureVisible(sel);
        }
        lb->Invalidate();
    }
    HwndInvalidate(w->hwnd, true);
}

// the note preview and the "?" beside the filter box. The expanded rows show
// the whole comment already, so the preview and they exclude each other.
static void OnFloatToggleNote(AnnotFilterWindow* w, VirtMouseEvent*) {
    gSettings->annotationsWindowShowNote = !gSettings->annotationsWindowShowNote;
    if (gSettings->annotationsWindowShowNote && gSettings->annotationsWindowExpanded) {
        gSettings->annotationsWindowExpanded = false;
        ApplyExpanded(w);
    }
    ScheduleSaveSettings();
    w->ApplyNoteVisibility();
}

// collapsed one-line rows vs. every annotation expanded to author, date and
// the whole comment
static void OnFloatToggleExpanded(AnnotFilterWindow* w, VirtMouseEvent*) {
    AnnotFilterToolbar* f = (w && w->win) ? w->win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    gSettings->annotationsWindowExpanded = !gSettings->annotationsWindowExpanded;
    if (gSettings->annotationsWindowExpanded && gSettings->annotationsWindowShowNote) {
        gSettings->annotationsWindowShowNote = false;
        w->ApplyNoteVisibility(); // also deselects the eye
    }
    ScheduleSaveSettings();
    ApplyExpanded(w);
}

static void OnFloatToggleFollow(AnnotFilterWindow* w, VirtMouseEvent*) {
    ToggleAnnotFilterFollow(w ? w->win : nullptr);
}

static void OnFloatSyntaxHelp(AnnotFilterWindow*, VirtMouseEvent*) {
    LaunchDocumentation(StrL(kAnnotSearchSyntaxDocUri));
}

// the note preview's height in lines (AnnotationsWindowNoteLines), clamped
static int NoteLines() {
    return limitValue(gSettings->annotationsWindowNoteLines, 1, 40);
}

// dragging the bar above the note preview resizes it; the list takes the
// rest. The height snaps to whole text lines and persists.
static void OnNoteSplitterMove(AnnotFilterWindow* w, VirtSplitter::MoveEvent* ev) {
    VirtFixedLinesText* np = w->notePreview;
    VirtListBox* lb = w->listBox;
    if (!np || !lb || np->nLines <= 0) {
        return;
    }
    Rect npb = np->BoundsInWindow();
    Rect lbb = lb->BoundsInWindow();
    Point cur = HwndGetCursorPos(w->hwnd);
    int gap = DpiScaleByDpi(w->GetDpi(), kFloatWinGap);
    int pad = np->padding.top + np->padding.bottom;
    // FixedDy = n*(lineDy+2) - 2 + pad, so one line costs (FixedDy - pad + 2) / n
    int perLine = std::max((np->FixedDy() - pad + 2) / np->nLines, 1);
    int bottom = npb.y + npb.dy; // the preview's bottom edge stays put
    int wantDy = bottom - cur.y - gap / 2;
    int lines = (wantDy - pad + 2 + perLine / 2) / perLine;
    // the list keeps at least three rows
    int pool = bottom - lbb.y - gap - 3 * lb->GetItemHeight();
    int maxLines = std::max((pool - pad + 2) / perLine, 1);
    lines = limitValue(lines, 1, std::min(maxLines, 40));
    if (ev->queryOnly || lines == np->nLines) {
        return;
    }
    EndInlineEdit(w->win ? w->win->annotFilterToolbar : nullptr, true);
    np->nLines = lines;
    gSettings->annotationsWindowNoteLines = lines;
    ScheduleSaveSettings();
    w->DoLayout();
    HwndInvalidate(w->hwnd, true);
}

static VirtIconButton* NewFloatIconButton(AnnotFilterWindow* w, Str tooltip,
                                          void (*onClick)(AnnotFilterWindow*, VirtMouseEvent*)) {
    auto* b = new VirtIconButton();
    int pad = DpiScale(4);
    b->padding = Insets{pad, pad, pad, pad};
    b->SetTooltip(tooltip);
    b->onClick = MkFunc1(onClick, w);
    return b;
}

void AnnotFilterWindow::UpdateIcons(int dpi) {
    int isz = RoundUp(DpiScaleByDpi(dpi, 16), 4);
    int rad = ThemeIsWin11() ? DpiScaleByDpi(dpi, 4) : 0;
    if (btnExpand) {
        btnExpand->pixmap = GetCachedPixmapForSvg(Str(gIconListDetails), isz, isz);
        btnExpand->cornerRadius = rad;
    }
    if (btnFollow) {
        btnFollow->pixmap = GetCachedPixmapForSvg(Str(gIconCurrentLocation), isz, isz);
        btnFollow->cornerRadius = rad;
    }
    if (btnNote) {
        btnNote->pixmap = GetCachedPixmapForSvg(Str(gIconEye), isz, isz);
        btnNote->cornerRadius = rad;
    }
    if (btnHelp) {
        btnHelp->pixmap = GetCachedPixmapForSvg(Str(gIconHelpCircle), isz, isz);
        btnHelp->cornerRadius = rad;
    }
}

void AnnotFilterWindow::ApplyNoteVisibility() {
    bool show = gSettings->annotationsWindowShowNote;
    if (btnNote) {
        btnNote->isSelected = show;
    }
    Visibility vis = show ? Visibility::Visible : Visibility::Collapse;
    if (notePreview) {
        notePreview->SetVisibility(vis);
    }
    if (noteSplitter) {
        noteSplitter->SetVisibility(vis);
    }
    if (noteMeta) {
        noteMeta->SetVisibility(vis);
    }
    DoLayout();
    HwndInvalidate(hwnd, true);
}

void AnnotFilterWindow::BuildLayout() {
    int pad = DpiScale(kFloatWinPadding);
    int gap = DpiScale(kFloatWinGap);
    header = new HBox();
    header->alignCross = CrossAxisAlign::CrossCenter;
    header->gap = gap;
    header->rtl = IsUIRtl();
    header->AddChild(edit, 1);
    header->AddChild(btnFollow);
    header->AddChild(btnExpand);
    header->AddChild(btnNote);
    header->AddChild(btnHelp);

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    vbox->AddChild(header);
    headerListGap = new Spacer(0, gap);
    vbox->AddChild(headerListGap);
    vbox->AddChild(listBox, 1);
    vbox->AddChild(noteSplitter);
    vbox->AddChild(notePreview);
    vbox->AddChild(noteMeta);
    listButtonsGap = new Spacer(0, gap);
    vbox->AddChild(listButtonsGap);
    buttonsBox = new VBox();
    buttonsBox->alignCross = CrossAxisAlign::Stretch;
    buttonsBox->gap = gap;
    buttonsBox->AddChild(btnDelete);
    buttonsBox->AddChild(btnDiscard);
    buttonsBox->AddChild(btnSave);
    buttonsBox->AddChild(btnSaveNew);
    vbox->AddChild(buttonsBox);

    rootPadding = new Padding(vbox, Insets{pad, pad, pad, pad});
    layout = rootPadding;
    layoutDpi = GetDpi();
}

bool AnnotFilterWindow::Create(MainWindow* mainWin) {
    win = mainWin;
    AnnotFilterToolbar* f = GetOrCreate(win);
    auto colBg = ThemeWindowControlBackgroundColor();
    auto colTxt = ThemeWindowTextColor();

    {
        CreateCustomArgs args;
        args.visible = false;
        args.title = Tr("Annotations");
        args.className = WStr(kAnnotFilterFloatClassName);
        args.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
        args.exStyle = ThemeIsWin11() ? WS_EX_DLGMODALFRAME : WS_EX_TOOLWINDOW;
        args.isRtl = IsUIRtl();
        args.pos = AnnotFilterWindowPlacementRect(win, {});
        args.bgColor = colBg;
        CreateCustom(args);
    }
    if (!hwnd) {
        return false;
    }
    SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, (LONG_PTR)win->hwndFrame);
    SetColors(colTxt, colBg);
    DarkModeApplyToTitleBar(hwnd);

    {
        Edit::CreateArgs args;
        args.parent = hwnd;
        args.font = GetAppFont();
        args.isRtl = IsUIRtl();
        args.withFrame = true;
        args.noTheme = true;
        args.selectAllOnFocus = true;
        args.centerTextVert = true;
        args.marginLeft = UiEdgeDx();
        args.marginRight = FilterEditPadR();
        edit = new Edit();
        edit->SetColors(colTxt, colBg);
        edit->winuiFill = ThemeIsWin11();
        edit->Create(args);
        edit->SetIdealWidthFromText(fmt(Tr("filter %d annotations").s, 999), DpiScale(8));
        EditSetCueText(edit, fmt(Tr("filter %d annotations").s, 0));
        WireFilterEdit(f, edit);
    }

    {
        listBox = new VirtListBox();
        WireListBox(f, listBox, GetDpi());
        listBox->multiSelect = true;
        listBox->SetFlag(vwfFocusable, true);
    }

    btnDelete = NewFloatActionButton(hwnd, Tr("Delete Annotation"), false);
    btnDelete->onClick = MkFunc1(OnFloatDelete, this);
    btnDiscard = NewFloatActionButton(hwnd, Tr("Discard changes"), false);
    btnDiscard->onClick = MkFunc1(OnFloatDiscard, this);
    btnSave = NewFloatActionButton(hwnd, Tr("Save changes to existing PDF"), false);
    btnSave->onClick = MkFunc1(OnFloatSave, this);
    btnSaveNew = NewFloatActionButton(hwnd, Tr("Save changes to a new PDF"), false);
    btnSaveNew->onClick = MkFunc1(OnFloatSaveNew, this);

    btnExpand = NewFloatIconButton(this, Tr("Show author, date and the whole comment"), OnFloatToggleExpanded);
    btnExpand->isSelected = gSettings->annotationsWindowExpanded;
    btnFollow = NewFloatIconButton(this, Tr("Scroll to the annotations of the current page"), OnFloatToggleFollow);
    btnFollow->isSelected = gSettings->annotationsWindowFollowPage;
    btnNote = NewFloatIconButton(this, Tr("Show the selected annotation's note"), OnFloatToggleNote);
    btnHelp = NewFloatIconButton(this, Tr("Search syntax"), OnFloatSyntaxHelp);
    UpdateIcons(GetDpi());
    {
        auto* c = new VirtFixedLinesText();
        c->font = GetAppFont();
        c->nLines = NoteLines();
        c->borderCol = ThemeEdgeColor();
        c->padding = DpiScaledInsets(4);
        notePreview = c;
    }
    {
        noteSplitter = new VirtSplitter();
        noteSplitter->type = SplitterType::Horiz;
        noteSplitter->thickness = DpiScale(kFloatWinGap);
        noteSplitter->onMove = MkFunc1(OnNoteSplitterMove, this);
    }
    {
        noteMeta = new VirtText(Str{}, GetAppFont());
        noteMeta->align = VirtTextAlign::Right;
        noteMeta->SetColor(kColText, EnsureContrast(ThemeWindowTextDisabledColor(), colBg));
    }

    BuildLayout();
    ApplyNoteVisibility();
    DarkModeApplyToPopupWindow(hwnd);
    HwndSetRoundCorners(hwnd, ThemeIsWin11());
    return true;
}

void AnnotFilterWindow::SavePos() {
    if (!win || !hwnd || !HwndIsVisible(hwnd)) {
        return;
    }
    win->annotListFloatPos = HwndWindowRect(hwnd);
}

void AnnotFilterWindow::ApplyDarkMode() {
    DarkModeApplyToTitleBar(hwnd);
    HwndSetRoundCorners(hwnd, ThemeIsWin11());
}

void AnnotFilterWindow::UpdateTheme() {
    WindowBase::UpdateTheme();
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR wantEx = ThemeIsWin11() ? ((ex & ~(LONG_PTR)WS_EX_TOOLWINDOW) | WS_EX_DLGMODALFRAME)
                                     : ((ex & ~(LONG_PTR)WS_EX_DLGMODALFRAME) | WS_EX_TOOLWINDOW);
    if (wantEx != ex) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, wantEx);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    auto colBg = ThemeWindowControlBackgroundColor();
    auto colTxt = ThemeWindowTextColor();
    SetColors(colTxt, colBg);
    if (edit) {
        edit->SetColors(colTxt, colBg);
        edit->winuiFill = ThemeIsWin11();
        edit->ApplyRoundedFrame();
    }
    ApplyListColorsTo(listBox);
    if (notePreview) {
        notePreview->borderCol = ThemeIsWin11() ? Win11CardStrokeColor(colBg) : ThemeEdgeColor();
    }
    if (noteMeta) {
        noteMeta->SetColor(kColText, EnsureContrast(ThemeWindowTextDisabledColor(), colBg));
    }
    UpdateIcons(GetDpi());
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    UpdateFloatButtons(f);
}

void AnnotFilterWindow::UpdateDpi(int dpi) {
    if (dpi <= 0 || dpi == layoutDpi) {
        return;
    }
    if (!layout || !edit || !listBox) {
        return;
    }
    EndInlineEdit(win ? win->annotFilterToolbar : nullptr, true);
    PlatformFont* appFont = GetAppFontForDpi(dpi);
    edit->SetFont(appFont);
    listBox->font = appFont;
    listBox->dpi = dpi;
    listBox->RemeasureItems();
    UpdateIcons(dpi);
    if (notePreview) {
        notePreview->font = appFont;
        notePreview->padding = DpiScaledInsets(4);
    }
    if (noteMeta) {
        noteMeta->font = appFont;
    }
    int pad = DpiScaleByDpi(dpi, kFloatWinPadding);
    int gap = DpiScaleByDpi(dpi, kFloatWinGap);
    if (header) {
        header->gap = gap;
    }
    if (headerListGap) {
        headerListGap->dy = gap;
    }
    if (noteSplitter) {
        noteSplitter->thickness = gap;
    }
    if (rootPadding) {
        rootPadding->insets = Insets{pad, pad, pad, pad};
    }
    if (listButtonsGap) {
        listButtonsGap->dy = gap;
    }
    if (buttonsBox) {
        buttonsBox->gap = gap;
    }
    Insets btnPad{DpiScaleByDpi(dpi, 2), DpiScaleByDpi(dpi, 12), DpiScaleByDpi(dpi, 2), DpiScaleByDpi(dpi, 12)};
    VirtButton* btns[] = {btnDelete, btnDiscard, btnSave, btnSaveNew};
    for (VirtButton* b : btns) {
        if (b) {
            b->font = appFont;
            b->textPadding = btnPad;
        }
    }
    layoutDpi = dpi;
    DoLayout();
}

void AnnotFilterWindow::OnSize(WindowBase::SizeEvent* ev) {
    if (ev->msg == WM_SIZE) {
        // the rows re-wrap to the new width, so the editor's spot is gone
        EndInlineEdit(win ? win->annotFilterToolbar : nullptr, true);
        HwndInvalidate(hwnd, true);
        return;
    }
    if (ev->msg == WM_EXITSIZEMOVE) {
        HwndInvalidate(hwnd, true);
        SavePos();
        if (win && !win->annotListFloatPos.IsEmpty()) {
            win->annotListFloatPosUserSet = true;
            // remembered across sessions; SaveSettings() writes it out
            gSettings->annotationsWindowPos = win->annotListFloatPos;
        }
    }
}

void AnnotFilterWindow::OnTimer(WindowBase::TimerEvent* ev) {
    if (!win || ev->timerId != kSelectionDebounceTimerId) {
        return;
    }
    KillTimer(hwnd, ev->timerId);
    OnListTimer(win->annotFilterToolbar, (int)ev->timerId);
}

void AnnotFilterWindow::OnDpiChanged(WindowBase::DpiChangedEvent* ev) {
    HandleDpiChanged(this, ev);
}

void AnnotFilterWindow::OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev) {
    auto* mmi = ev->mmi;
    if (layout) {
        int clientMinDx = layout->MinIntrinsicWidth(0);
        int clientMinDy = layout->MinIntrinsicHeight(clientMinDx);
        Rect wr = HwndWindowRect(hwnd);
        Rect cr = HwndClientRect(hwnd);
        mmi->ptMinTrackSize.x = clientMinDx + (wr.dx - cr.dx);
        mmi->ptMinTrackSize.y = clientMinDy + (wr.dy - cr.dy);
        return;
    }
    int pad = DpiScale(kFloatWinPadding);
    mmi->ptMinTrackSize.x = (2 * pad) + DpiScale(240);
    mmi->ptMinTrackSize.y = (2 * pad) + DpiScale(160);
}

void AnnotFilterWindow::OnClose(WindowBase::CloseEvent* /*ev*/) {
    // the caption close only hides: Find Annotation opens the same window again
    if (win) {
        HideAnnotFilterWindow(win);
    }
}

void AnnotFilterWindow::OnKeyDown(KeyEvent* ev) {
    // keys typed into the in-place comment editor are text, not list commands
    if (inlineEdit && ev->hwnd == inlineEdit->hwnd) {
        return;
    }
    bool filterFocused = edit && ev->hwnd == edit->hwnd;
    if (ev->vkey == VK_DELETE) {
        if (filterFocused) {
            return;
        }
        DeleteFloatSelected(this);
        ev->didHandle = true;
        return;
    }
    if (filterFocused || !listBox) {
        return;
    }
    if ((ev->vkey == 'A' && ev->isCtrl && !ev->isAlt) || IsListNavKey(ev->vkey)) {
        VirtKeyEvent ke;
        ke.vkey = ev->vkey;
        ke.isCtrl = ev->isCtrl;
        ke.isShift = ev->isShift;
        ke.isAlt = ev->isAlt;
        listBox->OnKeyDown(&ke);
        ev->didHandle = ke.didHandle;
    }
}

static AnnotFilterWindow* CreateAnnotFilterWindow(MainWindow* win) {
    auto* w = new AnnotFilterWindow();
    w->onSize = MkMethod1<AnnotFilterWindow, WindowBase::SizeEvent*, &AnnotFilterWindow::OnSize>(w);
    w->onDpiChanged = MkMethod1<AnnotFilterWindow, WindowBase::DpiChangedEvent*, &AnnotFilterWindow::OnDpiChanged>(w);
    w->onGetMinMaxInfo =
        MkMethod1<AnnotFilterWindow, WindowBase::GetMinMaxInfoEvent*, &AnnotFilterWindow::OnGetMinMaxInfo>(w);
    w->onClose = MkMethod1<AnnotFilterWindow, WindowBase::CloseEvent*, &AnnotFilterWindow::OnClose>(w);
    w->onKeyDown = MkMethod1<AnnotFilterWindow, KeyEvent*, &AnnotFilterWindow::OnKeyDown>(w);
    w->onTimer = MkMethod1<AnnotFilterWindow, WindowBase::TimerEvent*, &AnnotFilterWindow::OnTimer>(w);
    if (!w->Create(win)) {
        delete w;
        return nullptr;
    }
    return w;
}

void ShowAnnotFilterWindow(MainWindow* win) {
    AnnotFilterToolbar* f = GetOrCreate(win);
    if (!f) {
        return;
    }
    if (!f->floatWnd) {
        f->floatWnd = CreateAnnotFilterWindow(win);
        if (!f->floatWnd) {
            return;
        }
    }
    StartLoadingAnnotationsForUi(win->CurrentTab());
    LoadAnnotations(f);
    RebuildList(f);
    UpdateFloatButtons(f);
    PositionAnnotFilterWindow(f->floatWnd);
    Rect wr = HwndWindowRect(f->floatWnd->hwnd);
    f->floatWnd->UpdateDpi(DpiGetForPoint(wr.x + (wr.dx / 2), wr.y + (wr.dy / 2)));
    f->floatWnd->DoLayout();
    // Ctrl+W always; Esc only with EscToExit (issue #6124)
    f->floatWnd->closeOnCtrlW = true;
    f->floatWnd->closeOnEsc = gSettings->escToExit;
    ShowWindow(f->floatWnd->hwnd, SW_SHOW);
    FollowCurrentPage(f, true);
    if (f->floatWnd->edit) {
        f->floatWnd->edit->SetFocus();
    }
}

// what the follow button does (AnnotationsWindowFollowPage); turning it on
// scrolls to the current page right away. Tests call it over -dbg-control
void ToggleAnnotFilterFollow(MainWindow* win) {
    if (!win) {
        return;
    }
    gSettings->annotationsWindowFollowPage = !gSettings->annotationsWindowFollowPage;
    ScheduleSaveSettings();
    AnnotFilterToolbar* f = win->annotFilterToolbar;
    AnnotFilterWindow* w = f ? f->floatWnd : nullptr;
    if (!w) {
        return;
    }
    if (w->btnFollow) {
        w->btnFollow->isSelected = gSettings->annotationsWindowFollowPage;
    }
    FollowCurrentPage(f, true);
    HwndInvalidate(w->hwnd, true);
}

// what the eye button does; tests call it over -dbg-control
void ToggleAnnotFilterNote(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->floatWnd) {
        return;
    }
    OnFloatToggleNote(f->floatWnd, nullptr);
}

// what the expand button does; tests call it over -dbg-control
void ToggleAnnotFilterExpanded(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->floatWnd) {
        return;
    }
    OnFloatToggleExpanded(f->floatWnd, nullptr);
}

// tests start an in-place field edit over -dbg-control: 0 comment, 1 author,
// 2 date (a script cannot land a double-click on the meta line reliably)
void AnnotFilterStartFieldEdit(MainWindow* win, int field) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->floatWnd) {
        return;
    }
    f->floatWnd->pendingField = (AnnotRowField)limitValue(field, 0, 2);
    StartInlineEdit(f);
}

void HideAnnotFilterWindow(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->floatWnd || !f->floatWnd->hwnd) {
        return;
    }
    EndInlineEdit(f, true);
    f->floatWnd->SavePos();
    if (HwndIsVisible(f->floatWnd->hwnd)) {
        ShowWindow(f->floatWnd->hwnd, SW_HIDE);
    }
}

bool IsFloatingAnnotListVisible(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    return f && f->floatWnd && f->floatWnd->hwnd && HwndIsVisible(f->floatWnd->hwnd);
}

void UpdateAnnotFilterToolbar(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    ApplyListColors(f);
    if (f->floatWnd) {
        f->floatWnd->UpdateTheme();
    }
    if (!win->pdfAnnotationsToolbarEnabled) {
        HideAnnotFilterWindow(win);
        return;
    }
    Edit* e = ActiveEdit(f);
    bool filterFocused = e && e->IsFocused();
    VirtListBox* lb = ActiveList(f);
    if (lb) {
        // an annotation's comment may have changed (e.g. the page's contents
        // editor), and the comment is part of an expanded row's height
        lb->RemeasureItems();
    }
    if (lb && !filterFocused) {
        WindowTab* tab = FilterTab(f);
        Annotation* keep = tab ? tab->selectedAnnotation : nullptr;
        int idx = keep ? VecFind(f->visibleAnnots, keep) : -1;
        if (idx >= 0 && lb->GetCurrentSelection() != idx) {
            lb->SetCurrentSelection(idx);
        }
    }
    UpdateCue(f);
    UpdateFloatButtons(f);
}

// The cached Annotation* belong to an engine the caller is about to destroy.
// Drop them now - a paint between here and the refresh below would otherwise
// read freed annotations - and re-read from whatever tab is current once the
// close has finished.
void ClearAnnotFilterAnnotations(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    // the annotations are about to be freed with their engine
    EndInlineEdit(f, false);
    CancelPendingSelection(f);
    VecReset(f->annotations);
    VecReset(f->visibleAnnots);
    if (VirtListBox* lb = ActiveList(f)) {
        lb->SetModel(NewAnnotListModel(f));
        lb->Invalidate();
        // another document's list: the refresh follows its page
        f->followedPage = 0;
        f->followedScrollY = lb->scrollY;
    }
    UpdateCue(f);
    UpdateFloatButtons(f);
    PostForWindow(win, PostedRefreshAnnots, "RefreshAnnotFilterAnnots");
}

void RefreshAnnotFilterAnnotations(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    LoadAnnotations(f);
    RebuildList(f);
    UpdateFloatButtons(f);
    // more annotations loaded (or one changed): follow again unless the user
    // has scrolled the list away from where following left it
    VirtListBox* lb = ActiveList(f);
    if (lb && lb->scrollY == f->followedScrollY) {
        FollowCurrentPage(f, true);
    }
}

void AnnotFilterPageChanged(MainWindow* win) {
    FollowCurrentPage(win ? win->annotFilterToolbar : nullptr, false);
}

void DeleteAnnotFilterToolbar(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f) {
        return;
    }
    if (f->floatWnd) {
        EndInlineEdit(f, false);
        f->floatWnd->SavePos();
        AnnotFilterWindow* w = f->floatWnd;
        f->floatWnd = nullptr;
        w->win = nullptr;
        delete w;
    }
    win->annotFilterToolbar = nullptr;
    delete f;
}

void ApplyAnnotFilterText(MainWindow* win, Str text) {
    AnnotFilterToolbar* f = GetOrCreate(win);
    if (!f) {
        return;
    }
    SetAnnotFilter(f->filter, f->filterWords, text);
    LoadAnnotations(f);
    RebuildList(f);
    UpdateFloatButtons(f);
    Edit* e = ActiveEdit(f);
    if (e) {
        f->suppressFilterChanged = true;
        e->SetText(text);
        f->suppressFilterChanged = false;
    }
    VirtListBox* lb = ActiveList(f);
    if (lb) {
        lb->Invalidate();
    }
}

void PaintAnnotFilterWindow(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    if (!f || !f->floatWnd || !f->floatWnd->hwnd) {
        return;
    }
    InvalidateRect(f->floatWnd->hwnd, nullptr, TRUE);
    UpdateWindow(f->floatWnd->hwnd);
    VirtListBox* lb = ActiveList(f);
    if (lb) {
        lb->Invalidate();
    }
}

TempStr AnnotFilterToolbarStateTemp(MainWindow* win) {
    AnnotFilterToolbar* f = win ? win->annotFilterToolbar : nullptr;
    bool floatVisible = f && f->floatWnd && f->floatWnd->hwnd && HwndIsVisible(f->floatWnd->hwnd);
    int nAll = f ? len(f->annotations) : 0;
    int nVisible = f ? len(f->visibleAnnots) : 0;
    VirtListBox* lb = ActiveList(f);
    int sel = lb ? lb->GetCurrentSelection() : -1;
    Rect wr = floatVisible ? HwndWindowRect(f->floatWnd->hwnd) : Rect{};
    str::Builder out;
    out.Append(fmt("annotFilter floatVisible=%d floatRect=%d,%d,%d,%d nAll=%d nVisible=%d sel=%d\n",
                   floatVisible ? 1 : 0, wr.x, wr.y, wr.dx, wr.dy, nAll, nVisible, sel));
    if (f && f->floatWnd && f->floatWnd->notePreview) {
        VirtFixedLinesText* np = f->floatWnd->notePreview;
        bool shown = np->GetVisibility() == Visibility::Visible;
        Rect nr = np->BoundsInWindow();
        out.Append(fmt("note=%d noteWrapDx=%d noteDx=%d noteLines=%d noteRect=%d,%d,%d,%d noteText=%s\n", shown ? 1 : 0,
                       np->layoutDx, np->ContentRectInWindow().dx, np->nLines, nr.x, nr.y, nr.dx, nr.dy,
                       np->PlainTextTemp()));
        VirtText* nm = f->floatWnd->noteMeta;
        out.Append(fmt("noteMeta=%s\n", nm ? nm->s : Str{}));
    }
    if (f) {
        Annotation* caret = VisibleAnnotAt(f, sel);
        out.Append(fmt("selAuthor=%s selDate=%s\n", caret ? Author(caret) : Str{},
                       caret ? Str(FormatPdfDateLocalTimeTemp(ModificationDate(caret))) : Str{}));
    }
    int deleteOn = 0;
    int discardOn = 0;
    int saveOn = 0;
    int nSel = 0;
    int itemDy = 0;
    int listY = 0;
    Rect saveNewRc{};
    if (f && f->floatWnd) {
        deleteOn = f->floatWnd->btnDelete && f->floatWnd->btnDelete->IsEnabled() ? 1 : 0;
        discardOn = f->floatWnd->btnDiscard && f->floatWnd->btnDiscard->IsEnabled() ? 1 : 0;
        saveOn = f->floatWnd->btnSave && f->floatWnd->btnSave->IsEnabled() ? 1 : 0;
        if (f->floatWnd->listBox) {
            nSel = f->floatWnd->listBox->SelectedCount();
            itemDy = f->floatWnd->listBox->GetItemHeight();
            listY = f->floatWnd->listBox->BoundsInWindow().y;
        }
        if (f->floatWnd->btnSaveNew) {
            saveNewRc = f->floatWnd->btnSaveNew->BoundsInWindow();
        }
    }
    Color saveNewBg = kColorUnset;
    Color saveNewTxt = kColorUnset;
    if (f && f->floatWnd && f->floatWnd->btnSaveNew) {
        saveNewBg = f->floatWnd->btnSaveNew->GetColor(kColBtnBg);
        saveNewTxt = f->floatWnd->btnSaveNew->TextColor(saveNewBg);
    }
    out.Append(
        fmt("deleteEnabled=%d discardEnabled=%d saveEnabled=%d nSel=%d itemDy=%d listY=%d "
            "saveNewRect=%d,%d,%d,%d saveNewText=%s saveNewBg=%s\n",
            deleteOn, discardOn, saveOn, nSel, itemDy, listY, saveNewRc.x, saveNewRc.y, saveNewRc.dx, saveNewRc.dy,
            SerializeColorTemp(saveNewTxt), SerializeColorTemp(saveNewBg)));
    bool inlineEditing = f && f->floatWnd && f->floatWnd->inlineEdit;
    out.Append(
        fmt("expanded=%d inlineEdit=%d rowDy=", (int)gSettings->annotationsWindowExpanded, inlineEditing ? 1 : 0));
    lb = ActiveList(f);
    int nRows = lb ? std::min(lb->ItemsCount(), 8) : 0;
    for (int i = 0; i < nRows; i++) {
        out.Append(fmt(i > 0 ? ",%d" : "%d", lb->ItemRect(i).dy));
    }
    out.Append(StrL("\n"));
    int topRow = lb && lb->ItemsCount() > 0 ? lb->RowFromY(lb->scrollY) : -1;
    out.Append(AnnotFilterFollowStateTemp(f, topRow));
    return ToStrTemp(out);
}
