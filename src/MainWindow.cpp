/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>
#include "base/File.h"
#include "base/Win.h"
#include "gui/Dpi.h"
#include "base/GuessFileType.h"
#include "base/UITask.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"

#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"
#include "gui/win/TabsCtrl.h"
#include "gui/win/FrameRateWnd.h"

#include "Settings.h"
#include "SumatraConfig.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "DisplayModel.h"
#include "ProgressUpdateUI.h"
#include "Notifications.h"
#include "Translations.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "TextSelection.h"
#include "Annotation.h"
#include "TextSearch.h"
#include "SumatraPDF.h"
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "SelectionToolbar.h"
#include "AnnotEditToolbar.h"
#include "Toolbar.h"
#include "AnnotTextPopup.h"
#include "AnnotFilterToolbar.h"
#include "FindBar.h"
#include "FindWindow.h"
#include "SearchAndDDE.h"
#include "RefHover.h"
#include "WindowTab.h"
#include "PageThumbnails.h"
#include "SidebarPanel.h"
#include "TableOfContents.h"
#include "StressTesting.h"
#include "ExternalViewers.h"
#include "Installer.h"
#include "CommandAvailability.h"
#include "uia/Provider.h"
#include "Theme.h"
#include "Canvas.h"
#include "HomePage.h"
#include "MainWindow.h"
#include "Selection.h"
#include "Tabs.h"
#include "StripGroups.h"
#include "MainWindowCommon.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"
#include "LayersUI.h"
#include "Favorites.h"
#include "PageInfoBar.h"
#include "LaserPointerCursor.h"

static void SafeDeleteTabsCtrl(TabsCtrl* tabsCtrl) {
    logf("SafeDeleteTabsCtrl: 0x%p\n", tabsCtrl);
    delete tabsCtrl;
}

static void OverlayScrollbarsOnWindowMoved(MainWindow* win) {
    OverlayScrollbarUpdatePos(win->overlayScrollV);
    OverlayScrollbarUpdatePos(win->overlayScrollH);
}

MainWindow::MainWindow(HWND hwnd) {
    static u64 nextLifetimeId = 0;
    lifetimeId = ++nextLifetimeId;
    hwndFrame = hwnd;
    linkHandler = new LinkHandler(this);
    cbHandler = CreateControllerCallbackHandler(this);
    overlayScrollOnMoved = MkFunc1Void(OverlayScrollbarsOnWindowMoved);
    RegisterOnWindowMoved(&overlayScrollOnMoved);
}

void MainWindow::RegisterOnWindowMoved(Func1List<MainWindow*>* cb) {
    ReportIf(!cb);
    cb->Register(&onWindowMoved);
}

void MainWindow::UnregisterOnWindowMoved(Func1List<MainWindow*>* cb) {
    if (!cb) {
        return;
    }
    cb->Unregister(&onWindowMoved);
}

// fire onWindowMoved: popups placed in screen coords don't follow the frame on their own
void MainWindow::NotifyWindowMoved() {
    if (onWindowMoved) {
        onWindowMoved->CallAll(this);
    }
}

static WORD dotPatternBmp[8] = {0x00aa, 0x0055, 0x00aa, 0x0055, 0x00aa, 0x0055, 0x00aa, 0x0055};

void CreateMovePatternLazy(MainWindow* win) {
    if (win->bmpMovePattern) {
        return;
    }
    win->bmpMovePattern = CreateBitmap(8, 8, 1, 1, dotPatternBmp);
    ReportIf(!win->bmpMovePattern);
    win->brMovePattern = CreatePatternBrush(win->bmpMovePattern);
    ReportIf(!win->brMovePattern);
}

MainWindow::~MainWindow() {
    delete laserTrail;
    CancelAnnotationResizeRerender(this);
    // or a middle-click auto-scroll keeps the screen frames coming
    mouseAction = MouseAction::None;
    StopSmoothScroll(this);
    KillTimer(hwndCanvas, kReadingAutoScrollTimerID);
    RefHoverDestroy(refHover);
    FinishStressTest(this);

    ReportIf(TabCount() > 0);
    StripGroupsDelete(this);
    RemoveNotificationsForHwnd(hwndCanvas);
    // ReportIf(ctrl); // TODO: seen in crash report
    ReportIf(linkOnLastButtonDown);
    str::Free(urlOnLastButtonDown);
    str::Free(homeSearchQuery);

    // the panels hand the views' layouts back before those are deleted
    DeleteSidebarPanel(sidebarTop);
    DeleteSidebarPanel(sidebarMiddle);
    DeleteSidebarPanel(sidebarBottom);
    DeleteSidebarPanel(favoritesTabPanel);
    sidebarTop = sidebarMiddle = sidebarBottom = favoritesTabPanel = nullptr;
    HomePageDestroySearch(this);
    HomePageDestroyChrome(this);

    OverlayScrollbarDestroy(overlayScrollV);
    OverlayScrollbarDestroy(overlayScrollH);

    DeleteObject(brMovePattern);
    DeleteObject(bmpMovePattern);
    DeleteObject(brControlBgColor);

    // Disconnect UIA clients and release our provider. Clients that still hold
    // refs get UIA_E_ELEMENTNOTAVAILABLE after FreeDocument.
    if (uiaProvider) {
        uiaProvider->OnDocumentUnload();
        // Clears UIA's cached link for this hwnd (pairs with WM_GETOBJECT).
        UiaReturnRawElementProvider(hwndCanvas, 0, 0, nullptr);
        // Windows 8+: drop client-side caches (delay-loaded; absent on Win7).
        {
            HMODULE uiaDll = GetModuleHandleW(L"UIAutomationCore.dll");
            if (uiaDll) {
                using PFN = HRESULT(WINAPI*)(IRawElementProviderSimple*);
                auto disconnect = (PFN)GetProcAddress(uiaDll, "UiaDisconnectProvider");
                if (disconnect) {
                    disconnect(uiaProvider);
                }
            }
        }
        uiaProvider->Release();
        uiaProvider = nullptr;
    }

    DeleteFindBar(this);
    DeleteFindWindow(this);

    // stop the find-bar match-count background thread before we're freed
    // (it reads our fields; a pending CountEndTask closes the handle later)
    if (findCountThread) {
        AtomicIntInc(&findCountEpoch);
        WaitForSingleObject(findCountThread, INFINITE);
        findCountThread = nullptr;
    }
    str::FreePtr(&findCountText);
    str::FreePtr(&findPageRangeText);
    str::FreePtr(&findCountRangeText);
    str::FreePtr(&findCountPendingText);
    str::FreePtr(&browserFindTerm);
    ClearFindMatches(this);

    DeleteSelectionToolbar(this);
    DeleteAnnotEditToolbar(this);
    DeleteAnnotFilterToolbar(this);
    DeleteAnnotationHoverOverlay(this);
    DeleteAnnotationTextPopup(this);

    delete linkHandler;
    delete buffer;
    delete tabSelectionHistory;
    ShutdownAIChatForMainWindow(this);
    auto tabs = Tabs();
    DeleteVecMembers(tabs);
    if (tabsCtrl) {
        TabsCtrl* tabsCtrlToDelete = tabsCtrl;
        logf("~MainWindow: destroy tabsCtrl: 0x%p, HWND: 0x%p\n", tabsCtrlToDelete, tabsCtrlToDelete->hwnd);
        // Tab close can re-enter comctl32 subclass dispatch while unwinding
        // the current message. Destroy the HWND now, but defer deleting the
        // C++ object until the UI task queue runs after message dispatch.
        tabsCtrlToDelete->Destroy();
        auto fn = MkFunc0(SafeDeleteTabsCtrl, tabsCtrlToDelete);
        uitask::Post(fn, "SafeDeleteTabsCtrl");
        tabsCtrl = nullptr;
    }

    // cbHandler is passed into DocController and must be deleted afterwards
    // (all controllers should have been deleted prior to MainWindow, though)
    delete cbHandler;

    delete frameRateWnd;
    ReadAloudPlaybackBarDestroy(this);
    ReadingAutoScrollDestroy(this);
    UnregisterOnWindowMoved(&overlayScrollOnMoved);
    ReportIf(onWindowMoved);
    delete infotip;
    // the views' layouts own their controls
    delete tocViewLayout;
    delete pageThumbs;
    DeleteSignaturesCtrl(this);
    DeleteLayersCtrl(this);
    DeleteSigBar(this);
    DeletePageInfoBar(this);
    delete tocFilteredTree;
    if (favTreeView) {
        delete favTreeView->treeModel;
    }
    delete favViewLayout;
    if (favTreeImages) {
        ImageList_Destroy(favTreeImages);
    }

    DestroyAIChatPanel(this);

    // owns chrome, the content row, the splitters and the slots
    delete chromeLayout;
    // the splitters tell the root they are going away, so it goes last
    delete frameRoot;
}

void ClearMouseState(MainWindow* win) {
    CancelAnnotationResizeRerender(win);
    HideAnnotationHoverOverlay(win);
    // the comment card holds an Annotation* of the engine about to go
    HideAnnotationTextPopup(win);
    win->dragStartPending = false;
    win->textDragPending = false;
    win->imageDragPending = false;
    win->imageDragElement = nullptr;
    win->imageDragPageNo = -1;
    win->linkOnLastButtonDown = nullptr;
    win->annotationUnderCursor = nullptr;
}

bool MainWindow::IsDocLoaded() const {
    bool isLoaded = (ctrl != nullptr);
    bool isTabLoaded = (CurrentTab() && CurrentTab()->ctrl != nullptr);
    if (isLoaded != isTabLoaded) {
        logf("MainWindow::IsDocLoaded(): isLoaded: %d, isTabLoaded: %d\n", (int)isLoaded, (int)isTabLoaded);
        ReportIf(!gPluginMode);
    }
    return isLoaded;
}

WindowTab* MainWindow::CurrentTab() const {
    WindowTab* curr = currentTabTemp;
    if (curr != nullptr) {
        return curr;
    }
    if (!tabsCtrl) {
        return nullptr;
    }
    int i = tabsCtrl->GetSelected();
    if (i >= 0 && i < tabsCtrl->TabCount()) {
        curr = GetTab(i);
        return curr;
    }
    return nullptr;
}

int MainWindow::TabCount() const {
    return tabsCtrl->TabCount();
}

WindowTab* MainWindow::GetTab(int idx) const {
    WindowTab* tab = GetTabsUserData<WindowTab*>(tabsCtrl, idx);
    return tab;
}

int MainWindow::GetTabIdx(WindowTab* tab) const {
    int nTabs = tabsCtrl->TabCount();
    for (int i = 0; i < nTabs; i++) {
        WindowTab* t = GetTabsUserData<WindowTab*>(tabsCtrl, i);
        if (t == tab) {
            return i;
        }
    }
    return -1;
}

Vec<WindowTab*> MainWindow::Tabs() const {
    Vec<WindowTab*> res;
    if (!tabsCtrl) { // null seen in crash report
        return res;
    }
    int nTabs = tabsCtrl->TabCount();
    for (int i = 0; i < nTabs; i++) {
        WindowTab* tab = GetTabsUserData<WindowTab*>(tabsCtrl, i);
        VecAppend(res, tab);
    }
    return res;
}

// Notify both display model and double-buffer (if they exist)
// about a potential change of available canvas size
void MainWindow::UpdateCanvasSize() {
    if (suppressCanvasSizeUpdate) {
        return;
    }
    Rect rc = HwndClientRect(hwndCanvas);
    if (buffer && canvasRc == rc) {
        return;
    }
    canvasRc = rc;

    // create a new output buffer and notify the model
    // about the change of the canvas size
    delete buffer;
    buffer = new DoubleBuffer(hwndCanvas, canvasRc);

    if (IsDocLoaded()) {
        // the display model needs to know the full size (including scroll bars)
        ctrl->SetViewPortSize(GetViewPortSize());
        // a fit mode's zoom follows the window size
        UpdateToolbarZoomText(this);
    }
    if (CurrentTab()) {
        CurrentTab()->canvasRc = canvasRc;
    }

    RelayoutNotifications(hwndCanvas);
    ReadAloudPlaybackBarRelayout(hwndCanvas);
    ReadingAutoScrollRelayout(hwndCanvas);
}

Size MainWindow::GetViewPortSize() const {
    Size size = canvasRc.Size();
    // can be empty transiently during RelayoutFrame / EndDeferWindowPos

    DWORD style = GetWindowLong(hwndCanvas, GWL_STYLE);
    if ((style & WS_VSCROLL)) {
        size.dx += DpiGetSystemMetrics(SM_CXVSCROLL);
    }
    if ((style & WS_HSCROLL)) {
        size.dy += DpiGetSystemMetrics(SM_CYHSCROLL);
    }
    ReportIf((style & (WS_VSCROLL | WS_HSCROLL)) && !AsFixed());
    return size;
}

void MainWindow::RedrawCanvas() const {
    HwndInvalidate(hwndCanvas);
}

static BOOL CALLBACK RedrawHwndCallback(HWND hwnd, LPARAM lp) {
    bool update = (bool)lp;
    HwndInvalidate(hwnd, true);
    if (update) {
        UpdateWindow(hwnd);
    }
    return TRUE;
}

void MainWindow::RedrawAll(bool update) const {
    if (gRedrawLog) {
        logf("redraw: RedrawAll update=%d frame=0x%p\n", (int)update, this->hwndFrame);
    }
    EnumChildWindows(this->hwndFrame, RedrawHwndCallback, (LPARAM)update);
    RedrawHwndCallback(this->hwndFrame, (LPARAM)update);
}

void MainWindow::RedrawAllIncludingNonClient() const {
    if (gRedrawLog) {
        logf("redraw: RedrawAllIncludingNonClient frame=0x%p\n", this->hwndFrame);
    }
    // Full erase of frame + children + non-client so layout transitions (tabs on/off,
    // closing last tab, menu bar) do not leave a ghost of the old toolbar/caption
    // painted on the client area (issue #5750).
    RedrawWindow(this->hwndFrame, nullptr, nullptr,
                 RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
}

// switches between the presentation modes (normal, black, white screen)
void MainWindow::ChangePresentationMode(WindowMode mode) {
    ReportIf(!InPresentation() || mode < WindowMode::Presentation);
    windowMode = mode;
    if (InBlankPresentation()) {
        DeleteToolTip();
    }
    RedrawAll();
}

static HWND FindModalOwnedBy(HWND hwndParent) {
    HWND hwnd = nullptr;
    while (true) {
        hwnd = FindWindowExW(HWND_DESKTOP, hwnd, nullptr, nullptr);
        if (hwnd == nullptr) {
            break;
        }
        bool isDlg = (GetWindowStyle(hwnd) & WS_DLGFRAME) != 0;
        if (!isDlg) {
            continue;
        }
        if (GetWindow(hwnd, GW_OWNER) != hwndParent) {
            continue;
        }
        return hwnd;
    }
    return nullptr;
}

void MainWindow::Focus() const {
    HwndToForeground(hwndFrame);
    // set focus to an owned modal dialog if there is one
    HWND hwnd = FindModalOwnedBy(hwndFrame);
    if (hwnd != nullptr) {
        HwndSetFocus(hwnd);
        return;
    }
    HwndSetFocus(hwndFrame);
}

void MainWindow::MoveDocBy(int dx, int dy) const {
    ReportIf(!CurrentTab());
    CurrentTab()->MoveDocBy(dx, dy);
}

void MainWindow::ShowToolTip(Str text, Rect& rc, bool multiline) const {
    if (len(text) == 0 || IsIconic(hwndFrame)) {
        // Track-mode tips are WS_EX_TOPMOST popups; never show while minimized
        // or they stick on the desktop (often at 0,0) — issue #5928.
        DeleteToolTip();
        return;
    }
    infotip->SetSingle(text, rc, multiline);
}

// Track-mode tip at a fixed screen position (keyboard home-page selection).
// maxRightScreen > 0 clamps the bubble so it does not extend past that x.
void MainWindow::ShowToolTipAt(Str text, const Rect& rc, Point screenPos, bool multiline, int maxRightScreen) const {
    if (len(text) == 0 || IsIconic(hwndFrame)) {
        DeleteToolTip();
        return;
    }
    infotip->SetSingleAt(text, rc, screenPos, multiline, maxRightScreen);
}

void MainWindow::DeleteToolTip() const {
    infotip->Delete();
}

bool MainWindow::CreateUIAProvider() {
    if (uiaProvider) {
        return true;
    }
    uiaProvider = new SumatraUIAutomationProvider(this->hwndCanvas);
    if (!uiaProvider) {
        return false;
    }
    // load data to provider
    if (AsFixed()) {
        uiaProvider->OnDocumentLoad(AsFixed());
    }
    return true;
}

static void LaunchEmbeddedDestination(MainWindow* win, PageDestination* pd) {
    EngineBase* engine = win->CurrentTab()->AsFixed()->GetEngine();
    Str data = EngineMupdfLoadEmbedded(engine, pd);
    if (len(data) == 0) {
        return;
    }
    Str fileName = pd->GetValue();
    logf("GotoLink: opening file attachment annotation '%s', objNum: %d, size: %d\n", fileName, pd->embedObjNum,
         data.len);
    // PDF (and other types we can open): load from memory into a tab
    if (OpenDocumentFromMemory(win, data, fileName)) {
        str::Free(data);
        return;
    }
    TempStr tmpDir = GetTempDirTemp();
    if (len(tmpDir) == 0) {
        str::Free(data);
        return;
    }
    TempStr tmpPath = path::JoinTemp(tmpDir, path::GetBaseNameTemp(fileName));
    if (!file::WriteFile(tmpPath, data)) {
        str::Free(data);
        return;
    }
    // a type the shell isn't allowed to open is shown in the file manager instead
    if (OpenFileExternally(tmpPath)) {
        logf("LaunchEmbeddedDestination: opened '%s'\n", tmpPath);
    } else {
        logf("LaunchEmbeddedDestination: showing '%s' in the file manager\n", tmpPath);
        // tests check the log; a revealed folder would leave a file manager window open
        if (!gForTesting) {
            OpenPathInDefaultFileManager(tmpPath);
        }
    }
    str::Free(data);
}

// Appends the JavaScript menu's items from i on that are at least `level` deep;
// a submenu title gets its deeper items as a submenu. Item i has command id i + 1
static void AppendJsMenuItems(HMENU menu, PageDestinationJsMenu* dest, int& i, int level) {
    while (i < len(dest->items) && dest->Level(i) >= level) {
        int idx = i++;
        Str item = dest->items[idx];
        if (str::Eq(item, StrL("-"))) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        TempWStr title = ToWStrTemp(MenuToSafeStringTemp(item));
        if (!dest->IsSubmenu(idx)) {
            AppendMenuW(menu, MF_STRING, (UINT)(idx + 1), title.s);
            continue;
        }
        HMENU sub = CreatePopupMenu();
        AppendJsMenuItems(sub, dest, i, dest->Level(idx) + 1);
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)sub, title.s);
    }
}

void LinkHandler::GotoLink(IPageDestination* dest) {
    ReportIf(!win || win->linkHandler != this);
    if (!dest || !win || !win->IsDocLoaded()) {
        return;
    }

    Kind kind = dest->GetKind();

    if (kindDestinationScrollTo == kind) {
        // PDF NewWindow on internal GoTo is not exposed by MuPDF's link URIs.
        // Ctrl+click opens the same document in a new tab/window (see Canvas).
        ScrollTo(dest);
        return;
    }
    if (kindDestinationLaunchURL == kind) {
        auto* d = (PageDestinationURL*)dest;
        LaunchURL(d->url);
        return;
    }
    if (kindDestinationLaunchFile == kind) {
        PageDestinationFile* fileDest = (PageDestinationFile*)dest;
        this->LaunchFile(fileDest->path, dest);
        return;
    }
    if (kindDestinationLaunchEmbedded == kind) {
        LaunchEmbeddedDestination(win, (PageDestination*)dest);
        return;
    }

    if (kindDestinationAttachment == kind) {
        // Not handled here. Must use context menu to trigger launching
        // embedded files
        return;
    }

    if (kindDestinationJsMenu == kind) {
        auto* menuDest = (PageDestinationJsMenu*)dest;
        if (len(menuDest->items) == 0) {
            return;
        }
        HMENU menu = CreatePopupMenu();
        if (!menu) {
            return;
        }
        int itemIdx = 0;
        AppendJsMenuItems(menu, menuDest, itemIdx, 0);
        POINT pt{};
        GetCursorPos(&pt);
        uint nonotify = ThemeIsWin11() ? 0 : TPM_NONOTIFY;
        int cmd =
            TrackPopupMenu(menu, TPM_RETURNCMD | nonotify | TPM_LEFTALIGN, pt.x, pt.y, 0, win->hwndFrame, nullptr);
        // also destroys the submenus
        DestroyMenu(menu);
        if (cmd < 1 || cmd > len(menuDest->items)) {
            return;
        }
        JsMenuAction action = GetJsMenuAction(menuDest, cmd - 1);
        if (len(action.url) > 0) {
            LaunchURL(action.url);
        } else if (action.pageNo > 0 && win->ctrl->ValidPageNo(action.pageNo)) {
            win->ctrl->GoToPage(action.pageNo, true);
        } else if (len(action.copyText) > 0 && CopyTextToClipboard(action.copyText)) {
            ShowTemporaryNotification(win, Tr("Copied to clipboard"));
        }
        return;
    }

    logf("LinkHandler::GotoLink: unhandled kind %s\n", Str(kind));
    ReportIf(true);
}

// for safety, only handle relative paths and only open them in SumatraPDF
// (unless they're of an allowed perceived type) and never launch any external
// file in plugin mode (where documents are supposed to be self-contained)
void LinkHandler::LaunchFile(Str pathOrig, IPageDestination* remoteLink) {
    if (gPluginMode || !CanAccessDisk()) {
        return;
    }

    TempStr path = str::ReplaceTemp(pathOrig, StrL("/"), StrL("\\"));
    str::TrimPrefix(path, StrL(".\\"));

    TempStr fullPath = path;
    bool isAbsPath = str::StartsWith(path, StrL("\\"));
    if (len(path) >= 2 && path.s[1] == ':') {
        /* technically c: is not abs, only c:\\ */
        isAbsPath = true;
    }
    if (!isAbsPath) {
        auto dir = path::GetDirTemp(win->ctrl->GetFilePath());
        fullPath = path::JoinTemp(dir, path);
        fullPath = path::NormalizeTemp(fullPath);
    }
    path::Type pathType = path::GetType(fullPath);
    if (pathType == path::Type::None) {
        ShowErrorLoadingNotification(win, fullPath, true);
        return;
    }
    if (pathType == path::Type::Dir) {
        OpenPathInDefaultFileManager(fullPath);
        return;
    }

    bool canWeOpenIt = IsFileSupportedByContent(fullPath);
    if (!canWeOpenIt) {
        OpenPathInDefaultFileManager(fullPath);
        return;
    }

    // Open in a new window when the PDF GoToR NewWindow flag is set (if known)
    // or the user Ctrl+clicks. MuPDF's file: URI conversion does not preserve
    // /NewWindow today; openInNewWindow is for when callers can set it.
    bool wantNewWindow = IsCtrlPressed();
    if (remoteLink && remoteLink->GetKind() == kindDestinationLaunchFile) {
        wantNewWindow = wantNewWindow || ((PageDestinationFile*)remoteLink)->openInNewWindow;
    }

    MainWindow* targetWin = nullptr;
    if (wantNewWindow) {
        targetWin = CreateAndShowMainWindow(nullptr);
        if (!targetWin) {
            return;
        }
        LoadArgs args(fullPath, targetWin);
        args.forceReuse = true;
        args.noPlaceWindow = true;
        targetWin = LoadDocument(&args);
    } else {
        targetWin = FindMainWindowByFile(fullPath, true);
        if (!targetWin) {
            targetWin = LoadDocument(win, fullPath);
        }
    }
    if (!targetWin) {
        return;
    }

    if (!targetWin->IsDocLoaded()) {
        bool quitIfLast = false;
        CloseCurrentTab(targetWin, quitIfLast);
        // OpenFileExternally rejects files we'd otherwise
        // have to show a notification to be sure (which we
        // consider bad UI and thus simply don't)
        bool ok = OpenFileExternally(fullPath);
        if (!ok) {
            ShowErrorLoadingNotification(targetWin, fullPath, true);
        }
        return;
    }

    targetWin->Focus();
    if (!remoteLink) {
        return;
    }

    // remoteLink's page and rect are in the source document: only its name means
    // something in the target
    Str destName = remoteLink->GetName();
    if (len(destName) == 0) {
        return;
    }
    CleanRemoteDestNameInPlace(destName);
    IPageDestination* dest = targetWin->ctrl->GetNamedDest(destName);
    if (dest) {
        targetWin->linkHandler->ScrollTo(dest);
    }
}

// Select and scroll the ToC tree to tocItem (same idea as GoToTocItem from the palette).
void SelectTocItemInTree(MainWindow* win, TocItem* tocItem) {
    if (!win || !tocItem || !win->tocLoaded || !win->tocTreeView) {
        return;
    }
    // prevent UpdateTocSelection from undoing the selection when the page changes
    win->tocKeepSelection = true;
    TreeView* treeView = win->tocTreeView;
    HTREEITEM hi = treeView->GetHandleByTreeItem((TreeItem)tocItem);
    if (hi) {
        TreeView_EnsureVisible(treeView->hwnd, hi);
    }
    treeView->SelectItem((TreeItem)tocItem);
    win->tocKeepSelection = false;
}

void FillAppCommandCtx(AppCommandCtx& ctx, MainWindow* win) {
    ctx.ttsAvailable = true;
    ctx.shellIntegrationInstalled = IsOurExeInstalled();
    ctx.clipboardHasImage = IsClipboardFormatAvailable(CF_BITMAP);
    ctx.hasSignatures = TabHasSignatures(ctx.tab);
    ctx.hasLayers = TabHasLayers(ctx.tab);
    EngineBase* engine = ctx.tab ? ctx.tab->GetEngine() : nullptr;
    ctx.isOfd = engine && EngineMupdfIsOfd(engine);
}

Annotation* AnnotationUnderCursor(MainWindow*, DisplayModel* dm, Point cursorPos) {
    return dm->GetAnnotationAtPos(cursorPos, nullptr);
}

// a debugging aid: flip it (in the source or the debugger) to get a small
// window showing how long painting the canvas takes
bool gShowFrameRate = false;

void MainWindow::ShowFrameRateDur(double durMs) {
    if (!gShowFrameRate) {
        return;
    }
    if (!frameRateWnd) {
        frameRateWnd = new FrameRateWnd();
        frameRateWnd->Create(hwndCanvas);
    }
    frameRateWnd->ShowFrameRateDur(durMs);
}

// Windows 11 themes: WinUI's roomier rows (28px at 96 dpi). -1: the tree's own,
// which follows its font. A tree wrapping long titles keeps its rows: they are
// whole multiples of the height, which would leave gaps in wrapped titles
constexpr int kTreeRowDyWin11 = 28;

void UpdateTreeRowHeight(TreeView* tv) {
    if (!tv || !tv->hwnd) {
        return;
    }
    if (!ThemeIsWin11()) {
        // the classic themes keep the original rows (HwndSetTreeFontForDpi);
        // back from the Windows 11 look, put them back
        if (tv->win11RowDy) {
            tv->win11RowDy = false;
            HFONT font = (HFONT)SendMessageW(tv->hwnd, WM_GETFONT, 0, 0);
            HwndSetTreeFontForDpi(tv->hwnd, font, 0);
        }
        return;
    }
    tv->win11RowDy = true;
    TreeView_SetItemHeight(tv->hwnd, -1);
    if (!tv->wrapText) {
        int defDy = TreeView_GetItemHeight(tv->hwnd);
        int dpi = DpiGetForHwnd(tv->hwnd);
        int dy = std::max(defDy, RoundUp(DpiScaleByDpi(dpi, kTreeRowDyWin11), 2));
        TreeView_SetItemHeight(tv->hwnd, dy);
    }
}

void UpdateControlsColors(MainWindow* win) {
    Color bgCol = ThemeControlBackgroundColor();
    Color txtCol = ThemeWindowTextColor();

    // logf("retrieved doc colors in tree control: 0x%x 0x%x\n", treeTxtCol, treeBgCol);

    // the panel labels and the splitters are virtual controls: they follow the
    // gui/ color defaults, which SumatraUpdateTheme() already refreshed
    if (win->tocTreeView) {
        win->tocTreeView->SetColors(txtCol, bgCol);
        UpdateTreeRowHeight(win->tocTreeView);

        if (win->tocFilterEdit) {
            win->tocFilterEdit->SetColors(txtCol, bgCol);
            win->tocFilterEdit->winuiFill = ThemeIsWin11();
        }
        UpdateSidebarColors(win);
    }

    HomePageUpdateSearchColors(win);

    auto* favTreeView = win->favTreeView;
    if (favTreeView) {
        favTreeView->SetColors(txtCol, bgCol);
        UpdateTreeRowHeight(favTreeView);
        if (win->favFilterEdit) {
            win->favFilterEdit->SetColors(txtCol, bgCol);
            win->favFilterEdit->winuiFill = ThemeIsWin11();
        }
        UpdateFavTreeIcons(win);
    }
}

HWND MainWindowHwnd(MainWindow* win) {
    return win ? win->hwndFrame : nullptr;
}

MainWindow* FindMainWindowByHwnd(HWND hwnd) {
    if (!::IsWindow(hwnd)) {
        return nullptr;
    }
    for (MainWindow* win : gWindows) {
        if ((win->hwndFrame == hwnd) || ::IsChild(win->hwndFrame, hwnd)) {
            return win;
        }
    }
    // Owned popups (find bar / find window) and their children are WS_POPUP, not
    // WS_CHILD of the frame, so IsChild misses them. ComboLBox (dropped history)
    // is owned by the combo, so climb owner then parent until we hit a frame.
    HWND cur = hwnd;
    for (int i = 0; i < 16 && cur; i++) {
        HWND owner = GetWindow(cur, GW_OWNER);
        HWND parent = ::GetParent(cur);
        HWND next = owner ? owner : parent;
        if (!next || next == cur) {
            break;
        }
        for (MainWindow* win : gWindows) {
            if (next == win->hwndFrame) {
                return win;
            }
        }
        cur = next;
    }
    return nullptr;
}

// temporarily highlight this tab
void HighlightTab(MainWindow* win, WindowTab* tab) {
    if (!win) {
        return;
    }
    int idx = -1;
    if (tab) {
        idx = win->GetTabIdx(tab);
    }
    win->tabsCtrl->SetHighlighted(idx);
}

HWND GetHwndForNotification() {
    if (len(gWindows) == 0) {
        return nullptr;
    }
    return gWindows[0]->hwndCanvas;
}
