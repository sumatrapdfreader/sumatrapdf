/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's TabGroupsManage.cpp is an overlapped window with an Edit, a
// VirtListBox it custom-draws and three buttons. Where the platform can have
// such a window (gui/ToolWindow.h) it is that, in orig's sizes; elsewhere a
// gpui Dialog with the same rows. The model (Settings.TabGroups, save /
// restore / delete) is orig's.

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Tabs.h"
#include "Translations.h"
#include "Theme.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "shared/PdfToolsCommon.h"
#include "SumatraDialogs.h"
#include "TabGroupsManage.h"
#include "AppHelpersCommon.h"

#include "SumatraLog.h"

struct TabGroupsDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    TabGroupDialogMode mode = TabGroupDialogMode::Save;
    int sel = -1;
    gpui::InputState* editName = nullptr;
    // Save: the group follows the window's tabs
    bool autoSync = false;
    bool pin = false;
    TabGroup* selected = nullptr;
    bool wantFocus = false;
    float scrollY = 0;
    // orig's window, where the platform can have one; null: a dialog in the
    // frame
    ToolWindow* tw = nullptr;
    // the list's view height in that window, known once it was laid out
    float listViewDy = 0;
    // its main window closed and it was handed to `win`: not the window that
    // main window is asked for (orig's keeps the closed window's pointer)
    bool inherited = false;
};

// orig's gTabGroupsWnds: a window per main window and mode, so Save and
// Restore can be up together, and for each main window. ng: a closed one
// stays in the list (not visible) and is used again
static Vec<TabGroupsDlg*> gTabGroupsDlgs;
static TabGroupsDlg gNoTabGroupsDlg;
// the one the code below works on; every entry point sets it
static TabGroupsDlg* gTg = &gNoTabGroupsDlg;

// the dialog in the frame: there is room for one
static TabGroupsDlg* FrameDlg() {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (d->visible && !d->tw) {
            return d;
        }
    }
    return nullptr;
}

// makes the dialog an event of `cx` belongs to the current one
static void UseDlgOf(gp::Ctx* cx) {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (d->visible && d->tw && cx && ToolWindowGpui(d->tw) == cx->win) {
            gTg = d;
            return;
        }
    }
    if (TabGroupsDlg* d = FrameDlg()) {
        gTg = d;
    }
}

// orig's lookup in ShowTabGroupsDialog: the window of `win` in `mode`
static TabGroupsDlg* WindowDlgOf(MainWindow* win, TabGroupDialogMode mode) {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (d->visible && d->tw && !d->inherited && d->win == win && d->mode == mode) {
            return d;
        }
    }
    return nullptr;
}

static TabGroupsDlg* UnusedDlg() {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (!d->visible && !d->tw) {
            return d;
        }
    }
    auto* d = new TabGroupsDlg();
    VecAppend(gTabGroupsDlgs, d);
    return d;
}

struct TabGroupsView {
    static void OnOk(TabGroupsView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(TabGroupsView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnRowClick(TabGroupsView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx);
    static void OnDelete(TabGroupsView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnInput(TabGroupsView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnScroll(TabGroupsView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnPin(TabGroupsView*, gp::Ctx*, const gp::ClickEvent*);
    static void OnRename(TabGroupsView*, gp::Ctx*, const gp::ClickEvent*);
    static void OnMove(TabGroupsView*, gp::Ctx*, const gp::ClickEvent*, int64_t delta);
    static void OnCover(TabGroupsView*, gp::Ctx*, const gp::ClickEvent*);
    static void OnReset(TabGroupsView*, gp::Ctx*, const gp::ClickEvent*);
    static void OnAutoSync(TabGroupsView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

static gp::Entity<TabGroupsView> gTabGroupsView;

static Vec<TabGroup*>* Groups() {
    if (!gSettings->tabGroups) {
        gSettings->tabGroups = new Vec<TabGroup*>();
    }
    return gSettings->tabGroups;
}

static int GroupTabCount(TabGroup* g) {
    return g->tabFiles ? len(*g->tabFiles) : 0;
}

// the dialog in the frame; a window of its own is not the frame's business
bool IsTabGroupsDialogVisible() {
    return FrameDlg() != nullptr;
}

static void TabGroupsOpenToolWindow(MainWindow* win);

// closes the current one
static void CloseCurrentDlg() {
    if (!gTg->visible) {
        return;
    }
    gTg->visible = false;
    MainWindow* win = gTg->win;
    if (gTg->tw) {
        ToolWindowClose(gTg->tw);
        gTg->tw = nullptr;
    } else if (win && win->gpuiWin && gTg->editName) {
        InputBlurWhereFocused(gTg->editName, win->gpuiWin);
    }
    delete gTg->editName;
    gTg->editName = nullptr;
    AppShellInvalidate(win);
}

// the frame's
void CloseTabGroupsDialog() {
    if (TabGroupsDlg* d = FrameDlg()) {
        gTg = d;
        CloseCurrentDlg();
    }
}

void ShowTabGroupsDialog(MainWindow* win, TabGroupDialogMode mode) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (TabGroupsDlg* open = WindowDlgOf(win, mode)) {
        // orig: BringWindowToTop() on the one that is open
        gTg = open;
        ToolWindowActivate(gTg->tw);
        return;
    }
    // the frame shows one dialog
    CloseTabGroupsDialog();
    gTg = UnusedDlg();
    gTg->inherited = false;
    gTg->win = win;
    gTg->mode = mode;
    gTg->sel = -1;
    gTg->autoSync = false;
    gTg->pin = false;
    gTg->selected = nullptr;
    gTg->wantFocus = false;
    gTg->scrollY = 0;
    gTg->visible = true;
    DialogsTrackFrameDialog(
        IsTabGroupsDialogVisible,
        [] {
            TabGroupsDlg* d = FrameDlg();
            return d ? d->win : nullptr;
        },
        CloseTabGroupsDialog);
    gTg->editName = new gp::InputState();
    gTg->editName->focus = gp::FocusHandleNew(win->gpuiWin ? win->gpuiWin->app : nullptr);
    if (mode == TabGroupDialogMode::Save) {
        gp::InputSetValue(gTg->editName, ToGpui(fmt("group #%d", len(*Groups()) + 1)));
        gTg->wantFocus = true;
    }
    TabGroupsOpenToolWindow(win);
    AppShellInvalidate(win);
}

// the windows of every main window list the same groups
static void InvalidateTabGroupWindows() {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (d->visible && d->tw) {
            ToolWindowInvalidate(d->tw);
        }
    }
}

static void SaveTabGroup(MainWindow* win) {
    if (!gTg->editName) {
        return;
    }
    TempStr name = str::DupTemp(FromGpui(gp::InputValue(gTg->editName)));
    if (str::IsEmptyOrWhiteSpace(name)) {
        return;
    }

    auto* group = AllocStruct<TabGroup>();
    group->name = str::Dup(name);
    group->autoSync = gTg->autoSync;
    group->isPinned = gTg->pin;
    SetTabGroupFiles(group, win);
    logf("SaveTabGroup: '%s', %d tabs, autoSync %d\n", name, GroupTabCount(group), (int)group->autoSync);
    VecAppend(*Groups(), group);
    LinkTabGroup(win, group);
    CloseCurrentDlg();
    TabGroupsChanged();
}

// orig's TabGroupsWnd::OpenTabGroup: the group opens in this window when it
// has no documents (only the home tab, or nothing), otherwise in a new one
static void OpenTabGroup(MainWindow* win) {
    int sel = gTg->sel;
    Vec<TabGroup*>* groups = Groups();
    if (sel < 0 || sel >= len(*groups)) {
        return;
    }
    TabGroup* group = (*groups)[sel];
    if (!group->tabFiles || len(*group->tabFiles) == 0) {
        return;
    }
    CloseCurrentDlg();
    RestoreTabGroup(win, group);
}

static void DeleteTabGroup() {
    int sel = gTg->sel;
    Vec<TabGroup*>* groups = Groups();
    if (sel < 0 || sel >= len(*groups)) {
        return;
    }
    TabGroup* group = (*groups)[sel];
    VecRemove(*groups, group);
    FreeTabGroup(group);
    TabGroupsChanged();
}

static void SelectGroup(TabGroupsDlg* dlg, int idx) {
    dlg->sel = idx;
    dlg->selected = TabGroupAt(idx);
    if (dlg->editName && dlg->mode == TabGroupDialogMode::Open) {
        gp::InputSetValue(dlg->editName, ToGpui(dlg->selected ? dlg->selected->name : Str{}));
    }
}

void RefreshTabGroupDialogs(bool resetSelection) {
    for (TabGroupsDlg* dlg : gTabGroupsDlgs) {
        if (dlg->visible) {
            SelectGroup(dlg, resetSelection ? -1 : VecFind(*Groups(), dlg->selected));
        }
    }
    InvalidateTabGroupWindows();
}

void TabGroupsView::OnPin(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    if (gTg->mode == TabGroupDialogMode::Save) {
        gTg->pin = !gTg->pin;
    } else if (TabGroup* group = TabGroupAt(gTg->sel)) {
        group->isPinned = !group->isPinned;
        TabGroupsChanged();
    }
    gp::Notify(cx);
}

static void RenameSelectedGroup() {
    if (gTg->editName) {
        RenameTabGroup(TabGroupAt(gTg->sel), FromGpui(gp::InputValue(gTg->editName)));
    }
}

void TabGroupsView::OnRename(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    RenameSelectedGroup();
    gp::Notify(cx);
}

void TabGroupsView::OnMove(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t delta) {
    UseDlgOf(cx);
    MoveTabGroup(gTg->sel, (int)delta);
    gp::Notify(cx);
}

static void CoverPicked(TabGroup* group, Str path) {
    if (len(path)) {
        SetTabGroupCover(group, path);
    }
}

void TabGroupsView::OnCover(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    TabGroup* group = TabGroupAt(gTg->sel);
    if (!group || !CanAccessDisk()) {
        return;
    }
    StrVec files;
    TempStr filter = ImageFileFilterTemp();
    if (TakeTestOpenFileNames(files) && len(files)) {
        CoverPicked(group, files[0]);
    } else if (!AppShellPickFileAsync(gTg->win, Tr("Image files"), filter, MkFunc1(CoverPicked, group))) {
        CoverPicked(group, AppShellPromptForPathTemp(gTg->win, Tr("Image files"), filter));
    }
    gp::Notify(cx);
}

void TabGroupsView::OnReset(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    SetTabGroupCover(TabGroupAt(gTg->sel), {});
    gp::Notify(cx);
}

void TabGroupsView::OnOk(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    MainWindow* win = gTg->win;
    if (gTg->mode == TabGroupDialogMode::Save) {
        SaveTabGroup(win);
    } else {
        OpenTabGroup(win);
    }
    gp::Notify(cx);
}

void TabGroupsView::OnCancel(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    CloseCurrentDlg();
    gp::Notify(cx);
}

void TabGroupsView::OnScroll(TabGroupsView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    UseDlgOf(cx);
    gTg->scrollY = ev->offsetY;
    gp::Notify(cx);
    AppShellInvalidate(gTg->win);
}

void TabGroupsView::OnAutoSync(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    gTg->autoSync = !gTg->autoSync;
    gp::Notify(cx);
    AppShellInvalidate(gTg->win);
}

void TabGroupsView::OnDelete(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    UseDlgOf(cx);
    DeleteTabGroup();
    AppShellInvalidate(gTg->win);
    gp::Notify(cx);
}

void TabGroupsView::OnRowClick(TabGroupsView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    UseDlgOf(cx);
    SelectGroup(gTg, (int)idx);
    if (ev->clickCount >= 2) {
        // orig's double click: restore right away, or copy the name into the
        // edit box when saving
        if (gTg->mode == TabGroupDialogMode::Open) {
            OpenTabGroup(gTg->win);
        } else if (gTg->editName) {
            Vec<TabGroup*>* groups = Groups();
            if (idx < len(*groups)) {
                gp::InputSetValue(gTg->editName, ToGpui((*groups)[(int)idx]->name));
                // orig: EditSelectAll() and EditSetFocus()
                gTg->wantFocus = true;
                AppShellInvalidate(gTg->win);
            }
        }
    }
    gp::Notify(cx);
}

void TabGroupsView::OnInput(TabGroupsView*, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind != gp::InputEventKind::PressEnter) {
        return;
    }
    UseDlgOf(cx);
    if (gTg->mode == TabGroupDialogMode::Save) {
        SaveTabGroup(gTg->win);
    } else {
        RenameSelectedGroup();
    }
    gp::Notify(cx);
}

// --- a window of its own (Windows) ------------------------------------------

// The list takes the space left by the name, actions and footer.
constexpr int kTgWinDx = 460;
constexpr int kTgWinDy = 350;
// the list's height in the frame's card
constexpr float kTgCardListDy = 240;

static Str TabGroupsSaveTitle() {
    return Tr("Save Tab Group");
}

static Str TabGroupsRestoreTitle() {
    return Tr("Restore Tab Group");
}

static void TabGroupsSelect(int sel) {
    int n = len(*Groups());
    if (n == 0) {
        return;
    }
    SelectGroup(gTg, std::clamp(sel, 0, n - 1));
    if (gTg->listViewDy > 0) {
        gTg->scrollY = DialogScrollToRow(gTg->scrollY, gTg->sel, n, kDlgListRowDy, gTg->listViewDy);
    }
    AppShellInvalidate(gTg->win);
}

// the name (Save only), the groups in a list `listDy` high, the footer
static gp::El* TabGroupsColumn(gp::Ctx* cx, float listDy) {
    bool isSave = gTg->mode == TabGroupDialogMode::Save;
    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Bg(ToGpui(ThemeWindowControlBackgroundColor()));
    gTg->editName->onChange = gp::ListenTo(gTabGroupsView, &TabGroupsView::OnInput);
    TabGroup* selected = TabGroupAt(gTg->sel);
    gp::El* pin =
        DlgCheck(cx, StrL("tabgroup-pin"), Tr("Pin to Home"), isSave ? gTg->pin : selected && selected->isPinned,
                 gp::ListenTo(gTabGroupsView, &TabGroupsView::OnPin), DlgCheckKind::Checkbox, !isSave && !selected);
    if (isSave) {
        col->Child(DlgLine(cx, {}, 0, StrL("tabgroup-name"), gTg->editName, DlgField::Plain));
        gp::El* check = DlgAccelEl(cx, gpc::Checkbox::New(cx, GStrL("tabgroup-autosync"))->Checked(gTg->autoSync),
                                   Tr("&Keep the group in sync with this window's tabs"),
                                   gp::ListenTo(gTabGroupsView, &TabGroupsView::OnAutoSync));
        col->Child(gp::Div(cx->a)
                       ->FlexRow()
                       ->ItemsCenter()
                       ->H(kToolDlgRowDy)
                       ->Shrink0()
                       ->PadX(kToolDlgPadDx)
                       ->Child(check->Font(kToolDlgTextFontPx)));
        col->Child(
            gp::Div(cx->a)->FlexRow()->ItemsCenter()->H(kToolDlgRowDy)->Shrink0()->PadX(kToolDlgPadDx)->Child(pin));
        col->Child(DlgHairline(cx));
    }
    gTg->listViewDy = listDy;

    Vec<TabGroup*>* groups = Groups();
    gp::El* list = gp::Div(cx->a)
                       ->Id(GStrL("tabgroup-list"))
                       ->FlexCol()
                       ->W(gp::kFill)
                       ->H(listDy)
                       ->Shrink0()
                       ->ScrollY(gTg->scrollY)
                       ->ScrollFromPath()
                       ->OnScroll(gp::ListenTo(gTabGroupsView, &TabGroupsView::OnScroll));
    for (int i = 0; i < len(*groups); i++) {
        TabGroup* g = (*groups)[i];
        list->Child(DlgListRow(cx, fmt("tabgroup-row-%d", i), g->name, i == gTg->sel,
                               gp::ListenTo(gTabGroupsView, &TabGroupsView::OnRowClick, (intptr_t)i),
                               TabGroupInfoTemp(g)));
    }
    col->Child(DlgListBox(cx, list));

    if (!isSave) {
        gp::El* row = DlgFieldRow(cx);
        row->Child(DlgFieldLabel(cx, Tr("Name:"), 0));
        auto* field = DlgUnderlineInput(cx, GStrL("tabgroup-rename-input"), gTg->editName, kToolDlgTextFontPx,
                                        ThemeEdgeColor(), false, !selected);
        row->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(field));
        row->Child(DlgGhostButton(cx, GStrL("tabgroup-rename"), Tr("Rename"),
                                  gp::ListenTo(gTabGroupsView, &TabGroupsView::OnRename), !selected));
        col->Child(gp::Div(cx->a)->H(kToolDlgLineDy)->Shrink0()->PadX(kToolDlgPadDx)->Child(row));
        row = gp::Div(cx->a)
                  ->FlexRow()
                  ->ItemsCenter()
                  ->H(kToolDlgRowDy)
                  ->Shrink0()
                  ->PadX(kToolDlgPadDx)
                  ->Gap(kToolDlgGapDx);
        row->Child(pin);
        row->Child(DlgGhostButton(cx, GStrL("tabgroup-up"), Tr("Move Up"),
                                  gp::ListenTo(gTabGroupsView, &TabGroupsView::OnMove, (intptr_t)-1),
                                  !selected || gTg->sel == 0));
        row->Child(DlgGhostButton(cx, GStrL("tabgroup-down"), Tr("Move Down"),
                                  gp::ListenTo(gTabGroupsView, &TabGroupsView::OnMove, (intptr_t)1),
                                  !selected || !TabGroupAt(gTg->sel + 1)));
        col->Child(row);
        row = gp::Div(cx->a)
                  ->FlexRow()
                  ->ItemsCenter()
                  ->H(kToolDlgRowDy)
                  ->Shrink0()
                  ->PadX(kToolDlgPadDx)
                  ->Gap(kToolDlgGapDx);
        row->Child(DlgGhostButton(cx, GStrL("tabgroup-cover"), Tr("Choose Cover..."),
                                  gp::ListenTo(gTabGroupsView, &TabGroupsView::OnCover),
                                  !selected || !CanAccessDisk()));
        row->Child(DlgGhostButton(cx, GStrL("tabgroup-reset"), Tr("Reset Cover"),
                                  gp::ListenTo(gTabGroupsView, &TabGroupsView::OnReset),
                                  !selected || !len(selected->coverImage)));
        col->Child(row);
    }

    gp::El* del = DlgGhostButton(cx, GStrL("tabgroup-delete"), Tr("Delete"),
                                 gp::ListenTo(gTabGroupsView, &TabGroupsView::OnDelete), gTg->sel < 0);
    col->Child(DlgFooter(cx, isSave ? Tr("Save") : Tr("Restore"), gp::ListenTo(gTabGroupsView, &TabGroupsView::OnOk),
                         gp::ListenTo(gTabGroupsView, &TabGroupsView::OnCancel), del));

    // ng: stays armed until the field really is the window's focused input -
    // the popup the command came from can take the focus back on a later frame
    if (gTg->wantFocus && gTg->editName) {
        gp::InputFocus(gTg->editName, cx->app, cx->win);
        gp::InputSelectAll(gTg->editName, cx->app, cx->win);
        gTg->wantFocus = cx->win->input != gTg->editName;
    }
    return col;
}

static gp::El* TabGroupsToolBuild(MainWindow*, gp::Ctx* cx) {
    UseDlgOf(cx);
    if (!gTg->visible || !gTg->tw || ToolWindowGpui(gTg->tw) != cx->win) {
        return nullptr;
    }
    if (!gTabGroupsView.IsValid()) {
        gTabGroupsView = gp::EntityNewState<TabGroupsView>(cx->app);
    }
    // Both dialogs have a name field and two rows of actions.
    float fixedDy = 2 * kToolDlgFilesPadDy + 2 * kToolDlgFootPadDy + kDlgBtnDy;
    fixedDy += kToolDlgLineDy + 2 * kToolDlgRowDy + 1;
    float listDy = std::max(gp::WindowSize(cx->win).dipH - fixedDy, kDlgListRowDy);
    return gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Flex1()->MinH(0)->Child(TabGroupsColumn(cx, listDy));
}

// orig's closeOnEsc, Enter for the default button, and the list's keys while
// the edit does not have them
static bool TabGroupsToolOnKey(MainWindow*, gp::Ctx* cx, const gp::KeyEvent* ev) {
    UseDlgOf(cx);
    if (!gTg->visible) {
        return false;
    }
    if (ev->vk == VK_ESCAPE) {
        CloseCurrentDlg();
        return true;
    }
    if (ev->ctrl || ev->alt) {
        return false;
    }
    if (ev->vk == VK_RETURN) {
        MainWindow* win = gTg->win;
        if (gTg->mode == TabGroupDialogMode::Save) {
            SaveTabGroup(win);
        } else if (cx->win->input == gTg->editName) {
            RenameSelectedGroup();
        } else {
            OpenTabGroup(win);
        }
        return true;
    }
    bool editFocused = cx->win->input && cx->win->input->focused;
    if (editFocused) {
        return false;
    }
    int n = len(*Groups());
    int page = std::max((int)(gTg->listViewDy / kDlgListRowDy) - 1, 1);
    int sel = gTg->sel;
    switch (ev->vk) {
        case VK_UP:
            TabGroupsSelect(sel < 0 ? 0 : sel - 1);
            return true;
        case VK_DOWN:
            TabGroupsSelect(sel + 1);
            return true;
        case VK_PRIOR:
            TabGroupsSelect(std::max(sel, 0) - page);
            return true;
        case VK_NEXT:
            TabGroupsSelect(std::max(sel, 0) + page);
            return true;
        case VK_HOME:
            TabGroupsSelect(0);
            return true;
        case VK_END:
            TabGroupsSelect(n - 1);
            return true;
    }
    return false;
}

// the close box, or the main window going with no other left
static void TabGroupsToolOnClosed(MainWindow*) {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (!d->tw || ToolWindowIsLive(d->tw)) {
            continue;
        }
        d->tw = nullptr;
        if (!IsMainWindowValid(d->win)) {
            d->win = nullptr;
        }
        gTg = d;
        CloseCurrentDlg();
    }
}

// orig's window has no owner and stays when its main window closes (holding
// that window). Here it belongs to the main window that is left: Save saves
// that window's tabs
static void TabGroupsToolOnOwnerClosed(MainWindow* newOwner) {
    for (TabGroupsDlg* d : gTabGroupsDlgs) {
        if (d->visible && d->tw && d->win != newOwner && ToolWindowOwner(d->tw) == newOwner) {
            d->win = newOwner;
            d->inherited = true;
        }
    }
}

static void TabGroupsOpenToolWindow(MainWindow* win) {
    if (gTg->tw || !ToolWindowsAvailable()) {
        return;
    }
    // orig: WS_OVERLAPPEDWINDOW, no owner, 400 x 350, centered on the frame
    ToolWindowDesc desc;
    bool isSave = gTg->mode == TabGroupDialogMode::Save;
    desc.name = isSave ? "tabgroupsave" : "tabgrouprestore";
    desc.title = isSave ? TabGroupsSaveTitle : TabGroupsRestoreTitle;
    desc.onOwnerClosed = TabGroupsToolOnOwnerClosed;
    desc.frame = ToolWinFrame::Overlapped;
    desc.resize = ToolWinResize::Resizable;
    desc.owner = ToolWinOwner::TopLevel;
    desc.build = TabGroupsToolBuild;
    desc.onKey = TabGroupsToolOnKey;
    desc.onClosed = TabGroupsToolOnClosed;
    int dpi = std::max(AppShellWindowDpi(win), 96);
    Size outer{MulDiv(kTgWinDx, dpi, 96), MulDiv(isSave ? kTgWinDy : 450, dpi, 96)};
    gTg->listViewDy = 0;
    gTg->tw = ToolWindowOpen(desc, win, ToolWindowCenteredOuter(win, outer));
}

gp::El* TabGroupsDialogBuild(MainWindow* win, gp::Ctx* cx) {
    TabGroupsDlg* frameDlg = FrameDlg();
    if (!frameDlg || frameDlg->win != win) {
        return nullptr;
    }
    gTg = frameDlg;
    if (!gTabGroupsView.IsValid()) {
        gTabGroupsView = gp::EntityNewState<TabGroupsView>(cx->app);
    }
    bool isSave = gTg->mode == TabGroupDialogMode::Save;
    DlgSetDefault(cx, gp::ListenTo(gTabGroupsView, &TabGroupsView::OnOk));
    return DlgFrameCard(cx, TabGroupsColumn(cx, kTgCardListDy), isSave ? Tr("Save Tab Group") : Tr("Restore Tab Group"),
                        kTgWinDx, gp::ListenTo(gTabGroupsView, &TabGroupsView::OnCancel));
}
