/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/Win.h"
#include "base/UITask.h"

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
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "SumatraPDF.h"
#include "RenderCache.h"
#include "DocumentProperties.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "FindBar.h"
#include "PagePosition.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "SelectionToolbar.h"
#include "Menu.h"
#include "TableOfContents.h"
#include "FileHistory.h"
#include "Theme.h"
#include "Translations.h"
#include "HomePage.h"
#include "AppTools.h"
#include "Tabs.h"
#include "SumatraDialogs.h"
#include "MenuDefs.h"
#include "TabsCommon.h"
#include "StripGroups.h"
#include "AnnotPlacement.h"
#include "AnnotFilterToolbar.h"
#include "ContentEditCommon.h"

void UpdateTabPageText(WindowTab* tab) {
    if (!tab || !tab->win || !tab->win->tabsCtrl) {
        return;
    }
    int idx = tab->win->GetTabIdx(tab);
    tab->win->tabsCtrl->SetPageText(idx, TabPageSuffixTemp(tab));
}

static void UpdateTabTitle(WindowTab* tab) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    int idx = win->GetTabIdx(tab);
    Str title = tab->GetTabTitle();
    bool dirty = false;
    if (tab->AsFixed()) {
        dirty = EngineHasUnsavedAnnotations(tab->AsFixed()->GetEngine());
    }
    TempStr tooltip = MakeTabTooltipTemp(tab, dirty);
    // a "+" Home tab a document was opened in is sized like the other documents
    TabInfo* ti = win->tabsCtrl->GetTab(idx);
    if (ti) {
        ti->fitToLabel = tab->IsAboutTab();
    }
    win->tabsCtrl->SetTextAndTooltip(idx, title, tooltip);
    UpdateTabPageText(tab);
}

// the Home tab is labeled in the UI language
void TabsLanguageChanged(MainWindow* win) {
    if (!win->tabsCtrl) {
        return;
    }
    for (WindowTab* tab : win->Tabs()) {
        if (tab->IsAboutTab()) {
            UpdateTabTitle(tab);
        }
    }
}

int GetTabbarHeight(HWND hwnd, float factor) {
    DpiSetFromHwnd(hwnd);
    PlatformFont* font = GetAppFont();
    int tabDy = DpiScale(kTabBarDy);
    int fontDyWithPadding = PlatformFontLineHeight(font) + DpiScale(2);
    tabDy = std::max(fontDyWithPadding, tabDy);
    return (int)((float)tabDy * factor);
}

static void ShowTabBar(MainWindow* win, bool show) {
    if (show == win->tabsVisible) {
        return;
    }
    win->tabsVisible = show;
    if (win->tabsCtrl) {
        win->tabsCtrl->SetIsVisible(show);
    }
    ScheduleUiUpdate(win);
}

// also shows/hides the tabbar when necessary
void UpdateTabWidth(MainWindow* win) {
    int nTabs = win->TabCount();
    // Hide a lone Home tab. Keeping its tab bar open after the last document
    // closed fought RelayoutCaption and caused a continuous repaint storm
    // (issue #5861). Favorites is a closable tab, so it must remain visible
    // even when it is the only tab left.
    bool onlyHomeTab = nTabs == 1 && win->GetTab(0)->IsAboutTab();
    bool showSingleTab = SettingsUseTabs() || !gSettings->showCaption;
    bool showTabs = !onlyHomeTab && !win->isQuickLook && ((nTabs > 1) || (showSingleTab && (nTabs > 0)));
    // TabWidth is stored in logical (96-DPI) units, same as other layout
    // settings; convert to physical pixels so HiDPI monitors honor the value
    // (issue #3850). Height already uses DpiScale via GetTabbarHeight.
    if (win->tabsCtrl) {
        win->tabsCtrl->tabDefaultDx = DpiScale(gSettings->tabWidth);
        win->tabsCtrl->equalWidth = gSettings->tabsEqualWidth;
        win->tabsCtrl->activeIndicator = gSettings->tabActiveIndicator;
        win->tabsCtrl->alwaysShowCloseOnHover = gSettings->tabAlwaysShowCloseOnHover;
    }
    // Lay out only when the bar stays visible. Hiding it right after
    // TabCtrl_SetItemSize invalidated the control leaves a pending WM_PAINT for
    // a window we're about to hide (issue #5861). It's laid out when shown again.
    if (!showTabs) {
        ShowTabBar(win, false);
        return;
    }
    ShowTabBar(win, true);
    if (win->tabsCtrl) {
        win->tabsCtrl->LayoutTabs();
    }
}

// posted: the click comes from the button that adding a tab rebuilds
static void OnTabsPlusClick(MainWindow* win) {
    HwndPostCommand(win->hwndFrame, CmdNewTab);
}

void RemoveTab(WindowTab* tab) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    if (!win || !win->tabsCtrl) {
        return;
    }
    int idx = win->GetTabIdx(tab);
    if (idx < 0) {
        // nested close already took this tab out of the strip (DDE CloseAllTabs)
        return;
    }
    if (tab->multiSelected) {
        TabsClearSelection(win);
    }
    if (IsCurrentTab(win, tab)) {
        CloseConfigureView(win);
    }
    UpdateTabFileDisplayStateForTab(tab);
    VecRemove(*win->tabSelectionHistory, tab);
    // ask before removing: afterwards CurrentTab() follows the strip's new
    // selection unless currentTabTemp happens to be set
    bool closedCurrentTab = IsCurrentTab(win, tab);
    if (closedCurrentTab) {
        // while win->ctrl still matches this tab: once it is nulled below, the
        // toolbar update these do sees the next selected tab loaded but no
        // win->ctrl (a tab dragged to another window gets here without CloseTab)
        CancelAnnotationPlacement(win);
        ExitContentEdit(win);
    }
    WindowTab* tab2 = win->tabsCtrl->RemoveTab<WindowTab*>(idx);
    ReportIf(tab != tab2);
    if (closedCurrentTab) {
        win->ctrl = nullptr;
        win->currentTabTemp = nullptr;
    }
    // Hide the bar before selecting Home so we don't flash Home's close button
    // when the last document closes (formerly a special case; now UpdateTabWidth
    // itself treats Home-only as "no tabs").
    UpdateTabWidth(win);
    // the tab's strip group may have no tabs left
    StripGroupsFix(win);

    int nTabs = win->TabCount();
    if (nTabs < 1) {
        return;
    }
    if (!closedCurrentTab) {
        return;
    }
    // if the removed tab was the current one, select another
    // select tab to the right or to the left if nothing to the right
    int newIdx = std::min(idx, nTabs - 1);
    // not one hidden in a collapsed strip group
    int visibleIdx = StripGroupNextVisible(win, newIdx);
    if (visibleIdx >= 0) {
        newIdx = visibleIdx;
    }
    win->tabsCtrl->SetSelected(newIdx);
    tab = win->CurrentTab();
    // seen in crash report that tab was WindowTab::Type::None
    // TODO: don't know how it could have happened
    if (tab && tab->type != WindowTab::Type::None) {
        LoadModelIntoTab(tab);
    }
}

MainWindow* MigrateOneTab(WindowTab* tab, MainWindow* newWin, Point releasePt) {
    MainWindow* oldWin = tab->win;

    if (IsCurrentTab(oldWin, tab)) {
        FinishAnnotFilterEdit(oldWin);
    }
    // Migration re-opens the document in the new window. Unsaved annotations
    // live only in the open engine, so hand that engine over instead of reading
    // the file again (#6711, #4740). The old tab must be gone first: its
    // controller cancels the engine's background work and callbacks when it is
    // deleted, which must not hit the new tab's.
    EngineBase* engine = tab->GetEngine();
    if (EngineHasUnsavedAnnotations(engine)) {
        engine->AddRef();
    } else {
        engine = nullptr;
    }
    // not temp: creating a window reuses the temp arena
    Str path = str::Dup(tab->filePath);
    Str displayName = str::Dup(tab->displayName);
    Str tabName = str::Dup(tab->tabName);
    defer {
        str::Free(path);
        str::Free(displayName);
    };

    MigratingTabFind find(tab, engine);
    RemoveTab(tab);
    if (engine) {
        // with no render in flight ~WindowTab deletes the controller right away
        // rather than later, when the new tab already uses the engine
        if (DisplayModel* dm = tab->AsFixed()) {
            gRenderCache->CancelRenderingBlocking(dm);
        }
        // the new tab takes the file: don't let ~WindowTab delete an open-cache copy
        str::FreePtr(&tab->filePath);
        delete tab;
        tab = nullptr;
    }

    if (!newWin) {
        if (IsZoomed(oldWin->hwndFrame)) {
            // dragging a tab out of a maximized window: like Chrome, create a
            // normal (non-maximized) window with the size the source window
            // would have when restored, positioned at the cursor so it lands
            // on the new window's tab strip
            WINDOWPLACEMENT wp{};
            wp.length = sizeof(wp);
            GetWindowPlacement(oldWin->hwndFrame, &wp);
            int dx = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
            int dy = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
            int x = releasePt.x - DpiScale(100);
            int y = releasePt.y - (GetTabbarHeight(oldWin->hwndFrame) / 2);
            Rect rect = ShiftRectToWorkArea(Rect(x, y, dx, dy), oldWin->hwndFrame, true);
            newWin = CreateAndShowMainWindow(nullptr, false);
            if (!newWin) {
                // re-open it where it was rather than lose it
                newWin = oldWin;
            }
            if (newWin != oldWin) {
                HwndMoveWindow(newWin->hwndFrame, &rect);
                ShowMainWindow(newWin, WIN_STATE_NORMAL);
            }
        } else {
            newWin = CreateAndShowMainWindow(nullptr);
        }
        if (!newWin) {
            newWin = oldWin;
        }
    }

    // TODO: we should be able to just slide the existing tab
    // into the new window, preserving its controller and
    // the entire state, but this crashes/renders badly etc.
    // More work needed. The code that should work but doesn't:
    // tab->win = newWin;
    // newWin->currentTabTemp = AddTabToWindow(newWin, tab);
    // newWin->ctrl = tab->ctrl;
    // UpdateUiForCurrentTab(newWin);
    // newWin->showSelection = tab->selectionOnPage != nullptr;
    // HwndSetFocus(newWin->hwndFrame);
    // newWin->RedrawAll(true);
    // TabsOnChangedDoc(newWin);
    // AddTabToWindow selects the incoming tab. Save the destination's Find
    // controls while they still belong to the outgoing tab (#6801).
    SaveCurrentWindowTab(newWin);
    WindowTab* newTab = new WindowTab(newWin);
    newTab->SetFilePath(path);
    newTab->SetDisplayName(displayName);
    newTab->tabName = tabName;
    find.AttachTo(newTab);
    newWin->currentTabTemp = AddTabToWindow(newWin, newTab);
    newWin->ctrl = nullptr;
    LoadArgs args(path, newWin);
    args.SetDisplayName(displayName);
    args.forceReuse = true;
    args.noSavePrefs = true;
    // LoadDocument takes over the reference
    args.engine = engine;
    LoadDocument(&args);
    if (tab) {
        // newTab owns the file now: don't let ~WindowTab delete an open-cache copy
        str::FreePtr(&tab->filePath);
        delete tab;
    }

    CloseWindowIfNoDocuments(oldWin);
    return newWin;
}

// Selects the given tab (0-based index)
// tabIndex can come from settings file so must be sanitized
void TabsSelect(MainWindow* win, int tabIndex) {
    auto tabs = win->Tabs();
    int nTabs = len(tabs);
    logf("TabsSelect: tabIndex: %d, nTabs: %d\n", tabIndex, nTabs);
    if (nTabs == 0) {
        logf("TabsSelect: skipping because nTabs = %d\n", nTabs);
        return;
    }
    if (tabIndex < 0 || tabIndex >= nTabs) {
        tabIndex = 0;
        logf("TabsSelect: fixing tabIndex to 0\n");
    }
    TabsCtrl* tabsCtrl = win->tabsCtrl;
    int currIdx = tabsCtrl->GetSelected();
    if (tabIndex == currIdx) {
        return;
    }

    // same work as in onSelectionChanging and onSelectionChanged
    SaveCurrentWindowTab(win);
    int prevIdx = tabsCtrl->SetSelected(tabIndex);
    if (prevIdx < 0) {
        return;
    }
    WindowTab* tab = tabs[tabIndex];
    // page-info tip is restored via MainWindow::pageInfoWanted in LoadModelIntoTab
    LoadModelIntoTab(tab);
}

void CloseAllTabs(MainWindow* win) {
    if (!win) {
        return;
    }
    if (win->isBeingClosed || win->inCloseAllTabs) {
        logf("CloseAllTabs: skip isBeingClosed=%d inCloseAllTabs=%d\n", (int)win->isBeingClosed,
             (int)win->inCloseAllTabs);
        return;
    }
    win->inCloseAllTabs = true;
    defer {
        if (IsMainWindowValid(win)) {
            win->inCloseAllTabs = false;
        }
    };
    // can't close while iterating over the tabs so collect them first
    Vec<WindowTab*> toClose;
    CollectClosableTabs(win, toClose);
    CloseCollectedTabs(win, toClose);
}

// a submenu of `items` right after the item with `afterCmdId`; none if empty
static void InsertSubmenuAfter(HMENU menu, int afterCmdId, Str title, const Vec<StripGroupMenuItem>& items) {
    if (len(items) == 0) {
        return;
    }
    int n = GetMenuItemCount(menu);
    int pos = 0;
    while (pos < n && (int)GetMenuItemID(menu, pos) != afterCmdId) {
        pos++;
    }
    if (pos == n) {
        return;
    }
    HMENU sub = CreatePopupMenu();
    for (const StripGroupMenuItem& it : items) {
        UINT flags = MF_STRING | (it.checked ? MF_CHECKED : 0);
        AppendMenuW(sub, flags, it.cmdId, ToWStrTemp(it.title).s);
    }
    InsertMenuW(menu, pos + 1, MF_BYPOSITION | MF_POPUP, (UINT_PTR)sub, ToWStrTemp(title).s);
}

// right-click on a strip group's chip: the commands act on its first tab
static void StripGroupContextMenu(MainWindow* win, int groupId, VirtMouseEvent* ev) {
    StripGroup* g = StripGroupFind(win, groupId);
    WindowTab* tab = StripGroupFirstTab(win, groupId);
    if (!g || !tab) {
        return;
    }
    BuildMenuCtx* ctx = NewBuildMenuCtx(tab, Point{0, 0});
    ctx->tab = tab;
    ctx->isDocLoaded = true;
    StripGroupSetFlags(*ctx);
    HMENU popup = BuildMenuFromDef(menuDefStripGroup, CreatePopupMenu(), ctx);
    DeleteBuildMenuCtx(ctx);
    if (g->collapsed) {
        MenuSetText(popup, CmdStripGroupToggle, Tr("Expand Group"));
    }
    Vec<StripGroupMenuItem> items;
    StripGroupColorItems(win, tab, items);
    InsertSubmenuAfter(popup, CmdStripGroupToggle, Tr("Group Color"), items);

    ev->didHandle = true;
    Point pt = HwndClientToScreen(win->tabsCtrl->hwnd, ev->ptWindow);
    int cmdId = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, win->hwndFrame, nullptr);
    DestroyMenu(popup);
    if (!IsMainWindowValidAndNotClosing(win) || win->GetTabIdx(tab) < 0) {
        return;
    }
    StripGroupCmd(win, tab, cmdId);
}

// TODO: add "Move to another window" sub-menu
static void TabsContextMenu(TabsCtrl* tabsCtrl, VirtMouseEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(tabsCtrl->hwnd);
    if (!win) {
        return;
    }
    TabsCtrl::MouseState tabState = tabsCtrl->TabStateFromMousePosition(ev->ptWindow);
    if (tabState.headerGroupId != 0) {
        StripGroupContextMenu(win, tabState.headerGroupId, ev);
        return;
    }
    int tabIdx = tabState.tabIdx;
    if (tabIdx < 0) {
        return;
    }

    WindowTab* tabUnderMouse = win->Tabs()[tabIdx];
    if (tabUnderMouse->IsAboutTab()) {
        return;
    }
    Point pt = HwndClientToScreen(tabsCtrl->hwnd, ev->ptWindow);

    Vec<WindowTab*> toCloseOther;
    Vec<WindowTab*> toCloseRight;
    Vec<WindowTab*> toCloseLeft;
    CollectTabsToClose(win, tabUnderMouse, toCloseOther, toCloseRight, toCloseLeft);

    DisplayModel* dmTab = tabUnderMouse->AsFixed();
    EngineBase* tabEngine = dmTab ? dmTab->GetEngine() : nullptr;

    // Build the command context for the tab under the mouse, which may differ
    // from the current tab that NewAppCommandCtx() keys off. Without a context
    // command availability is evaluated against an empty (no-document) state,
    // which removes almost every item (leaving only "Restore Tab Group").
    BuildMenuCtx* ctx = NewBuildMenuCtx(tabUnderMouse, Point{0, 0});
    ctx->tab = tabUnderMouse;
    ctx->isDocLoaded = true; // tabUnderMouse is a real (non-about) document tab
    ctx->filePath = tabUnderMouse->filePath;
    ctx->supportsAnnots = EngineSupportsAnnotations(tabEngine);
    ctx->hasUnsavedAnnotations = EngineHasUnsavedAnnotations(tabEngine);
    ctx->canCloseOtherTabs = len(toCloseOther) > 0;
    ctx->canCloseTabsToRight = len(toCloseRight) > 0;
    ctx->canCloseTabsToLeft = len(toCloseLeft) > 0;
    StripGroupSetFlags(*ctx);

    HMENU popup = BuildMenuFromDef(menuDefContextTab, CreatePopupMenu(), ctx);
    MenuSetChecked(popup, CmdToggleVerticalTabs, UseVerticalTabs());
    if (ctx->tabCanGroup) {
        Vec<StripGroupMenuItem> items;
        StripGroupAddToItems(win, tabUnderMouse, items);
        InsertSubmenuAfter(popup, CmdStripGroupNew, Tr("Add Tab to Group"), items);
    }
    DeleteBuildMenuCtx(ctx);

    if (!tabUnderMouse->ctrl) {
        MenuSetEnabled(popup, CmdSetTabColor, false);
    }
    // Read Mode and Favorites tabs show no file
    if (len(tabUnderMouse->filePath) == 0) {
        MenuSetEnabled(popup, CmdDuplicateInNewWindow, false);
        MenuSetEnabled(popup, CmdDuplicateInNewTab, false);
    }
    // the save/discard items only make sense when the document has unsaved
    // changes (e.g. filled form fields, added annotations); otherwise remove
    // them, then clean up the separator they leave behind
    if (!EngineHasUnsavedAnnotations(tabEngine)) {
        DeleteMenu(popup, CmdSaveAnnotations, MF_BYCOMMAND);
        DeleteMenu(popup, CmdSaveAnnotationsNewFile, MF_BYCOMMAND);
        DeleteMenu(popup, CmdDiscardChanges, MF_BYCOMMAND);
        RemoveBadMenuSeparators(popup);
    }
    // handled: the menu loop can close the window and free tabsCtrl, so the
    // event must not bubble up to it
    ev->didHandle = true;
    uint flags = TPM_RETURNCMD | TPM_RIGHTBUTTON;
    int cmdId = TrackPopupMenu(popup, flags, pt.x, pt.y, 0, win->hwndFrame, nullptr);
    DestroyMenu(popup);
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // the menu loop pumps messages: the tab may have closed or moved meanwhile
    tabIdx = win->GetTabIdx(tabUnderMouse);
    if (tabIdx < 0) {
        return;
    }
    if (StripGroupCmd(win, tabUnderMouse, cmdId)) {
        return;
    }
    switch (cmdId) {
        case CmdClose: {
            CloseTabSelection(tabUnderMouse);
            return;
        }

        case CmdCloseAllTabs: {
            CloseAllTabs(win);
            return;
        }
        case CmdCloseOtherTabs: {
            CloseCollectedTabs(win, toCloseOther);
            return;
        }
        case CmdCloseTabsToTheRight: {
            CloseCollectedTabs(win, toCloseRight);
            return;
        }
        case CmdCloseTabsToTheLeft: {
            CloseCollectedTabs(win, toCloseLeft);
            return;
        }
        case CmdShowInFolder: {
            ShowFileInFolder(win, tabUnderMouse->filePath);
            return;
        }
        case CmdCopyFilePath: {
            CopyFilePath(tabUnderMouse);
            return;
        }
        case CmdDuplicateInNewWindow: {
            DuplicateTabInNewWindow(tabUnderMouse);
            return;
        }
        case CmdDuplicateInNewTab: {
            DuplicateTabInNewTab(tabUnderMouse);
            return;
        }
        case CmdProperties: {
            ShowProperties(win->hwndFrame, tabUnderMouse->ctrl);
            return;
        }
        case CmdRenameTab:
            RenameTab(tabUnderMouse);
            return;
        case CmdSetTabColor: {
            // handled in FrameOnCommand; forward the tab under the mouse encoded
            // in lp (the command palette invokes it on the current tab, lp == 0)
            HwndSendCommand(win->hwndFrame, CmdSetTabColor, (LPARAM)tabUnderMouse);
            return;
        }
        case CmdSaveAnnotations: {
            SaveAnnotationsToExistingFile(tabUnderMouse);
            return;
        }
        case CmdSaveAnnotationsNewFile: {
            SaveAnnotationsToMaybeNewPdfFile(tabUnderMouse);
            return;
        }
        case CmdDiscardChanges: {
            // revert to the on-disk version, discarding unsaved changes
            TabsSelect(win, tabIdx);
            ReloadDocument(win, false);
            return;
        }
    }
    // everything we forward to main window
    HwndSendCommand(win->hwndFrame, cmdId);
}

static void MainWindowTabClosed(MainWindow* win, TabsCtrl::ClosedEvent* ev) {
    int closedTabIdx = ev->tabIdx;
    WindowTab* tab = win->GetTab(closedTabIdx);
    CloseTabSelection(tab);
}

static void MainWindowTabSelectionChanging(MainWindow* win, TabsCtrl::SelectionChangingEvent* ev) {
    if (TabsHandlePress(win, ev->tabIdx, ev->ctrl, ev->shift)) {
        ev->preventChanging = true;
        return;
    }
    if (win->tabsCtrl->GetSelected() == ev->tabIdx) {
        return;
    }
    // TODO: Should we allow the switch of the tab if we are in process of printing?
    SaveCurrentWindowTab(win);
    ev->preventChanging = false;
}

static void MainWindowTabSelectionChanged(MainWindow* win, TabsCtrl::SelectionChangedEvent* /*ev*/) {
    int currentIdx = win->tabsCtrl->GetSelected();
    WindowTab* tab = win->Tabs()[currentIdx];
    // page-info tip is restored via MainWindow::pageInfoWanted in LoadModelIntoTab
    LoadModelIntoTab(tab);
}

static void MainWindowTabDragged(MainWindow* win, TabsCtrl::DraggedEvent* ev) {
    StripGroupDropTab(win, ev->tab1, ev->tab2, ev->groupId);
}

struct StripGroupToggle {
    MainWindow* win;
    int groupId;
};

static void RunStripGroupToggle(StripGroupToggle* t) {
    if (IsMainWindowValidAndNotClosing(t->win)) {
        StripGroup* g = StripGroupFind(t->win, t->groupId);
        if (g) {
            StripGroupSetCollapsed(t->win, g->id, !g->collapsed);
        }
    }
    delete t;
}

// posted: toggling rebuilds the strip, deleting the chip being clicked
static void MainWindowGroupClick(MainWindow* win, TabsCtrl::GroupClickEvent* ev) {
    auto* t = new StripGroupToggle{win, ev->groupId};
    uitask::Post(MkFunc0<StripGroupToggle>(RunStripGroupToggle, t), "StripGroupToggle");
}

static void MainWindowTabMigration(MainWindow* win, TabsCtrl::MigrationEvent* ev) {
    WindowTab* tab = win->GetTab(ev->tabIdx);
    MainWindow* releaseWnd = nullptr;
    HWND hwnd = HwndWindowFromPoint(ev->releasePoint);
    if (hwnd != nullptr) {
        releaseWnd = FindMainWindowByHwnd(hwnd);
    }
    if (releaseWnd == win) {
        // don't re-add to the same window
        releaseWnd = nullptr;
    }
    MaybeMigrateTab(tab, releaseWnd, ev->releasePoint);
}

void CreateTabbar(MainWindow* win) {
    if (win->frameDpi > 0) {
        DpiSet(win->frameDpi, win->frameDpi);
    }
    TabsCtrl::CreateArgs args;
    args.parent = win->hwndFrame;
    args.withToolTips = true;
    args.font = GetAppFont();
    // logical TabWidth → physical (see UpdateTabWidth / issue #3850)
    args.tabDefaultDx = DpiScale(gSettings->tabWidth);
    args.equalWidth = gSettings->tabsEqualWidth;
    args.activeIndicator = gSettings->tabActiveIndicator;
    args.alwaysShowCloseOnHover = gSettings->tabAlwaysShowCloseOnHover;
    args.isRtl = false; // LTR hwnd; RTL tab order follows parent frame (see UpdateWindowRtlLayout)

    TabsCtrl* tabsCtrl = new TabsCtrl();
    tabsCtrl->onTabClosed = MkFunc1(MainWindowTabClosed, win);
    tabsCtrl->onPlainTabClick = MkFunc0(TabsClearSelection, win);
    tabsCtrl->onSelectionChanging = MkFunc1(MainWindowTabSelectionChanging, win);
    tabsCtrl->onSelectionChanged = MkFunc1(MainWindowTabSelectionChanged, win);
    tabsCtrl->onContextMenu = MkFunc1(TabsContextMenu, tabsCtrl);
    tabsCtrl->onTabMigration = MkFunc1(MainWindowTabMigration, win);
    tabsCtrl->onTabDragged = MkFunc1(MainWindowTabDragged, win);
    tabsCtrl->onGroupClick = MkFunc1(MainWindowGroupClick, win);
    tabsCtrl->onPlusClick = MkFunc0<MainWindow>(OnTabsPlusClick, win);
    tabsCtrl->Create(args);
    // Match the initial tabsVisible state. A tabless caption still lays out
    // the slot for the window title, so a visible control would cover it.
    tabsCtrl->SetIsVisible(false);
    win->tabsCtrl = tabsCtrl;
    win->tabSelectionHistory = new Vec<WindowTab*>();
}

// verifies that WindowTab state is consistent with MainWindow state
static NO_INLINE void VerifyWindowTab(MainWindow* win, WindowTab* tdata) {
    ReportIf(tdata->ctrl != win->ctrl);
    // Home / Favorites tabs have no document controller. Favorites layout
    // intentionally leaves canvas geometry alone (hidden), so canvasRc is not
    // kept in lockstep with win->canvasRc the way document tabs are.
    if (tdata->IsNonDocumentTab()) {
        return;
    }
    bool expectedTocVisibility = tdata->showToc; // if not in presentation mode
    if (win->InPresentation()) {
        expectedTocVisibility = false; // WindowMode::PresentationBlack, WindowMode::PresentationWhite
        if (win->windowMode == WindowMode::Presentation) {
            expectedTocVisibility = tdata->showTocPresentation;
        }
    }
    // Heading TOC is generated after the document is shown. Until that finishes
    // the sidebar stays hidden (uiState.sidebarTopVisible) but the tab keeps the
    // caller's showToc preference so we can open it when headings arrive.
    bool topVisible = win->uiState.sidebarTopVisible;
    if (topVisible != expectedTocVisibility) {
        bool headingPending = EngineMupdfHeadingTocPending(tdata->GetEngine());
        bool okPendingHide = headingPending && expectedTocVisibility && !topVisible;
        ReportDebugIf(!okPendingHide);
    }
    ReportIf(tdata->canvasRc != win->canvasRc);
}

// Must be called when the active tab is losing selection.
// This happens when a new document is loaded or when another tab is selected.
void SaveCurrentWindowTab(MainWindow* win) {
    if (!win) {
        return;
    }
    if (!win->tabsCtrl) {
        return;
    }
    // A pending focus-loss callback would commit the edit against the next tab.
    FinishAnnotFilterEdit(win);
    SaveTabFind(win);
    CloseConfigureView(win);
    if (DisplayModel* dm = win->AsFixed()) {
        AtomicBoolSet(&dm->backgroundTab, true);
        if (auto* other = SplitOther(win)) {
            AtomicBoolSet(&other->backgroundTab, true);
        }
    }
    HideSelectionToolbar(win);
    ReadingAutoScrollHideBar(win);
    ReadingBarCancelDrag(win);

    int current = win->tabsCtrl->GetSelected();
    if (-1 == current) {
        return;
    }
    if (!IsCurrentTab(win, win->Tabs()[current])) {
        return; // TODO: restore ReportIf() ?
    }

    WindowTab* tab = win->CurrentTab();
    if (win->tocLoaded && tab->ctrl) {
        TocTree* tocTree = tab->ctrl->GetToc();
        UpdateTocExpansionState(tab->tocState, win->tocTreeView, tocTree);
    }
    VerifyWindowTab(win, tab);

    if (tab->ctrl && tab->ctrl->HasChapters()) {
        UpdateTabFileDisplayStateForTab(tab);
    }

    // update the selection history
    VecRemove(*win->tabSelectionHistory, tab);
    VecAppend(*win->tabSelectionHistory, tab);
}

static WindowTab* InsertHomeTab(MainWindow* win, int idx, HomeTabKind kind, bool deferUpdate) {
    WindowTab* homeTab = NewHomeTab(win, kind);
    bool isPinned = kind == HomeTabKind::Pinned;
    TabInfo* newTab = new TabInfo();
    newTab->text = str::Dup(Tr("Home"));
    newTab->tooltip = {};
    newTab->isPinned = isPinned;
    newTab->canClose = true;
    // every Home tab is sized to its label; the extra ones keep room for a ✕ (#6469)
    newTab->fitToLabel = true;
    newTab->userData = (UINT_PTR)homeTab;
    int insertedIdx = win->tabsCtrl->InsertTab(idx, newTab, !deferUpdate);
    ReportIf(insertedIdx != idx);
    return homeTab;
}

// select the Home tab, creating it when NoHomeTab left the window without one
void GoToHomeTab(MainWindow* win) {
    if (!win || !win->tabsCtrl || !SettingsUseTabs()) {
        return;
    }
    WindowTab* homeTab = FindHomeTab(win);
    if (homeTab) {
        TabsSelect(win, win->GetTabIdx(homeTab));
        HomePageFocusSearch(win);
        return;
    }

    // InsertTab selects without TCN_SELCHANGE, so save / load the models here
    SaveCurrentWindowTab(win);
    homeTab = InsertHomeTab(win, 0, HomeTabKind::Pinned, false);
    UpdateTabWidth(win);
    LoadModelIntoTab(homeTab);
    HomePageFocusSearch(win);
}

// the "+" button: another Home tab after the last one. It stays out of the
// session, which only stores documents
void AddExtraHomeTab(MainWindow* win) {
    if (!win || !win->tabsCtrl || !SettingsUseTabs()) {
        return;
    }
    // the first Home tab is pinned, unless NoHomeTab: a file opened from it must
    // not leave a Home tab behind
    if (win->TabCount() == 0 && !gSettings->noHomeTab) {
        GoToHomeTab(win);
        return;
    }
    SaveCurrentWindowTab(win);
    WindowTab* homeTab = InsertHomeTab(win, win->TabCount(), HomeTabKind::Extra, false);
    UpdateTabWidth(win);
    LoadModelIntoTab(homeTab);
    HomePageFocusSearch(win);
}

WindowTab* AddTabToWindow(MainWindow* win, WindowTab* tab, bool deferUpdate) {
    ReportIf(!win);
    if (!win) {
        return nullptr;
    }
    if (!win->tabsCtrl) {
        return nullptr;
    }

    auto* tabs = win->tabsCtrl;
    int idx = win->TabCount();
    bool useTabs = SettingsUseTabs();
    bool noHomeTab = gSettings->noHomeTab;
    bool createHomeTab = useTabs && !noHomeTab && (idx == 0);
    if (createHomeTab) {
        InsertHomeTab(win, 0, HomeTabKind::Pinned, deferUpdate);
        idx++;
    }

    tab->canvasRc = win->canvasRc;
    StripGroupOnTabAdded(win, tab);
    TabInfo* newTab = new TabInfo();
    newTab->text = str::Dup(tab->GetTabTitle());
    newTab->pageText = str::Dup(TabPageSuffixTemp(tab));
    // same full path + size as UpdateTabTitle (was path-only, so size missing until
    // TabsOnChangedDoc for the active tab)
    // a lazy tab (a session's, not loaded yet) leaves its file alone: no size
    bool lazy = !tab->ctrl && tab->tabState;
    newTab->tooltip = str::Dup(lazy ? PathForDisplayTemp(tab->filePath) : MakeTabTooltipTemp(tab, false));
    newTab->userData = (UINT_PTR)tab;
    newTab->tabColor = tab->tabColor;
    newTab->groupId = tab->stripGroupId;
    // a failed load can arrive in a tab created for it (ShowLoadErrorInTab)
    newTab->isError = tab->loadState == WindowTab::LoadState::Error;

    int insertedIdx = tabs->InsertTab(idx, newTab, !deferUpdate);
    ReportIf(insertedIdx == -1);
    if (!deferUpdate) {
        tabs->SetSelected(insertedIdx);
        UpdateTabWidth(win);
    }
    return tab;
}

// The tab control paints from TabInfo::tabColor, so WindowTab::tabColor has to
// be pushed into it whenever it changes. AddTabToWindow() does it at insert
// time, but a document's saved color is only known once it has loaded, well
// after that (issue #5884).
// copy tab->tabColor into the tab control's TabInfo (what it paints from)
void SetTabInfoColor(WindowTab* tab) {
    if (!tab || !tab->win || !tab->win->tabsCtrl) {
        return;
    }
    MainWindow* win = tab->win;
    TabInfo* ti = win->tabsCtrl->GetTab(win->GetTabIdx(tab));
    if (!ti || ti->tabColor == tab->tabColor) {
        return;
    }
    ti->tabColor = tab->tabColor;
    win->tabsCtrl->ScheduleRepaint();
}

// The tab control paints from TabInfo::isError, so it has to be re-synced from
// WindowTab::loadState when a load fails or a reload succeeds
void UpdateTabIsError(WindowTab* tab) {
    if (!tab || !tab->win || !tab->win->tabsCtrl) {
        return;
    }
    MainWindow* win = tab->win;
    TabInfo* ti = win->tabsCtrl->GetTab(win->GetTabIdx(tab));
    bool isError = tab->loadState == WindowTab::LoadState::Error;
    if (!ti || ti->isError == isError) {
        return;
    }
    ti->isError = isError;
    win->tabsCtrl->ScheduleRepaint();
}

// Refresh the tab's title
void TabsOnChangedDoc(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    ReportIf(!tab != !win->TabCount());
    if (!tab) {
        return;
    }

    int tabIdx = win->GetTabIdx(tab);
    int selectedIdx = win->tabsCtrl->GetSelected();
    if (tabIdx != selectedIdx) {
        logf("TabsonChangeDoc: tabIdx (%d) != selectedIdx (%d)\n", tabIdx, selectedIdx);
        ReportDebugIf(tabIdx != selectedIdx);
    }
    VerifyWindowTab(win, tab);
    UpdateTabTitle(tab);
    // a document that took over a lone Home tab added no tab, so nothing has
    // shown the tab bar that UpdateTabWidth() hides for it (#6464)
    if (!win->tabsVisible && !tab->IsAboutTab()) {
        UpdateTabWidth(win);
    }
}

// Called when we're closing an entire window (quitting)
void TabsOnCloseWindow(MainWindow* win) {
    // TODO: I've seen a crash here where it seems like we've deleted the only main window
    // but somehow we still process Esc and we get here. this might not be enough
    if (!win->tabsCtrl) {
        return;
    }
    // Clear these BEFORE destroying tabs. Deleting a Markdown/CHM tab destroys
    // its WebView2, which pumps messages; canvas WndProc then called AsFixed()
    // on win->ctrl after another tab's DisplayModel had already been freed.
    win->ctrl = nullptr;
    win->currentTabTemp = nullptr;
    auto tabs = win->Tabs();
    // drop TabsCtrl userData first so CurrentTab() is null while WindowTab
    // dtors run (they refresh the annotation filter via CurrentTab)
    win->tabsCtrl->RemoveAllTabs();
    DeleteVecMembers(tabs);
    VecReset(*win->tabSelectionHistory);
}

void SetTabsInTitlebar(MainWindow* win, bool inTitleBar) {
    if (inTitleBar == win->tabsInTitlebar) {
        return;
    }
    win->tabsInTitlebar = inTitleBar;
    win->tabsCtrl->inTitleBar = inTitleBar;
    if (inTitleBar) {
        RelayoutCaption(win);
    }
    uint flags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE;
    SetWindowPos(win->hwndFrame, nullptr, 0, 0, 0, 0, flags);
}

void MoveTab(MainWindow* win, int dir) {
    if (win && win->tabsCtrl) {
        StripGroupMoveTab(win, dir);
    }
}

// the strip shows `order`; the selected tab stays selected
void TabsSetOrder(MainWindow* win, const Vec<WindowTab*>& order) {
    TabsCtrl* tabsCtrl = win->tabsCtrl;
    if (!tabsCtrl || len(order) != tabsCtrl->TabCount()) {
        ReportIf(true);
        return;
    }
    TabInfo* selected = tabsCtrl->GetTab(tabsCtrl->GetSelected());
    Vec<TabInfo*> infos;
    for (WindowTab* tab : order) {
        TabInfo* ti = tabsCtrl->GetTab(win->GetTabIdx(tab));
        if (!ti) {
            ReportIf(true);
            return;
        }
        VecAppend(infos, ti);
    }
    tabsCtrl->tabs = infos;
    tabsCtrl->selectedIdx = selected ? VecFind(tabsCtrl->tabs, selected) : -1;
    TabsStripGroupsChanged(win);
}

void TabsSelectionChanged(MainWindow* win) {
    TabsCtrl* ctrl = win->tabsCtrl;
    if (!ctrl) {
        return;
    }
    for (int i = 0; i < ctrl->TabCount(); i++) {
        WindowTab* tab = win->GetTab(i);
        ctrl->GetTab(i)->multiSelected = tab && tab->multiSelected;
    }
    ctrl->ScheduleRepaint();
}

// pushes the window's strip groups into the tab control, which paints them
void TabsStripGroupsChanged(MainWindow* win) {
    TabsCtrl* tabsCtrl = win->tabsCtrl;
    if (!tabsCtrl) {
        return;
    }
    tabsCtrl->ClearGroups();
    for (StripGroup* g : win->stripGroups) {
        auto* gi = new TabGroupInfo();
        gi->id = g->id;
        gi->label = str::Dup(StripGroupLabelTemp(win, g));
        gi->color = g->color;
        gi->collapsed = g->collapsed;
        VecAppend(tabsCtrl->groups, gi);
    }
    int n = tabsCtrl->TabCount();
    for (int i = 0; i < n; i++) {
        WindowTab* tab = win->GetTab(i);
        tabsCtrl->GetTab(i)->groupId = tab ? tab->stripGroupId : 0;
    }
    tabsCtrl->RebuildTabCtrls();
    tabsCtrl->LayoutTabs();
    tabsCtrl->ScheduleRepaint();
}
