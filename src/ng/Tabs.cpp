/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's Tabs.cpp drives a win32 TabsCtrl (gui/win/TabsCtrl.cpp), which
// owns a TabInfo per tab and paints it. Here the gpui strip
// (src/gui/TabsUI.cpp) paints from the WindowTab itself, so the TabInfo mirror
// and the functions that kept it in sync (SetTabInfoColor, UpdateTabIsError,
// SetTextAndTooltip) are gone. Everything else is orig's.

#include "base/Base.h"
#include "base/File.h"
#include "base/Win.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "base/GuessFileType.h"
#include "EngineAll.h"
#include "TextSelection.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "DisplayModel.h"
#include "PagePosition.h"
#include "FileHistory.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "Menu.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ContentEditCommon.h"
#include "ReadingBar.h"
#include "ReadingAutoScroll.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Notifications.h"
#include "Translations.h"
#include "SearchAndDDE.h"
#include "FindBar.h"
#include "SelectionToolbar.h"
#include "TableOfContents.h"
#include "DocumentProperties.h"
#include "SumatraDialogs.h"
#include "gui/AppShell.h"
#include "gui/TabsUI.h"
#include "gui/DocCanvas.h"
#include "AnnotPlacement.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "MeasurementToolbar.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"

#include "SessionState.h"
#include "SessionStateCommon.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "HomePage.h"
#include "Tabs.h"
#include "MenuDefs.h"
#include "TabsCommon.h"
#include "StripGroups.h"

#include "SumatraLog.h"

// ng: orig pushes the text into the TabsCtrl; the gpui strip reads it back on
// every frame, so this only has to ask for a repaint
void UpdateTabPageText(WindowTab* tab) {
    if (tab && tab->win) {
        AppShellInvalidate(tab->win);
    }
}

bool TabIsDirty(WindowTab* tab) {
    if (!tab || !tab->AsFixed()) {
        return false;
    }
    return EngineHasUnsavedAnnotations(tab->AsFixed()->GetEngine());
}

// Hide a lone Home tab. Favorites is a closable tab, so it must remain visible
// even when it is the only tab left. On wasm Home has no toolbar, so the strip
// stays for its menu button.
bool TabsAreVisible(MainWindow* win) {
    if (win->isQuickLook ||
        (!UseVerticalTabs() && win->tabsInTitlebar && !gSettings->showCaption && !win->captionOverlayShown)) {
        return false;
    }
    // orig's showTabsBar: fullscreen and presentation hide the strip
    if (win->IsFullScreenOrPresentation()) {
        return false;
    }
    int nTabs = win->TabCount();
    if (nTabs == 0) {
        return false;
    }
    bool onlyHomeTab = !OS_WASM && nTabs == 1 && win->GetTab(0)->IsAboutTab();
    bool showSingleTab = SettingsUseTabs();
    return !onlyHomeTab && ((nTabs > 1) || (showSingleTab && (nTabs > 0)));
}

// verifies that WindowTab state is consistent with MainWindow state
static NO_INLINE void VerifyWindowTab(MainWindow* win, WindowTab* tdata) {
    ReportIf(tdata->ctrl != win->ctrl);
    // Home / Favorites tabs have no document controller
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
    // the sidebar stays hidden (uiState.tocVisible) but the tab keeps the
    // caller's showToc preference so we can open it when headings arrive.
    if (win->uiState.tocVisible != expectedTocVisibility) {
        bool headingPending = EngineMupdfHeadingTocPending(tdata->GetEngine());
        bool okPendingHide = headingPending && expectedTocVisibility && !win->uiState.tocVisible;
        ReportDebugIf(!okPendingHide);
    }
}

// Must be called when the active tab is losing selection.
// This happens when a new document is loaded or when another tab is selected.
void SaveCurrentWindowTab(MainWindow* win) {
    if (!win) {
        return;
    }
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

    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        return;
    }
    if (win->tocLoaded && tab->ctrl) {
        TocTree* tocTree = tab->currToc;
        UpdateTocExpansionState(tab->tocState, win, tocTree);
    }
    VerifyWindowTab(win, tab);

    if (tab->ctrl && tab->ctrl->HasChapters()) {
        UpdateTabFileDisplayStateForTab(tab);
    }

    // update the selection history
    VecRemove(*win->tabSelectionHistory, tab);
    VecAppend(*win->tabSelectionHistory, tab);
}

// make `tab` the window's current tab: its controller becomes the window's
void LoadModelIntoTab(WindowTab* tab) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    StripGroupOnSelected(win, tab);
    CloseMeasurement(win);
    ExitContentEdit(win);
    CloseConfigureView(win);
    // as orig: the modes hold page positions of the outgoing document; end them
    // while win->ctrl is still that document
    if (win->currentTabTemp && win->currentTabTemp != tab) {
        StopKeyboardLinkFollowing(win);
        StopSelectTextWithKeyboard(win);
        CancelAnnotationPlacement(win);
        // as orig's CloseDocumentInCurrentTab: keep typed contents, and don't
        // let a signature placed in the outgoing document land in this one
        if (IsEditingAnnotContents(win)) {
            EndAnnotContentsEdit(true);
        }
        CloseSignDocumentDialog(win);
        if (win->mouseAction != MouseAction::None || win->annotationBeingDragged || win->annotationBeingResized) {
            CanvasCancelDrag(win);
        }
        // as orig: the outgoing document leaves F11's display mode
        DisplayModel* prevDm = win->AsFixed();
        if (prevDm && win->IsFullScreen()) {
            prevDm->ApplyFullscreenDisplayMode(false);
        }
    }
    win->currentTabTemp = tab;
    win->ctrl = tab->ctrl;
    tab->ResumeReadTranslation();
    // as orig: the incoming document takes the window's presentation / F11 layout
    if (DisplayModel* dm = tab->AsFixed()) {
        AtomicBoolSet(&dm->backgroundTab, false);
        if (dm->InPresentation() != win->InPresentation()) {
            dm->SetInPresentation(win->InPresentation());
        } else if (win->IsFullScreen()) {
            dm->ApplyFullscreenDisplayMode(true);
        }
    }
    // this canvas size was already applied to the previous document
    win->lastViewPortSize = Size{};
    win->showSelection = tab->selectionOnPage != nullptr;
    // the bookmarks tree belongs to the tab we are leaving
    ClearTocBox(win);
    win->currPageNo = tab->ctrl ? tab->ctrl->CurrentPageNo() : 0;
    // StartPendingSearch restores the incoming tab's Find session once loaded.
    InvalidateFindForDocumentChange(win);
    AnnotFilterTabChanged(win);
    FindBarReposition(win);
    // orig's LoadModelIntoTab: presentation mode has a sidebar state of its own
    bool showToc = win->InPresentation() ? tab->showTocPresentation : tab->showToc;
    SetTocVisibility(win, showToc);
    UpdateWindowTitle(win);
    RebuildMenuBar(win);
    ReadingAutoScrollSyncToTab(tab);
    AIChatSyncPanelsToCurrentTab(win);
    OnAIChatTabChanged(win);
    RemoveNotificationsForGroup(win, kNotifZoomOrView);
    // keep / restore the page-info tip after a tab switch (issue #4454)
    ShowPageInfoIfWanted(win);
    // the next paint would size the incoming document. A Find Next before it
    // saw no visible page and started over at the first match
    AppShellSyncCanvasSize(win);
    win->RedrawAll();
    LoadLazyTabIfNeeded(tab);
    LoadPendingTab(tab);
    // its file changed while in the background: AutoReloadTick runs only for
    // the current tab, so arm it now
    if (tab->reloadOnFocus) {
        tab->autoReload.Arm(kAutoReloadDelayInMs);
    }
    StartPendingSearch(win);
    MaybeAutoOpenAnnotList(tab);
}

// Refresh the tab's title
void TabsOnChangedDoc(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        return;
    }
    VerifyWindowTab(win, tab);
    UpdateWindowTitle(win);
    RebuildMenuBar(win);
    win->RedrawAll();
}

WindowTab* AddTabToWindow(MainWindow* win, WindowTab* tab, bool deferUpdate) {
    ReportIf(!win);
    if (!win) {
        return nullptr;
    }
    int idx = win->TabCount();
    bool useTabs = SettingsUseTabs();
    bool noHomeTab = gSettings->noHomeTab;
    bool createHomeTab = useTabs && !noHomeTab && (idx == 0);
    if (createHomeTab) {
        VecAppend(win->tabs, NewHomeTab(win, HomeTabKind::Pinned));
        idx++;
    }

    tab->canvasRc = win->canvasRc;
    StripGroupOnTabAdded(win, tab);
    VecAppend(win->tabs, tab);
    if (!deferUpdate) {
        win->currentTabTemp = tab;
        win->ctrl = tab->ctrl;
        win->showSelection = tab->selectionOnPage != nullptr;
    }
    return tab;
}

// Selects the given tab (0-based index)
// tabIndex can come from settings file so must be sanitized
void TabsSelect(MainWindow* win, int tabIndex) {
    int nTabs = win->TabCount();
    logf("TabsSelect: tabIndex: %d, nTabs: %d\n", tabIndex, nTabs);
    if (nTabs == 0) {
        return;
    }
    if (tabIndex < 0 || tabIndex >= nTabs) {
        tabIndex = 0;
    }
    WindowTab* tab = win->GetTab(tabIndex);
    if (IsCurrentTab(win, tab)) {
        return;
    }
    SaveCurrentWindowTab(win);
    LoadModelIntoTab(tab);
}

// Select the Home tab, creating it when NoHomeTab left the window without one.
void GoToHomeTab(MainWindow* win) {
    if (!win || !SettingsUseTabs()) {
        return;
    }
    WindowTab* homeTab = FindHomeTab(win);
    if (homeTab) {
        TabsSelect(win, win->GetTabIdx(homeTab));
        HomePageFocusSearch(win);
        return;
    }

    SaveCurrentWindowTab(win);
    homeTab = NewHomeTab(win, HomeTabKind::Pinned);
    VecInsertAt(win->tabs, 0, homeTab);
    TabsUIOnTabsChanged(win);
    LoadModelIntoTab(homeTab);
    HomePageFocusSearch(win);
}

#if OS_WASM
// A window has no tabs until its first document; wasm shows Home in the strip
// from the start.
void AddStartupHomeTab(MainWindow* win) {
    if (!SettingsUseTabs() || gSettings->noHomeTab || win->TabCount() > 0) {
        return;
    }
    WindowTab* homeTab = NewHomeTab(win, HomeTabKind::Pinned);
    VecAppend(win->tabs, homeTab);
    TabsUIOnTabsChanged(win);
    LoadModelIntoTab(homeTab);
}
#endif

// the "+" button: another Home tab after the last one. It stays out of the
// session, which only stores documents
void AddExtraHomeTab(MainWindow* win) {
    if (!win || !SettingsUseTabs()) {
        return;
    }
    // the first Home tab is pinned, unless NoHomeTab: a file opened from it must
    // not leave a Home tab behind
    if (win->TabCount() == 0 && !gSettings->noHomeTab) {
        GoToHomeTab(win);
        return;
    }
    SaveCurrentWindowTab(win);
    WindowTab* homeTab = NewHomeTab(win, HomeTabKind::Extra);
    VecAppend(win->tabs, homeTab);
    TabsUIOnTabsChanged(win);
    LoadModelIntoTab(homeTab);
    HomePageFocusSearch(win);
}

void RemoveTab(WindowTab* tab) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    if (!win) {
        return;
    }
    int idx = win->GetTabIdx(tab);
    if (idx < 0) {
        // a nested close already took this tab out of the strip
        return;
    }
    if (tab->multiSelected) {
        TabsClearSelection(win);
    }
    if (IsCurrentTab(win, tab)) {
        CloseConfigureView(win);
    }
    UpdateTabFileDisplayStateForTab(tab);
    RemoveNotificationsForTab(tab);
    VecRemove(*win->tabSelectionHistory, tab);
    bool closedCurrentTab = IsCurrentTab(win, tab);
    VecRemoveAt(win->tabs, idx);
    if (closedCurrentTab) {
        win->ctrl = nullptr;
        win->currentTabTemp = nullptr;
    }
    TabsUIOnTabsChanged(win);
    // the tab's strip group may have no tabs left
    StripGroupsFix(win);

    int nTabs = win->TabCount();
    if (nTabs < 1 || !closedCurrentTab) {
        UpdateWindowTitle(win);
        RebuildMenuBar(win);
        return;
    }
    // select tab to the right or to the left if nothing to the right, not one
    // hidden in a collapsed strip group
    int newIdx = std::min(idx, nTabs - 1);
    int visibleIdx = StripGroupNextVisible(win, newIdx);
    if (visibleIdx >= 0) {
        newIdx = visibleIdx;
    }
    WindowTab* newTab = win->GetTab(newIdx);
    if (newTab && newTab->type != WindowTab::Type::None) {
        LoadModelIntoTab(newTab);
    }
}

MainWindow* MigrateOneTab(WindowTab* tab, MainWindow* newWin, Point releasePt) {
    MainWindow* oldWin = tab->win;
    // wasm has one window: there is nowhere for the tab to go, and it must not
    // be removed below
    if (OS_WASM && !newWin) {
        return nullptr;
    }
    // Migration re-opens the document in the new window. Unsaved annotations
    // live only in the open engine, so hand that engine over instead of reading
    // the file again (#6711, #4740). The old tab is deleted below before the
    // new one is made: its controller cancels the engine's background work and
    // callbacks, which must not hit the new tab's.
    EngineBase* engine = tab->GetEngine();
    if (EngineHasUnsavedAnnotations(engine)) {
        engine->AddRef();
    } else {
        engine = nullptr;
    }
    // not temp: creating the window reuses the temp arena
    Str path = str::Dup(tab->filePath);
    Str displayName = str::Dup(tab->displayName);
    Str tabName = str::Dup(tab->tabName);
    TabState* state = NewTabStateFromTab(tab);
    MigratingTabFind find(tab, engine);
    RemoveTab(tab);
    // the new tab takes the file: don't let ~WindowTab delete an open-cache copy
    str::FreePtr(&tab->filePath);
    delete tab;

    if (!newWin) {
#if OS_WIN
        // dragging a tab out of a maximized window: like Chrome, create a
        // normal (non-maximized) window with the size the source window
        // would have when restored, positioned at the cursor so it lands
        // on the new window's tab strip
        HWND oldHwnd = AppShellNativeHwnd(oldWin);
        Rect normal;
        bool wasZoomed = oldHwnd && IsZoomed(oldHwnd) && AppShellNormalWindowRect(oldWin, &normal);
        Rect rect;
        if (wasZoomed) {
            int dpi = AppShellWindowDpi(oldWin);
            POINT releasePt{};
            GetCursorPos(&releasePt);
            int x = releasePt.x - MulDiv(100, dpi, 96);
            int y = releasePt.y - (MulDiv(TabBarDy(), dpi, 96) / 2);
            rect = ShiftRectToWorkArea(Rect(x, y, normal.dx, normal.dy), oldHwnd, true);
        }
#endif
        newWin = CreateAndShowMainWindow(nullptr);
#if OS_WIN
        if (newWin && wasZoomed) {
            // after the placement CreateAndShowMainWindow posted, which may
            // maximize it (the remembered state is the old window's)
            PlaceMainWindowLater(newWin, rect, false);
        }
#endif
    }
    // the tab is already gone: if no window could be made, reopen the document
    // where it was rather than lose it
    if (!newWin) {
        newWin = oldWin;
    }
    logf("MaybeMigrateTab: '%s' -> window 0x%p\n", path, newWin);
    // orig re-opens the document in the new window rather than sliding the
    // WindowTab across; the same comment applies here
    WindowTab* previous = HomeTabToReuse(newWin) ? nullptr : newWin->CurrentTab();
    if (engine) {
        LoadDocumentWithEngine(newWin, path, engine, LoadPrefs::Save, LoadReuse::NewTab);
    } else {
        LoadDocument(newWin, path);
    }
    WindowTab* newTab = newWin->CurrentTab();
    // A password prompt can leave the destination's original tab current.
    if (newTab == previous || (newTab && newTab->IsNonDocumentTab())) {
        newTab = nullptr;
    }
    if (newTab && (displayName || tabName)) {
        str::ReplaceWithCopy(&newTab->tabName, tabName);
        newTab->SetDisplayName(displayName);
        UpdateWindowTitle(newWin);
    }
    if (state) {
        SetTabState(newTab, state);
        DeleteTabState(state);
    }
    if (newTab) {
        // LoadDocument creates the tab and has already run StartPendingSearch.
        find.AttachTo(newTab);
        StartPendingSearch(newWin);
    }
    str::Free(path);
    str::Free(displayName);
    str::Free(tabName);
    CloseWindowIfNoDocuments(oldWin);
    return newWin;
}

void CloseAllTabs(MainWindow* win) {
    if (!win || win->isBeingClosed) {
        return;
    }
    // can't close while iterating over the tabs so collect them first
    Vec<WindowTab*> toClose;
    CollectClosableTabs(win, toClose);
    CloseCollectedTabs(win, toClose);
}

// Called when we're closing an entire window (quitting)
void TabsOnCloseWindow(MainWindow* win) {
    // Clear these BEFORE destroying tabs: deleting a tab frees its
    // DisplayModel, and anything that still asks the window for its controller
    // in between would read a freed one
    win->ctrl = nullptr;
    win->currentTabTemp = nullptr;
    Vec<WindowTab*> tabs = win->tabs;
    VecReset(win->tabs);
    DeleteVecMembers(tabs);
    VecReset(*win->tabSelectionHistory);
}

void MoveTab(MainWindow* win, int dir) {
    if (win) {
        StripGroupMoveTab(win, dir);
    }
}

// the strip shows `order`
void TabsSetOrder(MainWindow* win, const Vec<WindowTab*>& order) {
    if (len(order) != win->TabCount()) {
        ReportIf(true);
        return;
    }
    win->tabs = order;
    TabsStripGroupsChanged(win);
}

void TabsSelectionChanged(MainWindow* win) {
    win->RedrawAll();
}

void TabsStripGroupsChanged(MainWindow* win) {
    TabsUIOnTabsChanged(win);
    win->RedrawAll();
}

// --- the tab context menu ---------------------------------------------------

// a submenu of `items` right after the item with `afterCmdId`; none if empty
static void InsertSubmenuAfter(MenuModel* menu, int afterCmdId, Str title, const Vec<StripGroupMenuItem>& items) {
    if (!menu || len(items) == 0) {
        return;
    }
    int n = len(menu->items);
    int pos = 0;
    while (pos < n && menu->items[pos].cmdId != afterCmdId) {
        pos++;
    }
    if (pos == n) {
        return;
    }
    auto* sub = new MenuModel();
    for (const StripGroupMenuItem& it : items) {
        MenuAppendString(sub, it.title, it.cmdId);
        MenuSetChecked(sub, it.cmdId, it.checked);
    }
    MenuItemModel row;
    row.title = str::Dup(title);
    row.titleOwned = true;
    row.submenu = sub;
    VecInsertAt(menu->items, pos + 1, row);
}

// right-click on a strip group's chip; its commands act on the group's first tab
MenuModel* BuildStripGroupMenu(MainWindow* win, int groupId) {
    StripGroup* g = StripGroupFind(win, groupId);
    WindowTab* tab = StripGroupFirstTab(win, groupId);
    if (!g || !tab) {
        return nullptr;
    }
    BuildMenuCtx* ctx = NewBuildMenuCtx(tab, Point{0, 0});
    ctx->tab = tab;
    ctx->isDocLoaded = true;
    StripGroupSetFlags(*ctx);
    MenuModel* menu = BuildMenuFromDef(menuDefStripGroup, ctx);
    DeleteBuildMenuCtx(ctx);
    if (g->collapsed) {
        MenuSetText(menu, CmdStripGroupToggle, Tr("Expand Group"));
    }
    Vec<StripGroupMenuItem> items;
    StripGroupColorItems(win, tab, items);
    InsertSubmenuAfter(menu, CmdStripGroupToggle, Tr("Group Color"), items);
    return menu;
}

MenuModel* BuildTabContextMenu(MainWindow* win, WindowTab* tabUnderMouse) {
    if (!win || !tabUnderMouse || tabUnderMouse->IsAboutTab()) {
        return nullptr;
    }
    Vec<WindowTab*> toCloseOther;
    Vec<WindowTab*> toCloseRight;
    Vec<WindowTab*> toCloseLeft;
    CollectTabsToClose(win, tabUnderMouse, toCloseOther, toCloseRight, toCloseLeft);

    DisplayModel* dmTab = tabUnderMouse->AsFixed();
    EngineBase* tabEngine = dmTab ? dmTab->GetEngine() : nullptr;

    // Build the command context for the tab under the mouse, which may differ
    // from the current tab that NewAppCommandCtx() keys off. Without a context
    // command availability is evaluated against an empty (no-document) state,
    // which removes almost every item.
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

    MenuModel* menu = BuildMenuFromDef(menuDefContextTab, ctx);
    MenuSetChecked(menu, CmdToggleVerticalTabs, UseVerticalTabs());
    if (ctx->tabCanGroup) {
        Vec<StripGroupMenuItem> items;
        StripGroupAddToItems(win, tabUnderMouse, items);
        InsertSubmenuAfter(menu, CmdStripGroupNew, Tr("Add Tab to Group"), items);
    }
    DeleteBuildMenuCtx(ctx);

    if (!tabUnderMouse->ctrl) {
        MenuSetEnabled(menu, CmdSetTabColor, false);
    }

    // the save/discard items only make sense when the document has unsaved
    // changes; otherwise remove them, then clean up the separator they leave
    if (!EngineHasUnsavedAnnotations(tabEngine)) {
        MenuRemove(menu, CmdSaveAnnotations);
        MenuRemove(menu, CmdSaveAnnotationsNewFile);
        MenuRemove(menu, CmdDiscardChanges);
        RemoveBadMenuSeparators(menu);
    }
    return menu;
}

void TabContextMenuCommand(MainWindow* win, WindowTab* tabUnderMouse, int cmdId) {
    if (!win || !tabUnderMouse || win->GetTabIdx(tabUnderMouse) < 0) {
        return;
    }
    Vec<WindowTab*> toCloseOther;
    Vec<WindowTab*> toCloseRight;
    Vec<WindowTab*> toCloseLeft;
    CollectTabsToClose(win, tabUnderMouse, toCloseOther, toCloseRight, toCloseLeft);

    if (StripGroupCmd(win, tabUnderMouse, cmdId)) {
        return;
    }
    switch (cmdId) {
        case CmdClose:
            CloseTabSelection(tabUnderMouse);
            return;
        case CmdCloseAllTabs:
            CloseAllTabs(win);
            return;
        case CmdCloseOtherTabs:
            CloseCollectedTabs(win, toCloseOther);
            return;
        case CmdCloseTabsToTheRight:
            CloseCollectedTabs(win, toCloseRight);
            return;
        case CmdCloseTabsToTheLeft:
            CloseCollectedTabs(win, toCloseLeft);
            return;
        case CmdShowInFolder:
            ShowFileInFolder(win, tabUnderMouse->filePath);
            return;
        case CmdCopyFilePath:
            CopyFilePath(tabUnderMouse);
            return;
        case CmdProperties:
            ShowProperties(win, tabUnderMouse->ctrl);
            return;
        case CmdDuplicateInNewWindow:
            DuplicateTabInNewWindow(tabUnderMouse);
            return;
        case CmdDuplicateInNewTab:
            DuplicateTabInNewTab(tabUnderMouse);
            return;
        case CmdRenameTab:
            RenameTab(tabUnderMouse);
            return;
        case CmdSetTabColor:
            ShowSetTabColorDialog(win, tabUnderMouse);
            return;
        case CmdSaveAnnotations:
            SaveAnnotationsToExistingFile(tabUnderMouse);
            return;
        case CmdSaveAnnotationsNewFile:
            SaveAnnotationsToMaybeNewPdfFile(tabUnderMouse);
            return;
        case CmdDiscardChanges:
            // revert to the on-disk version, discarding unsaved changes
            TabsSelect(win, win->GetTabIdx(tabUnderMouse));
            ReloadDocument(win, false);
            return;
    }
    // everything we forward to main window
    ExecuteCmd(win, cmdId);
}
