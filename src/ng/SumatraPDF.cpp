/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's SumatraPDF.cpp is 18.5k lines: the whole win32 application. This
// is the part the gpui shell needs now - startup, loading a document into a
// tab, the command dispatcher, closing - copied from orig and trimmed. The
// rest arrives with the step that needs it.

#include "gui/GpuiBridge.h"
#include "base/File.h"
#include "base/SquareTreeParser.h"
#include "base/Http.h"
#include "base/GuessFileType.h"
#include "base/CmdLineArgs.h"
#include "base/DirScan.h"
#include "base/FileWatcher.h"
#include "base/Launch.h"
#include "base/UITask.h"
#include "base/Timer.h"
#include "base/Archive.h"
#include "base/Pixmap.h"
#include "base/ScopedWin.h"
#include "base/Win.h"
#include "base/WinDynCalls.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocProperties.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "PdfSync.h"
#include "RenderCache.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "MarkdownToc.h"
#include "PngOptimizer.h"
#include "EbookBase.h"
#include "PalmDbReader.h"
#include "EbookDoc.h"
#include "MobiDoc.h"
#include "FileHistory.h"
#include "Version.h"
#include "Flags.h"
#include "ChmDump.h"
#include "ExifDump.h"
#include "Commands.h"
#include "ShortcutParse.h"
#include "Accelerators.h"
#include "Translations.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "CommandAvailability.h"
#include "TextSelection.h"
#include "Menu.h"
#include "TipMarkup.h"
#include "Notifications.h"
#include "ExplorerQuickLook.h"
#include "EmbeddedResources.h"
#include "Installer.h"
#include "VirtKeys.h"
#include "PerfLog.h"
#include "StressTesting.h"
#include "SumatraControl.h"
#include "GlobalHotkeys.h"
#include "HangDetector.h"
#include "UpdateCheck.h"
#include "UpdateCheckCommon.h"
#include "SumatraCrashHandler.h"
#include "SumatraPDF.h"
#include "PdfScriptEvents.h"
#include "SumatraLog.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ComparePdf.h"
#include "ImageReplace.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Tabs.h"
#include "StripGroups.h"
#include "HexView.h"
#include "gui/Dpi.h"
#include "gui/AppShell.h"
#include "gui/NativeFileDlg.h"
#include "gui/NativeCursors.h"
#include "gui/PlatformFont.h"
#include "gui/PlatformText.h"
#include "gui/Sidebar.h"
#include "gui/WasmBridge.h"
#include "gui/DocCanvas.h"
#include "gui/DialogWidgets.h"
#include "gui/TabsUI.h"
#include "Selection.h"
#include "SelectionToolbar.h"
#include "LinkFollow.h"
#include "ProgressUpdateUI.h"
#include "TextSearch.h"
#include "AppTools.h"
#include "SearchAndDDE.h"
#include "FindInFilesCommon.h"
#include "ReuseInstance.h"
#include "FindBar.h"
#include "FindWindow.h"
#include "Toolbar.h"
#include "ReadingBar.h"
#include "ReadingAutoScroll.h"
#include "ReadAloud.h"
#include "SelectTextKeyboard.h"
#include "SumatraDialogs.h"
#include "TrimDialog.h"
#include "IssueReport.h"
#include "TableOfContents.h"
#include "TableOfContentsCommon.h"
#include "Favorites.h"
#include "gui/Sidebar.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"
#include "FileThumbnails.h"
#include "HomePage.h"
#include "ServerFiles.h"
#include "DocumentProperties.h"
#include "PdfDarkMode.h"
#include "PagePosition.h"
#include "SessionState.h"
#include "SessionStateCommon.h"
#include "TabGroupsManage.h"
#include "gui/TabSwitcher.h"
#include "gui/BrowserView.h"
#include "CommandPalette.h"
#include "NavFilesInFolder.h"
#include "ExternalViewers.h"
#include "KeyboardHelp.h"
#include "Annotation.h"
#include "CanvasCommon.h"
#include "AnnotEditToolbar.h"
#include "AnnotFilterToolbar.h"
#include "AnnotPlacement.h"
#include "AnnotTextPopup.h"
#include "MeasurementToolbar.h"
#include "ContentEditCommon.h"
#include "RefHover.h"
#include "FormFields.h"
#include "ImageReader.h"
#include "ImageSaveCropResize.h"
#include "Screenshot.h"
#include "SelectionHandlers.h"
#include "SelectionTranslate.h"
#include "GoogleLens.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "ManualWindow.h"
#include "PdfTools.h"
#include "shared/PdfToolsCommon.h"
#include "Print.h"
#include "PrintWin11.h"
#include "TextViewWnd.h"
#include "SumatraPDFCommon.h"
#include "MouseMode.h"
#include "VirtualDesktop.h"
#include "OpenFromUrlCommon.h"
#include "AppHelpersCommon.h"
#include "SumatraTest.h"
#include "Cli.h"

RenderCache* gRenderCache = nullptr;
static Flags* gFlags = nullptr;

// -pwd. Headless tests open a file after startup, so the window prompt never runs.
Str CliPassword() {
    if (!gFlags) {
        return {};
    }
    return gFlags->password;
}
// what CmdToggleHoverPreview turns the citation hover on to (orig's value)
constexpr int kDefaultCitationHoverDelay = 300;
// -crash-on-open: crash while opening a document, to test the crash handler
static bool gCrashOnOpen = false;

struct PdfScriptBox {
    Func1<bool> onAnswer;
};

static void OnPdfScriptBoxAnswer(PdfScriptBox* b, int res) {
    b->onAnswer.Call(res == MbRetYes || res == MbRetOk);
    delete b;
}

void PdfScriptMsgBox(MainWindow* win, Str msg, Str caption, bool askYesNo, const Func1<bool>& onAnswer) {
    auto* b = new PdfScriptBox{onAnswer};
    uint flags = askYesNo ? MbYesNo | MbIconQuestion : MbOk | MbIconInformation;
    MsgBox(win, msg, caption, flags, MkFunc1<PdfScriptBox, int>(OnPdfScriptBoxAnswer, b));
}

void PdfScriptRunCommand(MainWindow* win, int cmdId) {
    ExecuteCmd(win, cmdId);
}

// lets the shell open a URI for any supported scheme in
// the appropriate application (web browser, mail client, etc.)
bool SumatraLaunchBrowser(Str url) {
#if OS_WIN
    if (gPluginMode) {
        // pass the URI back to the browser
        ReportIf(len(gWindows) == 0);
        if (len(gWindows) == 0) {
            return false;
        }
        HWND plugin = AppShellNativeHwnd(gWindows[0]);
        HWND parent = GetAncestor(plugin, GA_PARENT);
        int urlLen = len(url);
        if (!parent || len(url) == 0 || (urlLen > 4096)) {
            return false;
        }
        TempStr urlZ = str::DupTemp(url);
        COPYDATASTRUCT cds = {0x4C5255 /* URL */, (DWORD)urlZ.len + 1, urlZ.s};
        return SendMessageW(parent, WM_COPYDATA, (WPARAM)plugin, (LPARAM)&cds);
    }
#endif

    if (!CanAccessDisk()) {
        return false;
    }

    // check if this URL's protocol is allowed
    TempStr protocol;
    if (str::IsNull(str::Parse(url, "%S:", &protocol))) {
        return false;
    }
    str::ToLowerInPlace(protocol);
    if (!gAllowedLinkProtocols.Contains(protocol)) {
        logf("SumatraLaunchBrowser: protocol '%s' is not allowed\n", protocol);
        return false;
    }

    // ng: orig's LaunchFileShell(url, {}, "open")
    logf("SumatraLaunchBrowser: '%s'\n", url);
#if OS_WASM
    // goes through the host's openUrl hook
    LaunchBrowser(url);
#else
    gp::OpenUrl(ToGpui(url));
#endif
    return true;
}

bool SettingsUseTabs() {
    return gSettings->useTabs;
}

bool SettingsRememberOpenedFiles() {
    return gSettings->rememberOpenedFiles;
}

void SetCurrentLanguageAndRefreshUI(Str langCode) {
    if (len(langCode) == 0 || str::Eq(langCode, trans::GetCurrentLangCode())) {
        return;
    }
    SetCurrentLang(langCode);
    RefreshUIForLanguage();
    ScheduleSaveSettings();
}

// the current language changed: update everything that shows text
void RefreshUIForLanguage() {
    AppShellSyncDirection();
    // the home page caches its laid-out rows, which carry translated labels
    HomePageInvalidateLayoutCache();
    for (MainWindow* win : gWindows) {
        RebuildMenuBar(win);
        FindBarLanguageChanged(win);
        SidebarLanguageChanged(win);
        AIChatLanguageChanged(win);
        win->RedrawAll();
    }
}

// orig's: the render cache's two colors plus the dark-mode options that also
// affect a rendered page. A change bumps darkModeEpoch, which drops every
// cached bitmap, and re-renders the open documents.
// the theme, or the system palette it follows, changed: rebuild and repaint
// everything that shows a theme color. ng: orig also recreates its win32
// controls (brushes, find bar, toolbar, annotation bars); here every element is
// built from the theme on the next frame, so an invalidation is enough. The
// The gpui theme is already installed before this runs.
void UpdateAfterThemeChange() {
    // ng: LoadSettings() picks the theme before GpuiMain makes the render cache
    if (!gRenderCache) {
        return;
    }
    // the home page's icons are cached in the theme's colors
    HomePageInvalidateLayoutCache();
    for (MainWindow* win : gWindows) {
        RebuildMenuBar(win);
        UpdateToolbarAfterThemeChange(win);
        win->RedrawAll(true);
    }
    UpdateDocumentColors();
}

void UpdateDocumentColors() {
    Color bg;
    Color text = ThemePageRenderColors(bg);
    bool pagesDark = !IsLightColor(bg);
    Color link = ThemePageLinkColor(bg);

    static bool s_lastPreservePdfImages = false;
    static int s_lastDocumentColorsFollowTheme = -1;
    bool preservePdfImages = pagesDark && GetPreservePdfImagesInDarkMode();
    int documentColorsFollowTheme = (int)GetDocumentColorsFollowTheme();
    bool grayscale = gSettings->fixedPageUI.grayscale;
    int nightLight = NightLightStrength();

    if ((text == gRenderCache->textColor) && (bg == gRenderCache->backgroundColor) &&
        (link == gRenderCache->linkColor) && preservePdfImages == s_lastPreservePdfImages &&
        documentColorsFollowTheme == s_lastDocumentColorsFollowTheme &&
        grayscale == AtomicBoolGet(&gRenderCache->grayscalePageColors) &&
        nightLight == AtomicIntGet(&gRenderCache->nightLight)) {
        return; // colors didn't change
    }
    s_lastPreservePdfImages = preservePdfImages;
    s_lastDocumentColorsFollowTheme = documentColorsFollowTheme;

    AtomicBoolSet(&gRenderCache->grayscalePageColors, grayscale);
    AtomicIntSet(&gRenderCache->nightLight, nightLight);
    gRenderCache->textColor = text;
    gRenderCache->backgroundColor = bg;
    gRenderCache->linkColor = link;
    gRenderCache->BumpDarkModeEpoch();

    // also regenerate chm / markdown previews (their colors are baked into the html)
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            DisplayModel* dm = tab->AsFixed();
            if (!dm) {
                if (BrowserDocController* browser = tab->AsBrowser()) {
                    browser->UpdateTheme();
                }
                continue;
            }
            gRenderCache->AbortRendering(dm);
            EngineMupdfInvalidateDarkMode(dm->GetEngine());
            dm->SyncWithEngineLayout();
            dm->GetEngine()->StartBackgroundChapterLayout();
        }
        SidebarRefreshThumbnails(win);
        win->RedrawAll(true);
    }
}

// ng: the scrollbars are gpui elements the canvas draws from the setting on
// every frame, so only the viewport (which the "windows" mode reserves space
// in) has to be recomputed
void UpdateFixedPageScrollbarsVisibility() {
    for (MainWindow* w : gWindows) {
        DisplayModel* dm = w->AsFixed();
        if (dm) {
            w->lastViewPortSize = Size{};
            dm->SetViewPortSize(w->GetViewPortSize());
        }
        w->RedrawAll(true);
    }
}

// ng: AppSettings.cpp is built without MainWindow (its NG_HAS_UI blocks), so
// the window half of orig's ApplySettingsToOpenWindows() is here
void ApplySettingsToWindowsUi() {
    AppShellSyncDirection();
    // keys are bound once at startup; Shortcuts may have changed. Before the
    // menus are rebuilt, so they show the new shortcuts
    AppShellRebindKeys();
    for (MainWindow* win : gWindows) {
        // WindowMargin / PageSpacing are copied into DisplayModel at SetUiDpi;
        // pick up the reloaded prefs before the relayout below (issue #6018)
        if (DisplayModel* dm = win->AsFixed()) {
            dm->SetUiDpi(dm->uiDpi);
        }
        // LoadSettings re-creates custom commands (themes, external viewers,
        // selection handlers, shortcuts) with fresh command ids. Menus still
        // hold the old ids unless rebuilt - without this, e.g. "Set Theme '...'"
        // does nothing until restart (issue #5822).
        RebuildMenuBar(win);
        ReCreateToolbar(win);
        ToolbarUpdateStateForWindow(win, true);
        UpdateFindbox(win);
        for (WindowTab* tab : win->Tabs()) {
            UpdateTabPageText(tab);
        }
        // force the relayout
        win->lastViewPortSize = Size{};
        win->RedrawAll(true);
    }
}

// ng: the window half of orig's ReloadSettings(), after LoadSettings().
// UpdateControlsColors has no counterpart: every element reads the theme on
// the next frame. SetUiDpi and the relayout are in ApplySettingsToWindowsUi().
void ReloadSettingsUpdateWindows() {
    // its favorites and file history rows point into the old gSettings
    CommandPaletteOnSettingsReloaded();
    AddFavoriteOnSettingsReloaded();
    for (MainWindow* win : gWindows) {
        FindBarSyncHistory(win);
        FindWindowSyncHistory(win);
        // does nothing if the mode didn't change
        ShowOrHideToolbar(win);
        AppShellSyncCanvasSize(win);
        UpdateFavoritesTree(win);
        win->RedrawAll(true);
    }
}

// orig's: the paths of every document tab, then every window but one closes.
// A window that is printing is left alone.
static MainWindow* CollectPathsAndCloseWindows(StrVec& paths) {
    for (MainWindow* w : gWindows) {
        for (WindowTab* tab : w->Tabs()) {
            if (tab->IsAboutTab() || len(tab->filePath) == 0) {
                continue;
            }
            paths.Append(tab->filePath);
        }
    }
    // closing the windows below must not overwrite this session snapshot
    ScheduleSaveSettings();
    FlushScheduledSaveSettings();

    // quitIfLast=false keeps the last one alive, as an empty window
    Vec<MainWindow*> toClose(gWindows);
    for (MainWindow* w : toClose) {
        if (w->printThread) {
            continue;
        }
        CloseWindow(w, false);
    }
    return len(gWindows) > 0 ? gWindows[0] : nullptr;
}

// UseTabs turned off: each document in a window of its own
static void TransitionToNoTabs() {
    StrVec paths;
    MainWindow* surviving = CollectPathsAndCloseWindows(paths);
    for (int i = 0; i < len(paths); i++) {
        MainWindow* win = (i == 0 && surviving) ? surviving : CreateAndShowMainWindow(nullptr);
        if (win) {
            LoadDocument(win, paths[i]);
            win->RedrawAll(true);
        }
    }
}

// UseTabs turned on: every document a tab of one window
static void TransitionToTabs() {
    StrVec paths;
    MainWindow* win = CollectPathsAndCloseWindows(paths);
    if (!win && len(paths) > 0) {
        win = CreateAndShowMainWindow(nullptr);
    }
    if (!win) {
        return;
    }
    for (Str path : paths) {
        LoadDocument(win, path);
    }
    win->RedrawAll(true);
}

// orig's, minus what this port has no service for: ExplorerQuickLook (step 14)
void ApplyChangedSettingsAndRelayout(const SettingsApplyState& before) {
    Settings* p = gSettings;

    if (before.disableAntiAlias != p->disableAntiAlias) {
        for (MainWindow* w : gWindows) {
            DisplayModel* dm = w->AsFixed();
            if (dm && dm->GetEngine()) {
                dm->GetEngine()->disableAntiAlias = p->disableAntiAlias;
            }
            gRenderCache->BumpDarkModeEpoch();
            w->RedrawAll(true);
        }
    }
    if (before.chmUseFixedPageUI != p->chmUI.useFixedPageUI) {
        for (MainWindow* w : gWindows) {
            if (w->CurrentTab() && w->CurrentTab()->AsChm()) {
                ReloadDocument(w, false);
            }
        }
    }
    ReloadWebDocLayouts(before.markdownLayout, before.htmlLayout);
    if (before.showMenubar != p->showMenubar || before.useTabs != p->useTabs) {
        bool visible = p->showMenubar;
        for (MainWindow* w : gWindows) {
            if (w->IsFullScreenOrPresentation()) {
                w->menuBarVisibleBeforeFS = visible;
            } else {
                w->isMenuBarVisible = visible;
            }
        }
    }
    ApplySettingsToOpenWindows();

    Str prevLayout = before.ebookLayout;
    Str nowLayout = EbookLayoutSnapshot();
    bool ebookLayoutChanged = !str::Eq(prevLayout, nowLayout);
    str::Free(prevLayout);
    str::Free(nowLayout);
    if (ebookLayoutChanged) {
        ReloadEbookLayoutDocs();
    }

    // the chat colors, font and layout are baked into the chat page: rebuild it
    Str prevStyle = before.aiChatStyle;
    Str nowStyle = AIChatStyleSnapshot();
    bool aiChatStyleChanged = !str::Eq(prevStyle, nowStyle);
    str::Free(prevStyle);
    str::Free(nowStyle);
    if (aiChatStyleChanged) {
        for (MainWindow* w : gWindows) {
            UpdateAIChatTheme(w);
        }
    }

    bool thumbnailsTypeChanged = !str::EqI(before.thumbnailsType, p->thumbnailsType);
    str::Free(before.thumbnailsType);
    if (thumbnailsTypeChanged) {
        OnThumbnailsTypeChanged();
    }

    for (MainWindow* w : gWindows) {
        RebuildMenuBar(w);
        w->lastViewPortSize = Size{};
        w->RedrawAll(true);
    }

    // UseTabs converts existing windows <-> tabs (closes and reopens windows);
    // post it so it runs after the settings dialog has been torn down
    if (before.useTabs != p->useTabs) {
        if (p->useTabs) {
            uitask::Post(MkFunc0Void(TransitionToTabs), "TransitionToTabs");
        } else {
            uitask::Post(MkFunc0Void(TransitionToNoTabs), "TransitionToNoTabs");
        }
    }
}

// --- the in-app manual -------------------------------------------------------
// orig serves the embedded docs to a WebView2 from a virtual host; ManualWindow
// draws them itself. Falls back to the website in the user's browser.

// Shrink to the work area if needed (saved size from a bigger monitor, or a
// resolution change) and shift so the window is fully visible.
static Rect ClampHelpWindowRect(Rect r, MainWindow* win) {
    if (r.dx <= 0 || r.dy <= 0) {
        return r;
    }
    Rect work = AppShellWorkArea(win);
    if (!work.IsEmpty()) {
        r.dx = std::min(r.dx, work.dx);
        r.dy = std::min(r.dy, work.dy);
    }
    return AppShellShiftToWorkArea(r, win, true);
}

// First open: upper half of the parent, on the side with more leftover space.
// Wide enough for the manual's table-of-contents sidebar, which the page CSS
// shows only from a 950px viewport (docs/manual.shell.html).
static Rect DefaultHelpWindowRect(MainWindow* win) {
    int dpi = std::max(AppShellWindowDpi(win), 96);
    Size size{MulDiv(1000, dpi, 96), MulDiv(860, dpi, 96)};
    Rect frame = AppShellWindowScreenRect(win);
    Rect work = AppShellWorkArea(win);
    if (work.IsEmpty()) {
        work = {0, 0, std::max(size.dx, 1920), std::max(size.dy, 1080)};
    }
    size.dx = std::min(size.dx, work.dx);
    size.dy = std::min(size.dy, work.dy);
    int rightSpace = work.Right() - frame.Right();
    int leftSpace = frame.x - work.x;
    int x = (rightSpace >= leftSpace) ? frame.Right() : frame.x - size.dx;
    int y = frame.y;
    return ClampHelpWindowRect({x, y, size.dx, size.dy}, win);
}

static Rect ManualBrowserPlacementRect(MainWindow* win) {
    Rect saved = gSettings->helpWindowPos;
    if (!saved.IsEmpty()) {
        // null: the primary work area. A saved rect from a disconnected
        // display is shifted back on screen.
        return ClampHelpWindowRect(saved, nullptr);
    }
    return DefaultHelpWindowRect(win);
}

// orig's SaveManualBrowserPos
static void SaveManualBrowserPos(Rect r) {
    if (r.IsEmpty()) {
        return;
    }
    gSettings->helpWindowPos = r;
    ScheduleSaveSettings();
}

// orig's ManualBrowserParentFrame: the window the user is in
static MainWindow* ManualBrowserParentWindow() {
    for (MainWindow* win : gWindows) {
        if (win->gpuiWin && win->gpuiWin->active) {
            return win;
        }
    }
    return len(gWindows) > 0 ? gWindows[0] : nullptr;
}

void LaunchDocumentation(Str docURI) {
#if OS_WASM
    // the wasm build embeds no manual (cmd/ng-build.ts)
    SumatraLaunchBrowser(DocURIToWebUrlTemp(docURI));
    return;
#endif
    MainWindow* win = ManualBrowserParentWindow();
    TempStr url = DocURIToLocalManualUrlTemp(docURI);
    str::TrimPrefix(url, Str(kManualVirtualHost));
    if (win) {
        Rect pos = ManualBrowserPlacementRect(win);
        if (ManualWindowShow(win, Str(kManualVirtualHost), url, pos, SaveManualBrowserPos)) {
            return;
        }
    }
    SumatraLaunchBrowser(DocURIToWebUrlTemp(docURI));
}

// orig's ToggleDocumentationWindow: F1 opens the documentation window and F1
// again dismisses it, the way ? toggles the keyboard shortcuts window
static void ToggleDocumentationWindow() {
    if (IsManualWindowOpen()) {
        ManualWindowClose();
        return;
    }
    LaunchDocumentation({});
}

void MaybeRedrawHomePage() {
    for (MainWindow* win : gWindows) {
        if (win->IsCurrentTabAbout()) {
            AppShellInvalidate(win);
        }
    }
}

// removes a file from the Frequently Read list on the home page. Files with
// favorites are only hidden (so the favorites aren't lost). orig has this in
// Menu.cpp, next to the home page's context menu (issue #283).
void ForgetFileFromFrequentlyRead(MainWindow* win, Str filePath) {
    FileState* fs = FileHistoryFindByPath(filePath);
    if (!fs) {
        return;
    }
    TempStr path = str::DupTemp(fs->filePath);
    if (len(*fs->favorites) > 0) {
        // only hide documents with favorites
        FileHistoryDemote(fs->filePath, true);
    } else {
        HomePageThumbnailChanged(fs);
        FileHistoryRemove(fs);
        DeleteFileState(fs);
    }
    DeleteThumbnailForFile(path);
    ScheduleSaveSettings();
    win->RedrawAll(true);
}

// orig's OnMenuViewShowHideToolbar: F8 cycles show -> overlay -> hide, except
// on the home page where it only toggles show / hide
// the canvas takes the room the toolbar gave up, and the mode is remembered
void ToolbarModeApplied(MainWindow* win) {
    AppShellSyncCanvasSize(win);
    LayoutProbeNote(win);
    ScheduleSaveSettings();
}

// --- controller lifetime ----------------------------------------------------

// ng: orig hands the model to a scratch thread that waits for in-flight
// renders. Until the gpui canvas renders pages (step 7) nothing is in flight,
// so the cache is dropped and the controller deleted here.
void DeleteControllerAsync(DocController* ctrl) {
    if (!ctrl) {
        return;
    }
    DisplayModel* dm = ctrl->AsFixed();
    if (dm && gRenderCache) {
        dm->pauseRendering = true;
        gRenderCache->AbortRendering(dm);
        gRenderCache->CancelRenderingBlocking(dm);
        gRenderCache->FreeForDisplayModel(dm);
    }
    delete ctrl;
}

void UpdateTabFileDisplayStateForTab(WindowTab* tab) {
    if (!tab || !tab->ctrl || tab->skipHistory) {
        return;
    }
    RememberDefaultWindowPosition(tab->win);
    FileState* fs = FileHistoryFindByPath(tab->filePath);
    if (!fs) {
        return;
    }
    tab->ctrl->GetDisplayState(fs);
    fs->windowState = gSettings->windowState;
    fs->windowPos = gSettings->windowPos;
    fs->showToc = tab->showToc;
    str::ReplaceWithCopy(&fs->sidebarView, SidebarContentToStr(tab->sidebarContent));
    *fs->tocState = tab->tocState;
}

void RememberDefaultWindowPosition(MainWindow* win) {
    if (!win) {
        return;
    }
    // A slow open shows the restored frame before maximize. Do not write that
    // over a maximized preference. A home window with nothing loading still
    // records normal (fixes #5529).
    if (!win->IsDocLoaded() && WindowHasDocumentLoading(win)) {
        int intended = gSettings->windowState;
        bool zoomed = win->isMaximized;
#if OS_WIN
        HWND hwnd = AppShellNativeHwnd(win);
        if (hwnd && IsZoomed(hwnd)) {
            zoomed = true;
        }
#endif
        if (intended == WIN_STATE_MAXIMIZED && !zoomed) {
            return;
        }
        if (intended == WIN_STATE_FULLSCREEN && !win->IsFullScreen()) {
            return;
        }
    }
    if (win->InPresentation()) {
        gSettings->windowState = win->windowStateBeforePresentation;
    } else if (win->IsFullScreen()) {
        gSettings->windowState = WIN_STATE_FULLSCREEN;
    } else if (win->isMaximized) {
        gSettings->windowState = WIN_STATE_MAXIMIZED;
    } else {
        gSettings->windowState = WIN_STATE_NORMAL;
    }
    // orig's SaveCurrentWindowTab writes the sidebar width whatever the window
    // state is
    if (win->sidebarDx > 0) {
        gSettings->sidebarDx = win->sidebarDx;
    }
    // where the frame is, or where it goes back to when it is maximized, so we
    // know which monitor the window is on
    Rect normal;
    if (!win->InPresentation() && AppShellNormalWindowRect(win, &normal) && !normal.IsEmpty()) {
        gSettings->windowPos = normal;
        return;
    }
#if !OS_WIN
    // no frame rectangle (wasm): the size is all there is
    if (gSettings->windowState != WIN_STATE_NORMAL) {
        return;
    }
    // frameRc is what the shell saw on its last frame, so this works after the
    // window itself is gone
    if (win->frameRc.dx > 0 && win->frameRc.dy > 0) {
        gSettings->windowPos.dx = win->frameRc.dx;
        gSettings->windowPos.dy = win->frameRc.dy;
    }
#endif
}

TempStr WindowStateDuringLoadResultTemp(int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg, int code = 1) -> TempStr {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return ToStrTemp(out);
    };

    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"), 2);
    }
    MainWindow* win = gWindows[0];
    if (!win) {
        return fail(StrL("NOTREADY window-not-visible"), 2);
    }
    if (win->IsDocLoaded()) {
        return fail(StrL("NOTREADY doc-already-loaded"), 2);
    }

    int prevState = gSettings->windowState;
    win->isMaximized = false;
    if (win->gpuiWin) {
        win->gpuiWin->maximized = false;
    }
#if OS_WIN
    HWND hwnd = AppShellNativeHwnd(win);
    if (hwnd && IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
    }
#endif

    gSettings->windowState = WIN_STATE_MAXIMIZED;
    WindowTab* tab = win->CurrentTab();
    if (!tab && win->TabCount() > 0) {
        tab = win->GetTab(0);
    }
    bool createdTempTab = false;
    WindowTab::LoadState prevLoad = WindowTab::LoadState::None;
    if (!tab) {
        tab = new WindowTab(win);
        tab->SetFilePath(StrL("C:\\__sumatra_issue_5529_loading__.pdf"));
        tab->loadState = WindowTab::LoadState::Loading;
        AddTabToWindow(win, tab);
        createdTempTab = true;
    } else {
        prevLoad = tab->loadState;
        tab->loadState = WindowTab::LoadState::Loading;
    }
    RememberDefaultWindowPosition(win);
    int observedLoading = gSettings->windowState;
    if (createdTempTab) {
        RemoveTab(tab);
        delete tab;
        tab = nullptr;
    } else if (tab) {
        tab->loadState = prevLoad;
    }

    gSettings->windowState = WIN_STATE_MAXIMIZED;
    RememberDefaultWindowPosition(win);
    int observedEmpty = gSettings->windowState;
    gSettings->windowState = prevState;

    bool okLoading = observedLoading == WIN_STATE_MAXIMIZED;
    bool stillZoomed = win->isMaximized;
#if OS_WIN
    HWND frame = AppShellNativeHwnd(win);
    if (frame && IsZoomed(frame)) {
        stillZoomed = true;
    }
#endif
    bool okEmpty = stillZoomed || observedEmpty == WIN_STATE_NORMAL;
    if (okLoading && okEmpty) {
        out.Append(StrL("OK loading preserved maximized; empty records normal\n"));
        if (exitCodeOut) {
            *exitCodeOut = 0;
        }
        return ToStrTemp(out);
    }
    if (!okLoading) {
        out.Append(fmt("FAIL loading windowState=%d expected=%d\n", observedLoading, (int)WIN_STATE_MAXIMIZED));
    }
    if (!okEmpty) {
        out.Append(fmt("FAIL empty windowState=%d expected=%d\n", observedEmpty, (int)WIN_STATE_NORMAL));
    }
    if (exitCodeOut) {
        *exitCodeOut = 1;
    }
    return ToStrTemp(out);
}

// --- window title and menu --------------------------------------------------

// orig's SetFrameTitleForTab: the path (GetTabTitle() follows FullPathInTitle
// and names an embedded file), then the document's title
static TempStr WindowTitleTemp(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    Str titlePath = tab ? tab->GetTabTitle() : Str{};
    if (len(titlePath) == 0) {
        return str::DupTemp(Str(kSumatraWindowTitle));
    }

    TempStr docTitle = StrL("");
    if (tab->ctrl) {
        // NormalizeWSTemp (not in-place): GetPropertyTemp() may return a string
        // owned by the document, which we must not mutate
        TempStr title = str::NormalizeWSTemp(tab->ctrl->GetPropertyTemp(DocProp::Title));
        if (len(title) > 0) {
            docTitle = fmt("- [%s] ", title);
        }
    }

    if (!IsUIRtl()) {
        return fmt("%s %s- %s", titlePath, docTitle, Str(kSumatraWindowTitle));
    }
    // explicitly revert the title, so that filenames aren't garbled
    return fmt("%s %s- %s", Str(kSumatraWindowTitle), docTitle, titlePath);
}

void UpdateWindowTitle(MainWindow* win) {
    TempStr title = WindowTitleTemp(win);
    WindowTab* tab = win->CurrentTab();
    if (tab) {
        str::ReplaceWithCopy(&tab->frameTitle, title);
    }
    AppShellSetTitle(win, title);
}

static int gMenuBuildCount = 0;

int MenuBuildCount() {
    return gMenuBuildCount;
}

void RebuildMenuBar(MainWindow* win) {
    gMenuBuildCount++;
    win->menuDirty = false;
    DeleteMenuModel(win->menu);
    win->menu = BuildMenu(win);
    AppShellMenuRebuilt(win);
}

void RebuildMenuIfDirty(MainWindow* win) {
    if (win->menuDirty) {
        RebuildMenuBar(win);
    }
}

// Find the first window showing a given file.
// note: background tabs are only searched if focusTab is true
// when limitWin is set, only that window's tabs are considered
// ng: orig also consults gMostRecentlyOpenedDoc, which this port doesn't keep
MainWindow* FindMainWindowByFile(Str file, bool focusTab, MainWindow* limitWin) {
    WindowTab* tab = FindTabByFilePath(file, limitWin);
    if (!tab) {
        return nullptr;
    }
    if (focusTab) {
        SelectTabInWindow(tab);
    }
    return tab->win;
}

// ng: MainWindow wrappers of the OpenOnOtherDesktop helpers; virtual desktops
// are Windows-only, elsewhere every window counts as on the current desktop
bool IsWinOnCurrentDesktop(MainWindow* win) {
#if OS_WIN
    return IsOnCurrentDesktop(MainWindowHwnd(win));
#else
    (void)win;
    return true;
#endif
}

bool CanFocusWinHere(MainWindow* win) {
#if OS_WIN
    return CanFocusWithoutDesktopSwitch(MainWindowHwnd(win));
#else
    (void)win;
    return true;
#endif
}

bool BringWinHere(MainWindow* win) {
#if OS_WIN
    return BringToCurrentDesktop(MainWindowHwnd(win));
#else
    (void)win;
    return false;
#endif
}

// The window showing file that we can bring to the front without switching the
// user's virtual desktop, selecting its tab. Picks the same window as
// FindMainWindowByFile() whenever that one is on the current desktop; only when
// it isn't do we look for another window here that also shows the file, and
// under OpenOnOtherDesktop = move we pull the found window onto this desktop.
MainWindow* FindMainWindowToActivate(Str file, MainWindow* limitWin) {
    MainWindow* win = FindMainWindowByFile(file, false, limitWin);
    if (win && !CanFocusWinHere(win)) {
        MainWindow* here = nullptr;
        for (int i = 0; !limitWin && i < len(gWindows); i++) {
            MainWindow* w = gWindows[i];
            if (FindTabByFilePath(file, w) && CanFocusWinHere(w)) {
                here = w;
                break;
            }
        }
        if (here) {
            win = here;
        } else if (!BringWinHere(win)) {
            win = nullptr;
        }
    }
    if (win) {
        SelectTabInWindow(FindTabByFilePath(file, win));
    }
    return win;
}

// --- thumbnails (orig's, from SumatraPDF.cpp) --------------------------------

// ng: a thumbnail never asks for a password
EngineBase* CreateEngineForThumbnail(Str path) {
    return CreateEngineFromFile(path, nullptr, true);
}

// --- loading a document -----------------------------------------------------

// ng: orig's HwndPasswordUI, made asynchronous. orig's blocks in a nested
// message loop until the user answers; a gpui frame cannot, so this one hands
// back the passwords it already knows (the remembered decryption key, -password
// from the command line, DefaultPasswords, and whatever the user typed for this
// file earlier in this session) and, when it runs out, only records that a
// password is wanted. LoadDocument then shows the dialog and loads again.
bool IsStressTesting();

struct SumatraPasswordUI : PasswordUI {
    Str path;
    int pwdIdx = 0;
    bool triedCliPwd = false;
    bool triedSessionPwd = false;
    bool needsPassword = false;
    bool canAsk = true;
    bool rememberPassword = false;
    bool needsCaj2pdfConsent = false;

    Str GetPassword(Str path, u8* fileDigest, u8 decryptionKeyOut[32], bool* saveKey) override;
    bool ConfirmCaj2pdfDownload() override;
};

// the user's yes, for the one load that runs after the dialog answers
static bool gCaj2pdfDownloadAllowed = false;

bool SumatraPasswordUI::ConfirmCaj2pdfDownload() {
    if (gCaj2pdfDownloadAllowed) {
        gCaj2pdfDownloadAllowed = false;
        return true;
    }
    if (!gSettings->noCaj2pdfConverterDownload && !IsStressTesting() && canAsk) {
        needsCaj2pdfConsent = true;
    }
    return false;
}

// the passwords the user typed this session, so a reload does not ask again
struct SessionPassword {
    Str path;
    Str password;
    bool remember = false;
};
static Vec<SessionPassword*> gSessionPasswords;

static SessionPassword* FindSessionPassword(Str path) {
    for (SessionPassword* sp : gSessionPasswords) {
        if (path::IsSame(sp->path, path)) {
            return sp;
        }
    }
    return nullptr;
}

static void RememberSessionPassword(Str path, Str password, bool remember) {
    SessionPassword* sp = FindSessionPassword(path);
    if (!sp) {
        sp = new SessionPassword();
        sp->path = str::Dup(path);
        VecAppend(gSessionPasswords, sp);
    }
    str::ReplaceWithCopy(&sp->password, password);
    sp->remember = remember;
}

Str SumatraPasswordUI::GetPassword(Str filePath, u8* fileDigest, u8 decryptionKeyOut[32], bool* saveKey) {
    FileState* fileFromHistory = FileHistoryFindByPath(filePath);
    if (fileFromHistory && fileFromHistory->decryptionKey && fileDigest && decryptionKeyOut) {
        TempStr fingerprint = str::MemToHexTemp(Str((const char*)fileDigest, 16));
        Str decryptionKey = fileFromHistory->decryptionKey;
        *saveKey = str::TrimPrefix(decryptionKey, fingerprint);
        if (*saveKey && str::HexToMem(decryptionKey, Str((char*)decryptionKeyOut, 32))) {
            return {};
        }
    }

    *saveKey = false;

    if (!triedSessionPwd) {
        triedSessionPwd = true;
        SessionPassword* sp = FindSessionPassword(filePath);
        if (sp) {
            *saveKey = sp->remember;
            return str::Dup(sp->password);
        }
    }

    if (!triedCliPwd && gFlags && gFlags->password) {
        triedCliPwd = true;
        return str::Dup(gFlags->password);
    }

    // try the list of default passwords before asking the user
    if (pwdIdx < len(*gSettings->defaultPasswords)) {
        Str pwd = (*gSettings->defaultPasswords)[pwdIdx++];
        return str::Dup(pwd);
    }

    if (IsStressTesting() || !canAsk) {
        return {};
    }
    needsPassword = true;
    return {};
}

// ng: orig's CreateControllerForEngineOrFile. A CHM opens in the browser view
// unless ChmUI.UseFixedPageUI is set or no embedded browser is installed, in
// which case the fixed-page ChmEngine renders it, as orig falls back too.
// HTML falls back to its fixed-page engine the same way (orig's
// CreateControllerForMarkdown, when SetParentWindow() fails).
static float EbookLayoutAspectForLoad(MainWindow* win, Str path);
static float EbookLayoutAspectForView(MainWindow* win, DisplayMode mode, float zoom);

// True while the command-line file loop is loading, so -view / -zoom size
// that ebook and not a session restored just before it.
static bool gApplyCliViewToEbookLayout = false;
// another instance owns the saved session, so we don't restore it (#6350)
static bool gOtherInstanceRunning = false;

// Markdown is drawn with elements, which needs nothing installed. HTML needs
// the system's web view.
static bool CanUseBrowserView(FileType kind) {
    return ShouldUseBrowserView(kind) && (!MarkdownModel::IsHtmlFileType(kind) || BrowserViewAvailable());
}

static DocController* CreateControllerForFile(MainWindow* win, Str path, PasswordUI* pwdUI, float ebookAspect) {
    auto timeStart = TimeGet();
    FileType kind = GuessFileTypeFromName(path);
    bool chmInFixedUI = gSettings->chmUI.useFixedPageUI || !BrowserViewAvailable();

    bool haveBrowser = BrowserViewAvailable();
    if (ShouldUseBrowserView(kind) && !CanUseBrowserView(kind)) {
        log(StrL("CreateControllerForFile: no browser view, falling back to the fixed-page html view\n"));
    }
    if (CanUseBrowserView(kind)) {
        MarkdownModel* md = MarkdownModel::Create(path, win->cbHandler);
        if (md) {
            return md;
        }
    }

    // A reflow page cannot change size after this. Single Page + Fit Width
    // has to match the window or the fitted page is taller than it (#3472).
    float prevAspect = EngineMupdfSetEbookLayoutAspect(ebookAspect);
    EngineBase* engine = CreateEngineFromFile(path, pwdUI, chmInFixedUI);
    EngineMupdfSetEbookLayoutAspect(prevAspect);
    if (!engine) {
        // as a last resort, try to open as a chm file. Without a browser
        // view ChmEngine was the fallback and it has just failed (orig's
        // CreateControllerForChm), so the tab shows the load error
        ChmModel* chm = haveBrowser ? ChmModel::Create(path, win->cbHandler) : nullptr;
        if (chm) {
            return chm;
        }
        logf("CreateControllerForFile: failed to load '%s'\n", path);
        return nullptr;
    }
    int nPages = engine->pageCount;
    auto dur = TimeSinceInMs(timeStart);
    logf("CreateControllerForEngineOrFile: '%s', %d pages, took %.2f ms\n", path, nPages, dur);
    return DisplayModel::Create(engine, win->cbHandler);
}

static DocController* CreateControllerForFile(MainWindow* win, Str path, PasswordUI* pwdUI) {
    return CreateControllerForFile(win, path, pwdUI, EbookLayoutAspectForLoad(win, path));
}

static bool IsEbookFitWidth(DisplayMode mode, float zoom) {
    return mode == DisplayMode::SinglePage && zoom == kZoomFitWidth;
}

// 0 keeps the fixed A5 page. Only Single Page + Fit Width wants one page
// to be one screen; continuous view keeps stable pagination.
static float EbookLayoutAspectForLoad(MainWindow* win, Str path) {
    FileType ft = GuessFileTypeFromName(path, true);
    if (!IsEbookFileType(ft)) {
        return 0;
    }
    DisplayMode displayMode = DisplayModeForNewDocument(path, nullptr);
    float zoom = gSettings->defaultZoomFloat;
    FileState* fs = nullptr;
    if (gSettings->rememberStatePerDocument) {
        fs = FileHistoryFindByPath(path);
        if (fs && fs->useDefaultState) {
            fs = nullptr;
        }
    }
    if (fs) {
        displayMode = DisplayModeFromString(fs->displayMode, DisplayMode::Automatic);
        zoom = ZoomFromString(fs->zoom, kZoomFitPage);
    }
    if (gApplyCliViewToEbookLayout && gFlags) {
        if (gFlags->startView != DisplayMode::Automatic) {
            displayMode = gFlags->startView;
        }
        if (gFlags->startZoom != kInvalidZoom) {
            zoom = gFlags->startZoom;
        }
    }
    return EbookLayoutAspectForView(win, displayMode, zoom);
}

static float EbookLayoutAspectForView(MainWindow* win, DisplayMode mode, float zoom) {
    if (!IsEbookFitWidth(mode, zoom)) {
        return 0;
    }
    Rect rc = AppShellPredictCanvasRc(win, CanvasPredict::DocumentTab);
    if (rc.dx < 1 || rc.dy < 1) {
        return 0;
    }
    return (float)rc.dy / (float)rc.dx;
}

static void ApplyPageAspect(EngineBase* engine, DisplayMode* modeOut, float* zoomOut) {
    if (!engine || engine->PageCount() < 1) {
        return;
    }
    GetPageAspectView(engine->PageMediabox(1), modeOut, zoomOut);
}

// --- reload on file change (orig's file watcher half) -----------------------

// orig's ReloadTab: runs on the UI thread, arms the delay, reloads when the
// tab is the current one
void ReloadTab(MainWindow* win, WindowTab* tab) {
    logf("ReloadTab: '%s'\n", tab->filePath);
    tab->reloadOnFocus = true;
    if (IsCurrentTab(win, tab)) {
        tab->autoReload.Arm(kAutoReloadDelayInMs);
    }
}

// orig's FileWatcherSubscribe from LoadDocumentFinish
static void WatchTabFile(WindowTab* tab) {
    FileWatcherUnsubscribe(tab->watcher);
    tab->watcher = nullptr;
    if (!gSettings->reloadModifiedDocuments || len(tab->filePath) == 0) {
        return;
    }
    if (IsOpenCachePath(tab->filePath) || path::IsEphemeralHostFile(tab->filePath)) {
        return;
    }
    tab->watcher = WatchTabChanges(tab, tab->filePath);
}

static void ReloadChangedDocument(MainWindow* win);

// ng: orig's kAutoReloadTimerID handler in Canvas.cpp. The shell's 16 ms tick
// drives it instead of a WM_TIMER.
void AutoReloadTick(MainWindow* win, int elapsedMs) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->autoReload.Tick(elapsedMs)) {
        return;
    }
    bool menuOpen = win->gpuiWin && IsTrackedPopupOpenInApp(win->gpuiWin->app);
    auto trigger = menuOpen ? AutoReloadTrigger::TimerInMenu : AutoReloadTrigger::Timer;
    auto action = DecideAutoReload(tab, trigger);
    if (action == AutoReloadAction::Retry) {
        tab->autoReload.Arm(kAutoReloadDelayInMs);
    } else if (action == AutoReloadAction::Reload) {
        ReloadChangedDocument(win);
    }
}

static MainWindow* LoadDocumentFinish(MainWindow* win, Str fullPath, DocController* ctrl, LoadPrefs prefs,
                                      LoadReuse reuse, TimeStamp timeStart);

// ng: orig's ReloadDocument, minus the password dialog (step 11), the
// annotation bookkeeping (step 13) and the window placement (gpui cannot move
// a window). The remembered state is carried over through FileState, as orig
// does.
static bool StartReloadDocumentAsync(MainWindow* win, WindowTab* tab);

// the reload itself. readyCtrl is the new document when an auto-reload
// already loaded it on a thread (ReloadDocumentAsyncFinish).
static void ReloadTabDocument(MainWindow* win, WindowTab* tab, bool autoRefresh, DocController* readyCtrl) {
    Str path = tab->filePath;
    logf("ReloadDocument: %s, auto refresh: %d\n", path, (int)autoRefresh);
    auto timeStart = TimeGet();

    // orig: an auto-refresh can see a file that is still being written. Keep
    // the document and let the next change retry; no password prompt (#3493).
    TempStr fullPath = path::NormalizeTemp(path);
    DocController* ctrl = readyCtrl;
    if (autoRefresh && !ctrl) {
        SumatraPasswordUI pwdUI;
        float aspect = EbookLayoutAspectForLoad(win, fullPath);
        if (tab->ctrl && IsEbookFileType(GuessFileTypeFromName(fullPath, true))) {
            aspect = EbookLayoutAspectForView(win, tab->ctrl->GetDisplayMode(), tab->ctrl->GetZoomVirtual());
        }
        ctrl = CreateControllerForFile(win, fullPath, &pwdUI, aspect);
        if (!ctrl) {
            return;
        }
    }

    // ng: a tab showing the load error recovers once the file is whole again
    if (!tab->IsDocLoaded()) {
        tab->reloadOnFocus = false;
        AutoReloadResetFileState(tab);
        LoadDocumentFinish(win, fullPath, ctrl, LoadPrefs::DontSave, LoadReuse::CurrentTab, timeStart);
        return;
    }

    // the annotation UI holds Annotation* into the engine that is about to go
    CloseAnnotationUiForTab(tab);
    // before the state is saved, which must not have a previewed layout
    CloseConfigureView(win);

    // remember where we are before the controller is replaced. LoadDocument
    // reads it back out of the file history.
    FileState* fs = FileHistoryFindByPath(path);
    if (fs) {
        tab->ctrl->GetDisplayState(fs);
        fs->showToc = tab->showToc;
        *fs->tocState = tab->tocState;
        fs->useDefaultState = false;
    }
    // the page / zoom / scroll position to come back to, whatever
    // RememberStatePerDocument says
    TabState* state = NewTabStateFromTab(tab);
    tab->reloadOnFocus = false;
    AutoReloadResetFileState(tab);
    if (ctrl) {
        LoadDocumentFinish(win, fullPath, ctrl, LoadPrefs::DontSave, LoadReuse::CurrentTab, timeStart);
    } else {
        LoadDocument(win, fullPath, LoadPrefs::DontSave, LoadReuse::CurrentTab);
    }
    // the annotation list was emptied above; fill it from the new engine
    RefreshEditAnnotationsAfterEngineChange(win->CurrentTab());
    CommandPaletteOnDocumentReloaded(win);
    if (state) {
        SetTabState(win->CurrentTab(), state);
        DeleteTabState(state);
    }
    // the restored state is the non-fullscreen layout: enter presentation /
    // F11's again (leaving first, as entering twice is a no-op)
    if (DisplayModel* dm = win->AsFixed()) {
        if (win->InPresentation()) {
            dm->SetInPresentation(false);
            dm->SetInPresentation(true);
        } else if (win->IsFullScreen()) {
            dm->ApplyFullscreenDisplayMode(true);
        }
    }
    // reopening reads the file again: slow on a network / cloud drive
    logf("ReloadDocument: reloaded in %.1f ms\n", TimeSinceInMs(timeStart));
}

void ReloadDocument(MainWindow* win, bool autoRefresh) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || tab->IsNonDocumentTab()) {
        return;
    }
    Str path = tab->filePath;
    if (len(path) == 0) {
        logf("ReloadDocument: tab->filePath is empty, auto refresh: %d\n", (int)autoRefresh);
        return;
    }
    // already loading (StartLoadDocument): that load finishes it
    if (tab->loadState == WindowTab::LoadState::Loading) {
        return;
    }
    if (!tab->IsDocLoaded() && !autoRefresh) {
        LoadDocument(win, path, LoadPrefs::DontSave, LoadReuse::CurrentTab);
        return;
    }
    ReloadTabDocument(win, tab, autoRefresh, nullptr);
}

// orig's inBackground reload: only a file that changed on disk loads on a
// thread. The other quiet reloads (DDE's forceRefresh, a new ebook pagination)
// run right away: their caller goes on with the new document.
static void ReloadChangedDocument(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || tab->IsNonDocumentTab() || len(tab->filePath) == 0) {
        return;
    }
    if (tab->autoReloadInFlight) {
        // the file changed again while it loads: reload once that is done
        tab->reloadOnFocus = true;
        return;
    }
    bool loading = tab->loadState == WindowTab::LoadState::Loading;
    if (!loading && tab->IsDocLoaded() && StartReloadDocumentAsync(win, tab)) {
        return;
    }
    ReloadDocument(win, true);
}

#if OS_WASM
// no threads: an auto-reload loads right away
static bool StartReloadDocumentAsync(MainWindow*, WindowTab*) {
    return false;
}
#else
static void MaybeTestLoadDelay();

// orig's async auto-reload: the engine loads on a thread while the old
// document stays visible and usable, then it is swapped in on the UI thread
struct ReloadAsyncData {
    MainWindow* win = nullptr;
    u64 winLifetimeId = 0;
    WindowTab* tab = nullptr;
    u64 tabLifetimeId = 0;
    // a different controller at finish means the tab shows another document
    // now (or the same file loaded again), so the result is stale
    int oldCtrlLifetimeId = 0;
    Str path;
    float ebookAspect = 0;
    // read on the UI thread: the load thread can't read gSettings
    FileEBookUI* fileEBookUI = nullptr;
    bool chmInFixedUI = false;
    EngineBase* engine = nullptr;
    TimeStamp timeStart;
    ~ReloadAsyncData() {
        str::Free(path);
        DeleteFileEBookUI(fileEBookUI);
        SafeEngineRelease(&engine);
    }
};

static void ReloadDocumentAsyncFinish(ReloadAsyncData* d) {
    AutoDelete delData(d);
    MainWindow* win = d->win;
    WindowTab* tab = d->tab;
    bool tabAlive = IsMainWindowValidAndNotClosing(win) && win->lifetimeId == d->winLifetimeId &&
                    IsWindowTabValid(tab) && tab->lifetimeId == d->tabLifetimeId;
    if (!tabAlive) {
        return;
    }
    tab->autoReloadInFlight = false;
    bool sameDoc = tab->ctrl && tab->ctrl->lifetimeId == d->oldCtrlLifetimeId && tab->IsDocLoaded() &&
                   path::IsSame(tab->filePath, d->path);
    if (!sameDoc) {
        return;
    }
    if (!IsCurrentTab(win, tab)) {
        // only the visible tab swaps documents: again when it is selected
        tab->reloadOnFocus = true;
        return;
    }
    // StartReloadDocumentAsync cleared it: set again, the file changed while
    // it loaded and what we have can be out of date
    bool changedWhileLoading = tab->reloadOnFocus;
    if (!d->engine) {
        // a password, or a file still being written: the regular reload
        // decides, quickly now that the drive is awake
        ReloadTabDocument(win, tab, true, nullptr);
    } else {
        EngineBase* engine = d->engine;
        d->engine = nullptr;
        DocController* ctrl = DisplayModel::Create(engine, win->cbHandler);
        if (ctrl) {
            ReloadTabDocument(win, tab, true, ctrl);
        }
    }
    WindowTab* cur = win->CurrentTab();
    if (changedWhileLoading && cur) {
        cur->reloadOnFocus = true;
        cur->autoReload.Arm(kAutoReloadDelayInMs);
    }
    logf("ReloadDocumentAsyncFinish: %s reloaded in %.1f ms, changed while loading: %d\n", d->path,
         TimeSinceInMs(d->timeStart), (int)changedWhileLoading);
}

static void ReloadDocumentAsyncLoad(ReloadAsyncData* d) {
    MaybeTestLoadDelay();
    // load threads are reused: cleared again before returning
    SetLoadThreadFileEBookUI(d->fileEBookUI);
    float prevAspect = EngineMupdfSetEbookLayoutAspect(d->ebookAspect);
    // no password prompt off the UI thread: the finish falls back to the
    // regular reload for that
    d->engine = CreateEngineFromFile(d->path, nullptr, d->chmInFixedUI);
    EngineMupdfSetEbookLayoutAspect(prevAspect);
    SetLoadThreadFileEBookUI(nullptr);
    if (d->engine && d->engine->pageCount <= 0) {
        SafeEngineRelease(&d->engine);
    }
    uitask::Post(MkFunc0<ReloadAsyncData>(ReloadDocumentAsyncFinish, d), "ReloadDocumentAsyncFinish");
}

// false when the document doesn't load into a fixed-page engine (the browser
// view): the caller reloads it right away
static bool StartReloadDocumentAsync(MainWindow* win, WindowTab* tab) {
    if (!tab->AsFixed()) {
        return false;
    }
    TempStr fullPath = path::NormalizeTemp(tab->filePath);
    FileType kind = GuessFileTypeFromName(fullPath);
    if (CanUseBrowserView(kind)) {
        return false;
    }
    auto* d = new ReloadAsyncData;
    d->win = win;
    d->winLifetimeId = win->lifetimeId;
    d->tab = tab;
    d->tabLifetimeId = tab->lifetimeId;
    d->oldCtrlLifetimeId = tab->ctrl->lifetimeId;
    d->path = str::Dup(fullPath);
    // what ReloadTabDocument's synchronous load would use
    d->ebookAspect = EbookLayoutAspectForLoad(win, fullPath);
    if (IsEbookFileType(GuessFileTypeFromName(fullPath, true))) {
        d->ebookAspect = EbookLayoutAspectForView(win, tab->ctrl->GetDisplayMode(), tab->ctrl->GetZoomVirtual());
    }
    d->fileEBookUI = CopyFileEBookUI(GetFileEBookUI(fullPath));
    d->chmInFixedUI = gSettings->chmUI.useFixedPageUI || !BrowserViewAvailable();
    d->timeStart = TimeGet();
    tab->autoReloadInFlight = true;
    // set again by a change while loading (ReloadTab)
    tab->reloadOnFocus = false;
    logf("StartReloadDocumentAsync: %s\n", fullPath);
    RunAsync(MkFunc0<ReloadAsyncData>(ReloadDocumentAsyncLoad, d), StrL("ReloadDocumentAsync"));
    return true;
}
#endif

// SetView runs after loading, so crossing the Fit Width layout boundary needs
// a new ebook pagination. Reuse the quiet reload path to preserve tab state.
void RefreshEbookLayoutForDde(MainWindow* win, DisplayMode oldMode, float oldZoom) {
    DisplayModel* dm = win->AsFixed();
    if (!dm || !IsEbookFileType(GuessFileTypeFromName(dm->GetFilePath(), true))) {
        return;
    }
    if (IsEbookFitWidth(oldMode, oldZoom) != IsEbookFitWidth(dm->GetDisplayMode(), dm->GetZoomVirtual())) {
        ReloadDocument(win, true);
    }
}

// ng: the other half of the asynchronous password prompt. The dialog's answer
// goes into the session store, which SumatraPasswordUI hands the engine on the
// next try; Cancel gives orig's "Error loading %s" notification.
struct PasswordRetry {
    MainWindow* win = nullptr;
    Str path;
    LoadPrefs prefs = LoadPrefs::Save;
    LoadReuse reuse = LoadReuse::NewTab;
};

static void OnPasswordEntered(PasswordRetry* retry, PasswordDialogResult* res) {
    MainWindow* win = retry->win;
    TempStr path = str::DupTemp(retry->path);
    LoadPrefs prefs = retry->prefs;
    LoadReuse reuse = retry->reuse;
    bool accepted = res->accepted;
    if (accepted) {
        RememberSessionPassword(path, res->password, res->rememberPassword);
    }
    str::Free(retry->path);
    delete retry;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (!accepted) {
        TempStr msg = fmt(Tr("Error loading %s").s, path);
        ShowWarningNotification(win, msg, kNotif5SecsTimeOut);
        AppShellInvalidate(win);
        return;
    }
    LoadDocument(win, path, prefs, reuse);
}

// "Error loading foo.caj: <why>" when the converter is what failed
static TempStr LoadErrorMsgTemp(Str path) {
    TempStr msg = fmt(Tr("Error loading %s").s, path);
    TempStr reason = CajErrorReasonTemp(path);
    return len(reason) > 0 ? fmt("%s: %s", msg, reason) : msg;
}

static void OnCaj2pdfDownloadAnswered(PasswordRetry* retry, Caj2pdfDownloadDialogResult* res) {
    MainWindow* win = retry->win;
    TempStr path = str::DupTemp(retry->path);
    LoadPrefs prefs = retry->prefs;
    LoadReuse reuse = retry->reuse;
    str::Free(retry->path);
    delete retry;
    if (!res->download && res->dontAskAgain) {
        gSettings->noCaj2pdfConverterDownload = true;
        ScheduleSaveSettings();
    }
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (!res->download) {
        ShowWarningNotification(win, LoadErrorMsgTemp(path), kNotif5SecsTimeOut);
        AppShellInvalidate(win);
        return;
    }
    gCaj2pdfDownloadAllowed = true;
    LoadDocument(win, path, prefs, reuse);
    gCaj2pdfDownloadAllowed = false;
}

static void AskForCaj2pdfAndLoad(MainWindow* win, Str path, LoadPrefs prefs, LoadReuse reuse) {
    auto* retry = new PasswordRetry();
    retry->win = win;
    retry->path = str::Dup(path);
    retry->prefs = prefs;
    retry->reuse = reuse;
    ShowCaj2pdfDownloadDialog(win, MkFunc1(OnCaj2pdfDownloadAnswered, retry));
}

static void AskForPasswordAndLoad(MainWindow* win, Str path, LoadPrefs prefs, LoadReuse reuse) {
    auto* retry = new PasswordRetry();
    retry->win = win;
    retry->path = str::Dup(path);
    retry->prefs = prefs;
    retry->reuse = reuse;
    // orig: remembering the password requires saving per-document state
    bool canRememberPwd = SettingsRememberOpenedFiles() && gSettings->rememberStatePerDocument;
    TempStr baseName = path::GetBaseNameTemp(path);
    logf("AskForPasswordAndLoad: '%s'\n", path);
    ShowGetPasswordDialog(win, baseName, canRememberPwd, MkFunc1(OnPasswordEntered, retry));
}

#if OS_WIN
// On the home page: if we registered as Open With for extensions that no longer
// open with us, show a bottom bar with per-extension fix links.
static void MaybeShowDefaultAppNotification(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (!win->IsCurrentTabAbout()) {
        return;
    }
    if (!CanAccessDisk() || gPluginMode) {
        return;
    }
    if (!IsOurExeInstalled()) {
        return;
    }

    StrVec missing;
    CollectNonDefaultRegisteredExtensions(missing);
    logf("MaybeShowDefaultAppNotification: %d extension(s) not ours\n", len(missing));
    ShowDefaultAppNotification(win, missing);
}

// ng: split from MaybeShowDefaultAppNotification so the bar can be shown
// without a real installation (-dbg-control TestDefaultAppNotif)
void ShowDefaultAppNotification(MainWindow* win, const StrVec& missing) {
    if (len(missing) == 0) {
        RemoveNotificationsForGroup(win, kNotifDefaultApp);
        return;
    }

    // "SumatraPDF is no longer the default app for opening [pdf](CmdFixDefaultApp .pdf), ..."
    str::Builder sb;
    sb.Append(StrL("SumatraPDF is no longer the default app for opening "));
    int nShow = std::min(len(missing), kMaxDefaultAppLinks);
    for (int i = 0; i < nShow; i++) {
        if (i > 0) {
            sb.Append(StrL(", "));
        }
        Str ext = missing[i]; // ".pdf"
        // link text without the leading dot: "pdf"
        Str label = (len(ext) > 0 && ext.s[0] == '.') ? Str(ext.s + 1, ext.len - 1) : ext;
        sb.Append(fmt("[%s](CmdFixDefaultApp %s)", label, ext));
    }
    if (len(missing) > nShow) {
        sb.Append(fmt(" and %d more", len(missing) - nShow));
    }
    sb.Append(StrL(". Click a link to fix."));

    NotificationCreateArgs args;
    args.win = win;
    args.msg = ToStrTemp(sb);
    args.timeoutMs = kNotifNoTimeout;
    args.groupId = kNotifDefaultApp;
    args.corner = NotifCorner::BottomBar;
    ShowNotification(args);
}
#endif

// a warning about the document that just loaded: bottom-right, small margins,
// 16s timeout, shown only while `tab` is current
static void ShowLoadWarning(MainWindow* win, WindowTab* tab, Kind groupId, Str msg, bool plainText) {
    NotificationCreateArgs nargs;
    nargs.win = win;
    nargs.warning = true;
    nargs.timeoutMs = 16 * 1000; // auto-dismiss after 16 seconds
    nargs.groupId = groupId;
    nargs.msg = msg;
    nargs.plainText = plainText;
    // Bind to the tab that just loaded (not whatever is current after a
    // later multi-file finish steals the UI).
    nargs.tab = tab;
    nargs.corner = NotifCorner::BottomRight;
    nargs.xMargin = 2;
    nargs.yMargin = 2;
    ShowNotification(nargs);
}

// orig's LoadDocumentFinish: what the user should know about the document
// the "Errors in document" notification is up (kNotifDocErrors is per file)
bool IsDocErrorsNotifShown(MainWindow* win) {
    return GetNotificationForGroup(win, kNotifDocErrors) != nullptr;
}

static void ShowLoadWarnings(MainWindow* win, WindowTab* tab) {
    if (!win->IsDocLoaded()) {
        return;
    }
    TempStr unsupported = win->ctrl->GetPropertyTemp(DocProp::UnsupportedFeatures);
    if (unsupported) {
        Str s = Tr("%s not supported");
        // `unsupported` is a document property
        ShowLoadWarning(win, tab, kNotifPersistentWarning, fmt(s.s, unsupported), true);
    }

    // if the document had parsing errors (the same condition that adds "Show
    // Errors" to the context menu), surface it with a notification whose
    // "Errors" link opens the Show Errors dialog
    DisplayModel* dmErr = win->AsFixed();
    EngineBase* engineErr = dmErr ? dmErr->GetEngine() : nullptr;
    // ShowDocumentErrors = false keeps quiet; Show Errors is still in the menu (#6558)
    if (engineErr && engineErr->HasErrors() && gSettings->showDocumentErrors) {
        TempStr msg = fmt("[%s](CmdShowErrors) %s", Tr("Errors"), Tr("in document"));
        ShowLoadWarning(win, tab, kNotifDocErrors, msg, false);
    }

    // EBookUI.FontName names a font we can't load, so the ebook silently
    // rendered in the default font. Say so, otherwise the setting looks like
    // it does nothing (issue #4600)
    Str missingFont = EngineEbookFontUnavailable(engineErr);
    if (missingFont) {
        Str s = Tr("Font \"%s\" not found, using the default font");
        // the font name comes from the settings file
        ShowLoadWarning(win, tab, kNotifPersistentWarning, fmt(s.s, missingFont), true);
    }
}

// orig's OnFrameKeyEsc: Esc dismisses one group of tips at a time
bool DismissNotificationsOnEsc(MainWindow* win) {
    if (RemoveNotificationsForGroup(win, kNotifPersistentWarning)) {
        return true;
    }
    if (RemoveNotificationsForGroup(win, kNotifPageInfo)) {
        win->pageInfoWanted = false;
        return true;
    }
    if (RemoveNotificationsForGroup(win, kNotifCursorPos)) {
        return true;
    }
    return RemoveNotificationsForGroup(win, kNotifZoomOrView);
}

// Keys and wheels the browser page handles itself. Anything else stays with
// the frame (accelerators, find, and so on).
static bool BrowserNavMsg(UINT msg, WPARAM wp) {
#if OS_WIN
    if (msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) {
        return true;
    }
    if (msg != WM_KEYDOWN && msg != WM_KEYUP) {
        return false;
    }
    switch ((int)wp) {
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_MULTIPLY:
        case VK_DIVIDE:
            return true;
    }
#else
    (void)msg;
    (void)wp;
#endif
    return false;
}

// A wheel or an arrow key over CHM or markdown arrives at the frame. The page
// scrolls from script; the host window does not.
bool ForwardBrowserMsg(MainWindow* win, UINT msg, WPARAM wp, LPARAM lp) {
    if (!win || !BrowserNavMsg(msg, wp)) {
        return false;
    }
    BrowserDocController* doc = win->AsBrowser();
    if (!doc) {
        return false;
    }
    // ng: Markdown is elements in the frame, which gpui and the shell scroll
    if (BrowserViewIsMarkdown(doc->docView)) {
        return false;
    }
    doc->PassUIMsg(msg, wp, lp);
    return true;
}

// orig's MaybeTranslateAccelerator: in a CHM / markdown / HTML tab the arrows,
// Home/End and PageUp/PageDown scroll the page instead of running their
// page-flip accelerators (#6419). On Windows a web view gets there via
// ForwardBrowserMsg.
bool ScrollBrowserDocKey(MainWindow* win, int vk) {
    switch (vk) {
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
            break;
        default:
            return false;
    }
    BrowserDocController* doc = win ? win->AsBrowser() : nullptr;
    // no browser view (none on this system): the keys keep their commands
    if (!doc || !doc->docView) {
        return false;
    }
    BrowserViewScrollKey(doc->docView, vk);
    return true;
}

// A tab for fullPath without a document: the canvas shows the load error
// (Error) or "Loading ..." (Loading). Page number stays 0.
static WindowTab* ShowDocumentlessTab(MainWindow* win, Str fullPath, LoadReuse reuse, WindowTab::LoadState state) {
    WindowTab* tab = nullptr;
    if (reuse == LoadReuse::CurrentTab) {
        tab = win->CurrentTab();
        if (tab && tab->IsNonDocumentTab()) {
            tab = nullptr;
        }
    }
    if (!tab) {
        tab = HomeTabToReuse(win);
    }
    if (tab) {
        HideFindBar(win);
        HideSelectionToolbar(win);
        bool hadReading = GetReadAloudSourceTab() == tab || CanContinueReadAloud(tab);
        ResetReadAloudStateForTab(tab);
        if (hadReading) {
            ShowTemporaryNotification(win, Tr("Reading stopped"), 2000);
        }
        ReadingAutoScrollHideBar(win);
        ReadingBarCancelDrag(win);
        DeleteOldSelectionInfo(win, true);
        if (!str::EqI(tab->filePath, fullPath)) {
            MarkTabDocumentClosed(tab);
        }
        DocController* prev = tab->ctrl;
        if (!str::EqI(tab->filePath, fullPath)) {
            RefreshThumbnailOnClose(prev, tab->skipHistory);
        }
        tab->ctrl = nullptr;
        win->ctrl = nullptr;
        win->currentTabTemp = nullptr;
        DeleteControllerAsync(prev);
        tab->SetFilePath(fullPath);
        tab->everPaintedPage = false;
        tab->loadState = state;
        win->currentTabTemp = tab;
    } else {
        SaveCurrentWindowTab(win);
        tab = new WindowTab(win);
        tab->SetFilePath(fullPath);
        tab->loadState = state;
        AddTabToWindow(win, tab);
        win->currentTabTemp = tab;
    }
    win->ctrl = nullptr;
    win->currPageNo = 0;
    ClearTocBox(win);
    InvalidateFindForDocumentChange(win);
    AnnotFilterTabChanged(win);
    UpdateWindowTitle(win);
    RebuildMenuBar(win);
    TabsUIOnTabsChanged(win);
    AppShellInvalidate(win);
    return tab;
}

// A failed open still gets a tab: the canvas shows the error, and the file
// stays available to "show in folder" (issue #3595).
static void ShowLoadErrorTab(MainWindow* win, Str fullPath, LoadReuse reuse) {
    ShowDocumentlessTab(win, fullPath, reuse, WindowTab::LoadState::Error);
}

// ng: orig's LoadDocumentFinish, the half that puts the remembered FileState
// back on screen. What it drops is the window placement (gpui cannot move a
// window), the UIA notification and the browser-hosted (chm / markdown)
// branch, which has no scroll position to restore yet (step 11).
static MainWindow* LoadDocumentNow(MainWindow* win, Str path, LoadPrefs prefs, LoadReuse reuse) {
    if (gCrashOnOpen) {
        log(StrL("LoadDocument: about to call CrashMe()\n"));
        CrashMe();
    }
    if (!win || len(path) == 0) {
        return nullptr;
    }
    auto timeStart = TimeGet();
    TempStr fullPath = path::NormalizeTemp(path);
#if !OS_WASM
    // TemporaryFileAutoMove: open the copy in TemporaryFileDestDir (#6437)
    TempStr permanent = MaybeAutoCopyTemporaryFile(fullPath);
    if (len(permanent) > 0) {
        fullPath = permanent;
    }
#endif
    SumatraPasswordUI pwdUI;
    DocController* ctrl = CreateControllerForFile(win, fullPath, &pwdUI);
    if (!ctrl) {
        // ng: the engine asked for a password and had none left to try. orig
        // shows the dialog from inside the load; here the dialog answers later
        // and the load is run again with what the user typed
        if (pwdUI.needsPassword) {
            AskForPasswordAndLoad(win, fullPath, prefs, reuse);
            return nullptr;
        }
        if (pwdUI.needsCaj2pdfConsent) {
            AskForCaj2pdfAndLoad(win, fullPath, prefs, reuse);
            return nullptr;
        }
        ShowWarningNotification(win, LoadErrorMsgTemp(fullPath), kNotif5SecsTimeOut);
        ShowLoadErrorTab(win, fullPath, reuse);
        return nullptr;
    }
    return LoadDocumentFinish(win, fullPath, ctrl, prefs, reuse, timeStart);
}

// -dbg-control TestLoadDelay: makes opening a document as slow as a sleeping drive
AtomicInt gTestLoadDelayMs = 0;

static void MaybeTestLoadDelay() {
    int delayMs = AtomicIntGet(&gTestLoadDelayMs);
    if (delayMs > 0) {
        SleepInMs(delayMs);
    }
}

MainWindow* LoadDocument(MainWindow* win, Str path, LoadPrefs prefs, LoadReuse reuse) {
    MaybeTestLoadDelay();
    return LoadDocumentNow(win, path, prefs, reuse);
}

// orig's StartLoadDocument for a lazy tab or an open: the slow part (waking
// the drive, parsing the file) runs on a thread so the UI stays usable
struct LazyTabLoad {
    WindowTab* tab = nullptr;
    Str path;
    FileEBookUI* fileEBookUI = nullptr;
    float ebookLayoutAspect = 0;
    bool chmInFixedUI = false;
    // browser-view and chm documents only get the drive woken up here
    bool createEngine = false;
    // an open (StartLoadDocument) rather than a restored session tab
    bool isOpen = false;
    LoadPrefs prefs = LoadPrefs::DontSave;
    // an open's result: false when it failed or was superseded
    Func1<bool> onFinished;
    TimeStamp timeStart;
    EngineBase* engine = nullptr;
    ~LazyTabLoad() {
        str::Free(path);
        DeleteFileEBookUI(fileEBookUI);
        SafeEngineRelease(&engine);
    }
};

// at most this many documents load at once (e.g. many files dropped together)
constexpr int kMaxLoadThreads = 4;
static int gLoadThreadsActive = 0;
static Vec<LazyTabLoad*> gLoadQueue;

static void LazyTabLoadThread(LazyTabLoad* d);

static void StartOrQueueLoadThread(LazyTabLoad* d) {
    if (gLoadThreadsActive >= kMaxLoadThreads) {
        VecAppend(gLoadQueue, d);
        return;
    }
    gLoadThreadsActive++;
    RunAsync(MkFunc0<LazyTabLoad>(LazyTabLoadThread, d), StrL("LazyTabLoad"));
}

// the UI-thread half of an open: the engine goes on screen in the loading tab.
// Without one (password, CAJ consent, failure) the regular load runs, quickly
// now that the drive is awake, and asks or shows the error.
static bool FinishOpenLoad(LazyTabLoad* d) {
    WindowTab* tab = d->tab;
    MainWindow* win = tab->win;
    TempStr path = str::DupTemp(tab->filePath);
    DocController* ctrl = DisplayModel::Create(d->engine, win->cbHandler);
    d->engine = nullptr;
    if (!ctrl) {
        // a password dialog shows over the error, which stays if it's cancelled
        tab->loadState = WindowTab::LoadState::Error;
        return LoadDocumentNow(win, path, d->prefs, LoadReuse::CurrentTab) != nullptr;
    }
    return LoadDocumentFinish(win, path, ctrl, d->prefs, LoadReuse::CurrentTab, d->timeStart) != nullptr;
}

static void LazyTabLoadDone(LazyTabLoad* d) {
    AutoDelete delData(d);
    gLoadThreadsActive--;
    if (len(gLoadQueue) > 0) {
        StartOrQueueLoadThread(VecPopAt(gLoadQueue, 0));
    }
    WindowTab* tab = d->tab;
    MainWindow* win = FindMainWindowByTab(tab);
    if (!win || !IsMainWindowValidAndNotClosing(win)) {
        d->onFinished.Call(false);
        return;
    }
    if (tab->loadState != WindowTab::LoadState::Loading || !str::Eq(tab->filePath, d->path)) {
        d->onFinished.Call(false);
        return;
    }
    tab->loadCopyBytesCopied = -1;
    tab->loadCopyBytesTotal = 0;
    tab->loadStartedAt = 0;
    if (!IsCurrentTab(win, tab)) {
        // loads again when selected, quickly now that the drive is awake
        tab->loadState = d->isOpen ? WindowTab::LoadState::LoadedPending : WindowTab::LoadState::None;
        d->onFinished.Call(true);
        return;
    }
    if (d->isOpen) {
        bool ok = FinishOpenLoad(d);
        d->onFinished.Call(ok);
        return;
    }
    EngineBase* engine = d->engine;
    d->engine = nullptr;
    // done loading: ReloadDocument skips a tab that is still loading
    tab->loadState = WindowTab::LoadState::None;
    FinishLazyTabLoad(tab, engine);
}

// network-drive cbx cache copy progress, painted on the loading tab
struct LoadCopyProgress {
    WindowTab* tab = nullptr;
    i64 bytesCopied = 0;
    i64 bytesTotal = 0;
};

static void UpdateLoadCopyProgress(LoadCopyProgress* p) {
    AutoDelete delProgress(p);
    WindowTab* tab = p->tab;
    MainWindow* win = FindMainWindowByTab(tab);
    if (!win || tab->loadState != WindowTab::LoadState::Loading) {
        return;
    }
    tab->loadCopyBytesCopied = p->bytesCopied;
    tab->loadCopyBytesTotal = p->bytesTotal;
    if (IsCurrentTab(win, tab)) {
        AppShellInvalidate(win);
    }
}

// on the load thread: d->tab is only handed to the UI thread, which checks it
static void OnLoadCopyProgress(LazyTabLoad* d, file::CopyProgress* cp) {
    auto* p = new LoadCopyProgress;
    p->tab = d->tab;
    p->bytesCopied = cp->bytesCopied;
    p->bytesTotal = cp->bytesTotal;
    uitask::Post(MkFunc0<LoadCopyProgress>(UpdateLoadCopyProgress, p), "LoadCopyProgress");
    // TestLoadDelay holds the copy while set, so a test sees its progress
    while (AtomicIntGet(&gTestLoadDelayMs) > 0) {
        SleepInMs(20);
    }
}

static void LazyTabLoadThread(LazyTabLoad* d) {
    MaybeTestLoadDelay();
    if (d->createEngine && DocumentPathExists(d->path)) {
        SetLoadThreadFileEBookUI(d->fileEBookUI);
        float prevAspect = EngineMupdfSetEbookLayoutAspect(d->ebookLayoutAspect);
        auto copyProgress = MkFunc1<LazyTabLoad, file::CopyProgress*>(OnLoadCopyProgress, d);
        // no password prompt off the UI thread: FinishLazyTabLoad's regular
        // load asks for it
        d->engine = CreateEngineFromFile(d->path, nullptr, d->chmInFixedUI, copyProgress);
        EngineMupdfSetEbookLayoutAspect(prevAspect);
        SetLoadThreadFileEBookUI(nullptr);
        if (d->engine && d->engine->pageCount <= 0) {
            SafeEngineRelease(&d->engine);
        }
    } else {
        DocumentPathExists(d->path);
    }
    uitask::Post(MkFunc0<LazyTabLoad>(LazyTabLoadDone, d), "LazyTabLoadDone");
}

static LazyTabLoad* NewTabLoad(WindowTab* tab) {
    MainWindow* win = tab->win;
    auto* d = new LazyTabLoad;
    d->tab = tab;
    d->path = str::Dup(tab->filePath);
    d->timeStart = TimeGet();
    FileType kind = GuessFileTypeFromName(d->path);
    d->chmInFixedUI = gSettings->chmUI.useFixedPageUI || !BrowserViewAvailable();
    bool chmInBrowser = !d->chmInFixedUI && ChmModel::IsSupportedFileType(kind);
    bool mdInBrowser = CanUseBrowserView(kind);
    d->createEngine = !chmInBrowser && !mdInBrowser;
    d->ebookLayoutAspect = EbookLayoutAspectForLoad(win, d->path);
    d->fileEBookUI = CopyFileEBookUI(GetFileEBookUI(d->path));
    tab->loadStartedAt = GetTickCount64();
    tab->loadState = WindowTab::LoadState::Loading;
    tab->loadCopyBytesCopied = -1;
    tab->loadCopyBytesTotal = 0;
    AppShellInvalidate(win);
    return d;
}

void StartLazyTabLoad(WindowTab* tab) {
    StartOrQueueLoadThread(NewTabLoad(tab));
}

// orig's StartLoadDocument: the tab shows "Loading ..." while the engine is
// created on a thread, so a sleeping drive doesn't freeze the UI. Returns the
// tab that gets the document. onFinished gets whether it loaded. Wasm has no
// threads and loads right away.
WindowTab* StartLoadDocument(MainWindow* win, Str path, LoadPrefs prefs, LoadReuse reuse,
                             const Func1<bool>& onFinished) {
    if (gCrashOnOpen) {
        log(StrL("StartLoadDocument: about to call CrashMe()\n"));
        CrashMe();
    }
    if (!win || len(path) == 0) {
        onFinished.Call(false);
        return nullptr;
    }
#if OS_WASM
    bool ok = LoadDocument(win, path, prefs, reuse) != nullptr;
    WindowTab* res = ok ? win->CurrentTab() : nullptr;
    onFinished.Call(ok);
    return res;
#else
    TempStr fullPath = path::NormalizeTemp(path);
    // TemporaryFileAutoMove: open the copy in TemporaryFileDestDir (#6437)
    TempStr permanent = MaybeAutoCopyTemporaryFile(fullPath);
    if (len(permanent) > 0) {
        fullPath = permanent;
    }
    WindowTab* tab = ShowDocumentlessTab(win, fullPath, reuse, WindowTab::LoadState::Loading);
    LazyTabLoad* d = NewTabLoad(tab);
    d->isOpen = true;
    d->prefs = prefs;
    d->onFinished = onFinished;
    StartOrQueueLoadThread(d);
    return tab;
#endif
}

// an open that finished while another tab was current loads again when its
// tab is selected
void LoadPendingTab(WindowTab* tab) {
    if (!tab || tab->ctrl || tab->loadState != WindowTab::LoadState::LoadedPending) {
        return;
    }
    MainWindow* win = tab->win;
    if (!IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab)) {
        return;
    }
    StartLoadDocument(win, str::DupTemp(tab->filePath), LoadPrefs::Save, LoadReuse::CurrentTab);
}

// LoadDocument into the current tab with an engine a lazy tab's background
// load created
void LoadDocumentWithEngine(MainWindow* win, Str path, EngineBase* engine, LoadPrefs prefs, LoadReuse reuse) {
    auto timeStart = TimeGet();
    DocController* ctrl = DisplayModel::Create(engine, win->cbHandler);
    LoadDocumentFinish(win, path, ctrl, prefs, reuse, timeStart);
}

static void MaybeShowTemporaryFileNotification(MainWindow* win, WindowTab* tab);

// ShowThumbnailsIfNoToc: a document without bookmarks opens with page
// thumbnails in the sidebar's top panel instead of no sidebar (#6407).
// Bookmarks still being generated from headings count as bookmarks
static bool OpensWithThumbnails(MainWindow* win, WindowTab* tab) {
    if (!gSettings->showThumbnailsIfNoToc || !tab || win->InPresentation()) {
        return false;
    }
    // a top panel the user switched to favorites or thumbnails keeps that
    if (tab->sidebarContent != SidebarContent::Bookmarks) {
        return false;
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm || dm->PageCount() < 2 || EngineMupdfHeadingTocPending(dm->GetEngine())) {
        return false;
    }
    return !win->ctrl->HasToc();
}

// Puts a freshly created controller on screen.
static MainWindow* LoadDocumentFinish(MainWindow* win, Str fullPath, DocController* ctrl, LoadPrefs prefs,
                                      LoadReuse reuse, TimeStamp timeStart) {
    // ng: orig's ReplaceDocumentInCurrentTab, reduced to what a reload and
    // next / prev file in folder need: the tab keeps its identity, its
    // controller is swapped
    WindowTab* reuseTab = win->CurrentTab();
    bool replaceDoc = reuse == LoadReuse::CurrentTab && reuseTab && !reuseTab->IsNonDocumentTab();
    bool reloading = gSettings->showAnnotationWindowOnOpen && replaceDoc && reuseTab->IsDocLoaded() &&
                     path::IsSame(reuseTab->filePath, fullPath);
    if (replaceDoc || HomeTabToReuse(win)) {
        HideFindBar(win);
        HideSelectionToolbar(win);
        // orig's CloseDocumentInCurrentTab: the document the session reads is
        // about to be replaced
        bool hadReading = GetReadAloudSourceTab() == reuseTab || CanContinueReadAloud(reuseTab);
        ResetReadAloudStateForTab(reuseTab);
        if (hadReading) {
            ShowTemporaryNotification(win, Tr("Reading stopped"), 2000);
        }
        ReadingAutoScrollHideBar(win);
        ReadingBarCancelDrag(win);
        DeleteOldSelectionInfo(win, true);
        if (!str::EqI(reuseTab->filePath, fullPath)) {
            MarkTabDocumentClosed(reuseTab);
        }
        DocController* prev = reuseTab->ctrl;
        if (!str::EqI(reuseTab->filePath, fullPath)) {
            RefreshThumbnailOnClose(prev, reuseTab->skipHistory);
        }
        reuseTab->ctrl = nullptr;
        win->ctrl = nullptr;
        win->currentTabTemp = nullptr;
        DeleteControllerAsync(prev);
        reuseTab->SetFilePath(fullPath);
        delete reuseTab->ocrBatchReport;
        reuseTab->ocrBatchReport = nullptr;
        VecReset(reuseTab->autoOcrAttempted);
        reuseTab->ctrl = ctrl;
        // a Discard answered for the previous document doesn't cover this one
        reuseTab->askedToSaveAnnotations = false;
        reuseTab->everPaintedPage = false;
        reuseTab->loadState = WindowTab::LoadState::None;
        win->currentTabTemp = reuseTab;
        win->ctrl = ctrl;
        win->lastViewPortSize = Size{};
    } else {
        auto* tab = new WindowTab(win);
        tab->SetFilePath(fullPath);
        tab->ctrl = ctrl;
        SaveCurrentWindowTab(win);
        AddTabToWindow(win, tab);
        win->currentTabTemp = tab;
        win->ctrl = ctrl;
    }
    PdfScriptEventsDocShown(win);
    WindowTab* tab = win->CurrentTab();
    // the previous document's bookmarks and find state; both must run after
    // win->ctrl points at the new one
    ClearTocBox(win);
    InvalidateFindForDocumentChange(win);
    AnnotFilterTabChanged(win);

    // Never load settings from a preexisting state if the user doesn't wish to
    FileState* fs = nullptr;
    if (gSettings->rememberStatePerDocument) {
        fs = FileHistoryFindByPath(fullPath);
    }
    if (fs && fs->useDefaultState) {
        fs = nullptr;
    }

    DisplayMode displayMode = gSettings->defaultDisplayModeEnum;
    float zoomVirtual = gSettings->defaultZoomFloat;
    ScrollState ss(1, -1, -1);
    int rotation = 0;
    DisplayModel* dmForToc = ctrl ? ctrl->AsFixed() : nullptr;
    bool showToc = showTocByDefault(fullPath, dmForToc ? dmForToc->GetEngine() : nullptr);

    if (fs) {
        // resolved to a real Location once win->ctrl exists, below
        ss.page = ParseStoredPagePos(fs->pageNo).pageNo;
        displayMode = DisplayModeFromString(fs->displayMode, DisplayMode::Automatic);
        showToc = fs->showToc || gSettings->alwaysShowSidebar;
        tab->sidebarContent = SidebarContentFromStr(fs->sidebarView, SidebarContent::Bookmarks);
        ParsedColor* bgParsed = GetPrefsColor(fs->bgCol);
        if (bgParsed->parsedOk) {
            tab->bgColor = bgParsed->col;
            tab->bgColorCheckered = (bgParsed->col == kColorUnset);
        }
        ParsedColor* tabColParsed = GetPrefsColor(fs->tabCol);
        if (tabColParsed->parsedOk) {
            tab->tabColor = tabColParsed->col;
        }
    }

    DisplayModel* dm = ctrl->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (engine) {
        engine->hideAnnotations = tab->hideAnnotations;
        float imageZoom = gSettings->imageUI.defaultZoomFloat;
        if (engine->kind == kindEngineImage && imageZoom != 0) {
            zoomVirtual = imageZoom;
        }
        // first open: EbookUI / ComicBookUI DefaultDisplayMode override the
        // global default when set. Remembered FileState wins.
        if (!fs) {
            displayMode = DisplayModeForNewDocument(fullPath, engine);
            zoomVirtual = ZoomForNewDocument(fullPath, engine, zoomVirtual);
            if (ShouldUsePageAspect(fullPath)) {
                ApplyPageAspect(engine, &displayMode, &zoomVirtual);
            }
        }
        // First open without per-file remembered state: honor PDF Catalog
        // /OpenAction when it is a safe internal GoTo (issue #1631)
        if (!fs && ss.page == 1) {
            int openPage = engine->GetOpenActionPageNo();
            if (openPage >= 1) {
                ss.page = openPage;
            }
        }
    }

    if (dm) {
        // ng: gpui lays out in 96-dpi dips and scales the frame itself, so the
        // document model works in dips too
        dm->SetUiDpi(96);
        dm->SetFacingStepOne(fs ? fs->facingStepOne : gSettings->defaultFacingStepOne);
        if (fs) {
            dm->SetUniformPageWidth(fs->uniformPageWidth);
            // headers first: it implies top and bottom and starts the one scan that is needed
            dm->SetTrimHeadersFooters(fs->trimHeadersFooters);
            dm->SetTrimTopBottom(fs->trimTopBottom);
            dm->SetTrimEmptyMargins(fs->trimEmptyMargins);
            dm->SetManualTrim(fs->trimTop, fs->trimBottom);
            dm->SetUserCrop(fs->userCrop);
            dm->SetAutoScrollSpeed(fs->readingAutoScrollSpeed);
            dm->SetReadColumns(fs->readColumns);
            dm->SetFreePan(fs->freePan);
            dm->SetColumns(fs->columns);
            dm->SetAutomaticColumns(fs->automaticColumns);
            dm->SetMirror(fs->mirror);
            dm->SetPageAdjust(fs->brightness, fs->contrast);
            EngineMupdfSetLayerStates(dm->GetEngine(), fs->layerStates);
            // migrate in place only: a SaveSettings() here would rebuild
            // gInitialSessionData and free a TabState a restored tab borrows
            MigrateFileStatePagePos(ctrl, fs);
            StoredPagePos pos = ParseStoredPagePos(fs->pageNo);
            ss.page = PageNoFromStoredPagePos(ctrl, fs->pageNo);
            if (pos.bookmark) {
                ss.loc = ctrl->LocationFromPageNo(ss.page);
            }
        }
        if (engine && engine->HasChapters()) {
            int chapter = ss.loc.IsValid() ? ss.loc.chapter : 1;
            if (!engine->IsChapterLaidOut(chapter)) {
                engine->ChapterPageCount(chapter);
            }
        }
        // orig hands CustomScreenDPI (device pixels per inch) to the model in
        // place of the dpi Windows reports. ng: the model works in dips, which
        // gpui scales by the window's dpi, so the value is converted to them
        int dpi = 96;
        if (gSettings->customScreenDPI > 0) {
            // <= 0 means "not set" (users have been seen setting it to -1)
#if OS_LINUX
            // X11 frame geometry is already in DIPs. Convert only an explicit
            // physical DPI, using the scale that was applied at startup.
            dpi = std::max(1, (int)round(gSettings->customScreenDPI / (double)gp::WindowScaleFactor(win->gpuiWin)));
#else
            int winDpi = std::max(AppShellWindowDpi(win), 1);
            dpi = (gSettings->customScreenDPI * 96 + winDpi / 2) / winDpi;
#endif
        }
        dm->SetInitialViewSettings(displayMode, ss.page, win->GetViewPortSize(), dpi);
        // SetInitialViewSettings() has just taken the direction from the
        // engine. A document that states its own keeps it: a remembered
        // `false` is indistinguishable from "never chosen".
        bool declared = engine->preferredLayout.r2lDeclared;
        if (fs && (fs->displayR2L || !declared)) {
            dm->SetDisplayR2L(fs->displayR2L);
        } else if (!fs && !declared) {
            dm->SetDisplayR2L(gSettings->comicBookUI.cbxMangaMode);
        }
    } else {
        ctrl->SetViewPortSize(win->GetViewPortSize());
    }

    if (fs) {
        zoomVirtual = ZoomFromString(fs->zoom, kZoomFitPage);
        if (ctrl->ValidPageNo(ss.page)) {
            if (kZoomFitContent != zoomVirtual && kZoomFitVisible != zoomVirtual) {
                ss.x = fs->scrollPos.x;
                ss.y = fs->scrollPos.y;
            }
            // else let Relayout() scroll to fit the page (again)
        } else if (ctrl->PageCount() > 0) {
            ss.page = limitValue(ss.page, 1, ctrl->PageCount());
        }
        rotation = fs->rotation;
        tab->tocState = *fs->tocState;
    }

    if (dm) {
        dm->Relayout(zoomVirtual, rotation);
        if (fs && len(fs->splitView)) {
            dm->RestoreSplit(fs->splitView);
            RefreshSplit(win);
        }
        // canvas not sized yet: the first real layout applies this (orig does the same)
        if (dm->pendingRelayout) {
            dm->pendingScroll = ss;
            dm->hasPendingScroll = true;
        } else {
            dm->SetScrollState(ss);
        }
        // the canvas may still be 0x0; AppShell starts the count once it has a size
        win->chapterLayoutStarted = false;
    } else if (ctrl->PageCount() > 0) {
        ctrl->SetZoomVirtual(zoomVirtual, nullptr);
        ChmModel* chm = ctrl->AsChm();
        if (ctrl->AsMarkdown()) {
            // Markdown treats each .md in the directory as a "page". Opening
            // a specific file always starts on that file: FileState page /
            // scroll would jump to whichever .md was last viewed in the
            // folder. CHM still restores.
            int page = ctrl->CurrentPageNo();
            if (page < 1 || page > ctrl->PageCount()) {
                page = 1;
            }
            // same file (reload, session restore): keep its scroll position
            bool hasScroll = fs && (fs->scrollPos.x > 0 || fs->scrollPos.y > 0);
            if (hasScroll && path::IsSame(fs->filePath, ctrl->GetFilePath())) {
                RectF r(fs->scrollPos.x, fs->scrollPos.y, 0, 0);
                ctrl->AsMarkdown()->ScrollTo(page, r, kInvalidZoom);
            } else {
                ctrl->GoToPage(page, false);
            }
        } else if (chm && fs) {
            RectF r(fs->scrollPos.x, fs->scrollPos.y, 0, 0);
            chm->ScrollTo(limitValue(ss.page, 1, ctrl->PageCount()), r, kInvalidZoom);
        } else {
            ctrl->GoToPage(limitValue(ss.page, 1, ctrl->PageCount()), false);
        }
    }

    // a reuse load skipped CloseDocumentInCurrentTab, so the previous
    // document's watcher can still be set; always drop it before re-subscribing
    WatchTabFile(tab);

    if (SettingsRememberOpenedFiles() && !tab->skipHistory) {
        FileState* loaded = FileHistoryMarkFileLoaded(fullPath);
        if (gSettings->showStartPage) {
            CreateThumbnailForFile(win, loaded);
        }
    }

    // Add the file also to Windows' recently used documents (this doesn't
    // happen automatically on drag&drop, reopening from history, etc.)
    if (CanAccessDisk() && !gPluginMode && !IsStressTesting() && !tab->skipHistory) {
#if OS_WIN
        // ng: an automated run must not fill the user's real jump list
        if (gFlags && gFlags->forTesting) {
            logf("AddPathToRecentDocs: skipped for '%s' (-for-testing)\n", fullPath);
        } else {
            AddPathToRecentDocs(fullPath);
        }
#endif

        // Remove Zone.Identifier (Mark of the Web) so that Windows Explorer
        // will show previews/thumbnails for this file without security warnings
        file::DeleteZoneIdentifier(fullPath);
    }
    // orig builds this as the file opens, so -forward-search can jump at once
    if (CanAccessDisk() && dm && tab->GetEngineType() == kindEngineMupdf) {
        Synchronizer::Create(fullPath, dm->GetEngine(), &dm->pdfSync);
    }

    logf("LoadDocument: %.2f ms, %d pages for '%s'\n", (float)TimeSinceInMs(timeStart), ctrl->PageCount(), fullPath);

    // as orig: a document loaded in presentation / F11 takes their layout
    if (win->InPresentation()) {
        ctrl->SetInPresentation(true);
    } else if (win->IsFullScreen() && dm) {
        dm->ApplyFullscreenDisplayMode(true);
    }
    win->currPageNo = ctrl->CurrentPageNo();
    if (win->InPresentation()) {
        // orig's LoadModelIntoTab: presentation mode has its own sidebar state
        showToc = tab->showTocPresentation;
    }
    if (OpensWithThumbnails(win, tab)) {
        tab->sidebarContent = SidebarContent::Thumbnails;
        showToc = true;
    }
    SetTocVisibility(win, showToc);
    MaybeShowTemporaryFileNotification(win, tab);
    CheckTabSignatures(tab);

    UpdateWindowTitle(win);
    RebuildMenuBar(win);
    TabsUIOnTabsChanged(win);
    // keep / restore the page-info tip after a load or reload (issue #4454)
    ShowPageInfoIfWanted(win);
    ShowLoadWarnings(win, tab);
#if OS_WASM
    // opening a file should leave the keyboard on the document, the way the
    // frame HWND has it. A click that opened the file focused a button instead.
    AppShellFocusFrame(win);
#endif
    if (prefs == LoadPrefs::Save) {
        ScheduleSaveSettings();
    }
    StartPendingSearch(win);
    FinishPendingSplit(tab);
    AppShellInvalidate(win);
    if (!reloading) {
        StartAutoOpenAnnotList(tab);
    }
    return win;
}

// orig's StartLoadDocuments: a file this window already shows is selected,
// not opened again; the rest are added in natural order and the first of
// them ends up the current tab
static void StartLoadDocuments(StrVec& paths, MainWindow* win, bool skipHistory) {
    StrVec pathsToLoad;
    for (Str path : paths) {
        MainWindow* existing = SettingsUseTabs() ? FindMainWindowByFile(path, true, win) : nullptr;
        if (existing) {
            // ng: opening a file whose tab shows the load error tries again
            if (!existing->IsDocLoaded()) {
                ReloadDocument(existing, false);
            }
            continue;
        }
        AppendIfNotExists(&pathsToLoad, path);
    }
    SortNatural(&pathsToLoad);
    for (Str path : pathsToLoad) {
        logf("StartLoadDocuments: '%s'\n", path);
        WindowTab* tab = StartLoadDocument(win, path);
        if (tab && skipHistory) {
            tab->skipHistory = true;
        }
    }
    if (len(pathsToLoad) > 1 && SettingsUseTabs() && IsMainWindowValidAndNotClosing(win)) {
        FindMainWindowByFile(pathsToLoad[0], true, win);
    }
}

void OpenDroppedFiles(MainWindow* win, const Str* paths, int n) {
    // orig doesn't register the canvas as a drop target then
    if (!CanAccessDisk() || gPluginMode) {
        return;
    }
    StrVec pathsToLoad;
    for (int i = 0; i < n; i++) {
        pathsToLoad.Append(paths[i]);
    }
    StartLoadDocuments(pathsToLoad, win, false);
}

// --- more than one window ---------------------------------------------------

struct PlaceWindowArgs {
    MainWindow* win = nullptr;
    Rect pos;
    bool maximize = false;
};

static void PlaceWindowDeferred(PlaceWindowArgs* args) {
    AutoDelete delArgs(args);
    if (!IsMainWindowValidAndNotClosing(args->win) || args->win->isQuickLook) {
        return;
    }
    AppShellPlaceWindow(args->win, args->pos, args->maximize);
}

// ng: moving a frame makes gpui render it at once, and a render resets the
// temp arena; a caller that still holds a TempStr (a path it is about to
// load) gets the move after it has returned to the message loop
void PlaceMainWindowLater(MainWindow* win, Rect pos, bool maximize) {
    auto* args = new PlaceWindowArgs{win, pos, maximize};
    uitask::Post(MkFunc0(PlaceWindowDeferred, args), "PlaceWindow");
}

constexpr int kMinRememberedWinSize = 100;

// orig's CreateMainWindow + CreateAndShowMainWindow, the placement half: the
// frame goes where the session (`data`) or the settings remember it, kept on
// a screen, and is maximized if it was.
// ng: gpui opens a window at a size only, so this moves the frame it made
// (the native handle on Windows, gpui's frame bounds on macOS and Linux)
void PlaceMainWindow(MainWindow* win, SessionData* data, PlaceWindowWhen when) {
    if (!win || gPluginMode || win->isQuickLook) {
        return;
    }
    int windowState = data ? data->windowState : gSettings->windowState;
    Rect pos = data ? data->windowPos : gSettings->windowPos;
    // -window-pos wins over the remembered position and state, and skips the
    // per-window shift: a test asked for an exact rectangle
    bool fixedPos = !data && gFlags && !gFlags->windowPos.IsEmpty();
    if (fixedPos) {
        pos = gFlags->windowPos;
        windowState = WIN_STATE_NORMAL;
    }
    // a settings file from before the port could read a window's position has
    // x = y = 0 and the client size: such a window stays where gpui put it
    bool hasPos = fixedPos || (!pos.IsEmpty() && (pos.x != 0 || pos.y != 0));
#if OS_WIN
    if (!hasPos) {
        pos = {};
    } else if (data) {
        pos = ShiftRectToWorkArea(pos);
    } else {
        EnsureAreaVisibility(pos);
        if (!fixedPos) {
            // we don't want the windows to overlap so shift each window by a bit
            int nShift = std::max(len(gWindows) - 1, 0);
            pos.x += nShift * MulDiv(15, AppShellWindowDpi(win), 96);
        }
    }
#elif OS_WASM
    (void)hasPos;
    pos = {};
#else
    // ng: these never saved a position, so 0,0 is one too: placing the frame
    // there also sizes it, else the remembered frame size becomes the client
    // size and the window grows by its decorations each run
    hasPos = fixedPos || (pos.dx > kMinRememberedWinSize && pos.dy > kMinRememberedWinSize);
    if (!hasPos) {
        pos = {};
    } else {
        pos = AppShellShiftToWorkArea(pos, win, false);
        if (!data && !fixedPos) {
            // we don't want the windows to overlap so shift each window by a bit
            int nShift = std::max(len(gWindows) - 1, 0);
            pos.x += nShift * 15;
        }
    }
    // the frame moves later: ebook layout before that needs its client size
    AppShellExpectFrame(win, pos);
#endif
    bool maximize = windowState == WIN_STATE_MAXIMIZED;
    if (when == PlaceWindowWhen::Later) {
        PlaceMainWindowLater(win, pos, maximize);
        return;
    }
    AppShellPlaceWindow(win, pos, maximize);
}

constexpr int kDefaultWinDx = 1024;
constexpr int kDefaultWinDy = 768;

// The size a new frame opens at. -window-pos wins, as in PlaceMainWindow:
// off Windows nothing moves the frame later, so its size has to be right here.
static Size NewWindowSize(SessionData* data) {
    Rect pos = data ? data->windowPos : gSettings->windowPos;
    if (!data && gFlags && !gFlags->windowPos.IsEmpty()) {
        pos = gFlags->windowPos;
    }
    int dx = pos.dx > kMinRememberedWinSize ? pos.dx : kDefaultWinDx;
    int dy = pos.dy > kMinRememberedWinSize ? pos.dy : kDefaultWinDy;
    return Size(dx, dy);
}

// orig's CreateAndShowMainWindow
MainWindow* CreateAndShowMainWindow(SessionData* data) {
    Size size = NewWindowSize(data);
    MainWindow* win = AppShellCreateWindow(AppShellGetApp(), size.dx, size.dy);
    if (!win) {
        return nullptr;
    }
    // choosing where the page info bar goes is asking for it
    win->pageInfoWanted = GetPageInfoBarMode() != PageInfoBarMode::Notification;
    // a session window is made at startup, where nothing holds a temp string
    PlaceMainWindow(win, data, data ? PlaceWindowWhen::Now : PlaceWindowWhen::Later);
    if (data && data->sidebarDx > 0) {
        win->sidebarDx = data->sidebarDx;
    }
    SetTocVisibility(win, false);
    return win;
}

// orig's DuplicateTabInNewWindow: open the tab's document in a window of its
// own, at the state the tab is in. The tab itself stays where it is.
void DuplicateTabInNewWindow(WindowTab* tab) {
    if (!tab || tab->IsNonDocumentTab()) {
        return;
    }
    Str path = tab->filePath;
    if (len(path) == 0) {
        return;
    }
    TabState* state = NewTabStateFromTab(tab);
    MainWindow* newWin = CreateAndShowMainWindow(nullptr);
    if (!newWin) {
        DeleteTabState(state);
        return;
    }
    logf("DuplicateTabInNewWindow: '%s'\n", path);
    LoadDocument(newWin, path);
    if (state) {
        SetTabState(newWin->CurrentTab(), state);
        DeleteTabState(state);
    }
}

// Open the tab's document in a new tab of its window, at the same page.
// Loading the path alone opens it at page 1 (#6168).
void DuplicateTabInNewTab(WindowTab* tab) {
    if (!tab || tab->IsNonDocumentTab() || len(tab->filePath) == 0) {
        return;
    }
    MainWindow* win = tab->win;
    TabState* state = NewTabStateFromTab(tab);
    TempStr path = str::DupTemp(tab->filePath);
    bool loaded = LoadDocument(win, path);
    if (loaded && state) {
        SetTabState(win->CurrentTab(), state);
    }
    if (state) {
        DeleteTabState(state);
    }
    // like a browser, the duplicate goes right after its source (not at the
    // end of the strip) and into the source's tab group (#6708)
    WindowTab* dup = loaded ? win->CurrentTab() : nullptr;
    int from = dup ? win->GetTabIdx(dup) : -1;
    int srcIdx = win->GetTabIdx(tab);
    if (dup && dup != tab && from >= 0 && srcIdx >= 0) {
        StripGroupDropTab(win, from, srcIdx + 1, tab->stripGroupId);
    }
}

// --- next / prev file in folder ---------------------------------------------

static int gNextPrevDirScanGen = 0;
static void MaybeShowNextFileScrollHint(MainWindow* win);
static StrVec gFilesFailedToOpen;

void RemoveFailedFiles(StrVec& files) {
    for (Str s : gFilesFailedToOpen) {
        int idx = files.Find(s);
        if (idx >= 0) {
            files.RemoveAt(idx);
        }
    }
}

struct NextPrevDirScan {
    int gen = 0;
    Str dir; // owned
    StrVec extraFromHistory;
    StrVec files;
    ~NextPrevDirScan() { str::Free(dir); }
};

static void FinishNextPrevDirScan(NextPrevDirScan* r) {
    AutoDelete del(r);
    if (r->gen != gNextPrevDirScanGen) {
        return;
    }
    logf("NextPrevDirScan: %d files in '%s'\n", len(r->files), r->dir);
    StealStrVec(gNextPrevDirCache, r->files);
    RemoveFailedFiles(gNextPrevDirCache);
    gNextPrevDirReady = true;
    gNextPrevDirScanning = false;

    ReplayPendingNextPrevNav();

    // The folder scan started at the end of the document. Show the hint if still there.
    for (MainWindow* w : gWindows) {
        if (!IsMainWindowValidAndNotClosing(w) || !w->IsDocLoaded()) {
            continue;
        }
        WindowTab* tab = w->CurrentTab();
        if (!tab || len(tab->filePath) == 0 || !str::EqI(path::GetDirTemp(tab->filePath), gNextPrevDir)) {
            continue;
        }
        if (IsAtDocumentBottom(w)) {
            MaybeShowNextFileScrollHint(w);
        }
    }
}

static void NextPrevDirScanThread(NextPrevDirScan* req) {
    DirIter di{req->dir};
    for (DirIterEntry* de : di) {
        if (IsOpenableNextPrevFile(de->filePath)) {
            req->files.Append(de->filePath);
        }
    }
    for (int i = 0; i < len(req->extraFromHistory); i++) {
        AppendIfNotExists(&req->files, req->extraFromHistory[i]);
    }
    SortNatural(&req->files);
    uitask::Post(MkFunc0<NextPrevDirScan>(FinishNextPrevDirScan, req), "FinishNextPrevDirScan");
}

void StartNextPrevDirScan(Str dir) {
    gNextPrevDirScanGen++;
    gNextPrevDirReady = false;
    gNextPrevDirScanning = true;
    gNextPrevDirCache.Reset();
    str::ReplaceWithCopy(&gNextPrevDir, dir);

    auto* req = new NextPrevDirScan;
    req->gen = gNextPrevDirScanGen;
    req->dir = str::Dup(dir);
    CollectHistoryFilesInDir(dir, req->extraFromHistory);
    logf("NextPrevDirScan: start '%s'\n", dir);
    RunAsync(MkFunc0<NextPrevDirScan>(NextPrevDirScanThread, req), StrL("NextPrevDirScan"));
}

static void ShowNoFileToOpenNotif(MainWindow* win, bool forward) {
    NotificationCreateArgs nargs;
    nargs.win = win;
    nargs.timeoutMs = kNotifDefaultTimeOut;
    nargs.groupId = kNotifAdHoc;
    Str tip = forward ? Tr("Last file in folder.") : Tr("First file in folder.");
    nargs.msg = fmt("%s [%s](CmdNavigateFilesInFolder)", tip, Tr("Navigate"));
    ShowNotification(nargs);
}

static void MaybeShowNextFileScrollHint(MainWindow* win) {
    if (!gSettings->showFileNavigateHint) {
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded() || win->IsCurrentTabAbout()) {
        return;
    }
    if (!IsAtDocumentBottom(win)) {
        return;
    }
    int n = 0, m = 0;
    TempStr nextPath = PeekNextFileInFolderTemp(win, &n, &m);
    if (len(nextPath) == 0) {
        return;
    }
    TempStr name = path::GetBaseNameTemp(nextPath);
    // (Kbd/(Key/...)): key-cap of the bound shortcut; filename and "browse" open
    // the navigate-files dialog. The file name comes from the file system, so it
    // can't go through the markup parser (a "](CmdExec ...)" in it would break
    // out of the link and run a program - GHSA-2wv2-qm2f-vmxh). Build the spans
    // instead: only our markup is parsed and the name is added as a plain link
    auto* rich = new Vec<TipSpan>();
    TipSpansParse(*rich, fmt("(Kbd/(Key/CmdOpenNextFileInFolder)) %s ", Tr("open")));
    TipSpansAddLink(*rich, name, StrL("CmdOpenNextFileInFolder"));
    TipSpansParse(*rich, fmt(" \xc2\xb7 %d/%d \xc2\xb7 [%s](CmdNavigateFilesInFolder)", n, m, Tr("browse")));
    NotificationCreateArgs args;
    args.win = win;
    args.groupId = kNotifNextFileHint;
    args.corner = NotifCorner::BottomRight;
    args.timeoutMs = kNotifNoTimeout;
    args.tab = win->CurrentTab();
    args.richMsg = rich;
    args.onClosed = MkFunc1Void(OnNextFileHintClosed);
    // what NotificationGetMessageTemp reports
    args.msg = fmt("%s %s \xc2\xb7 %d/%d \xc2\xb7 %s", Tr("open"), name, n, m, Tr("browse"));
    ShowNotification(args);
}

// scroll-down at document end: show open-next-file tip; scroll-up: dismiss.
void OnDocumentVerticalScrollIntent(MainWindow* win, bool down) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // ng: orig calls this after each navigation command; here every one of them
    // already reports its intent through this
    ReadAloudOnUserViewChanged(win);
    if (!down) {
        DismissNextFileScrollHint(win);
        return;
    }
    MaybeShowNextFileScrollHint(win);
}

// toggle command states that need this app's UI (see ToggleCmdState)
bool AppToggleCmdState(MainWindow* win, int cmdId, bool& on) {
    switch (cmdId) {
#if OS_DARWIN
        case CmdToggleFullscreen:
            on = win->IsFullScreen() || AppShellIsNativeFullScreen(win);
            return true;
#endif
        case CmdToggleSidebar:
            on = IsSidebarVisible(win);
            return true;
        case CmdToggleBookmarks:
        case CmdToggleTableOfContents:
            on = SidebarContentVisible(win, SidebarContent::Bookmarks);
            return true;
        case CmdToggleThumbnails:
            on = SidebarContentVisible(win, SidebarContent::Thumbnails);
            return true;
        case CmdToggleLayers:
            on = SidebarContentVisible(win, SidebarContent::Layers);
            return true;
        case CmdFavoriteToggle:
            on = SidebarContentVisible(win, SidebarContent::Favorites);
            return true;
        case CmdToggleMenuBar:
            on = win->IsFullScreen() ? gSettings->fullscreen.showMenubar : win->isMenuBarVisible;
            return true;
        case CmdToggleImages:
            on = ShowImageOutlines();
            return true;
        case CmdToggleTransparencyGrid:
            on = ShowTransparencyGrid();
            return true;
        case CmdTogglePageGrid:
            on = ShowPageGrid();
            return true;
        case CmdToggleLaserPointer:
            on = IsLaserPointerActive();
            return true;
    }
    return false;
}

// --- the page-info tip, CmdTogglePageInfo (orig SumatraPDF.cpp) ------------

// Light separator between page-info values: space + U+00B7 MIDDLE DOT + space.

// Show or refresh the page-info tip when the user wants it and a document is
// loaded. CloseDocumentInCurrentTab / About / Favorites remove the
// notification; this restores it.
void ShowPageInfoIfWanted(MainWindow* win) {
    if (!win) {
        return;
    }
    if (GetPageInfoBarMode() != PageInfoBarMode::Notification) {
        PageInfoBarChanged(win);
        return;
    }
    if (!win->pageInfoWanted || !win->IsDocLoaded() || !win->ctrl) {
        // ng: orig drops the tip from CloseDocumentInCurrentTab, About and
        // Favorites; the one place every one of them goes through is enough
        RemoveNotificationsForGroup(win, kNotifPageInfo);
        return;
    }
    // orig's PageNoChanged / ZoomChanged pass the page they report: at the end
    // of a document that is the last page, not the most visible one
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (wnd) {
        UpdatePageInfoHelper(win, wnd, win->currPageNo);
        return;
    }
    NotificationCreateArgs args;
    args.win = win;
    args.timeoutMs = kNotifNoTimeout;
    args.msg = StrL("");
    args.groupId = kNotifPageInfo;
    // the message carries page labels and image entry names from the document
    args.plainText = true;
    wnd = ShowNotification(args);
    UpdatePageInfoHelper(win, wnd, win->currPageNo);
}

// --- the page info bar, PageInfoLocation = bottom / bottom-overlay (#6494) --

bool PageInfoBarTakesRow(MainWindow* win) {
    return PageInfoBarShown(win) && GetPageInfoBarMode() == PageInfoBarMode::Bottom;
}

bool PageInfoBarOverlays(MainWindow* win) {
    return PageInfoBarShown(win) && GetPageInfoBarMode() == PageInfoBarMode::BottomOverlay;
}

// ng: the bar is built with every frame; a row also resizes the canvas
void PageInfoBarChanged(MainWindow* win) {
    if (!IsMainWindowValid(win)) {
        return;
    }
    AppShellSyncCanvasSize(win);
    AppShellInvalidate(win);
}

// --- the cursor-position tip, CmdToggleCursorPosition ----------------------

void UpdateCursorPositionHelper(MainWindow* win, Point pos, NotificationWnd* wnd) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm || !wnd) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    PointF pt = dm->CvtFromScreen(pos);
    TempStr posStr = FormatCursorPositionTemp(engine, pt, cursorPosUnit);
    TempStr selStr = {};
    if (!win->selectionMeasure.IsEmpty()) {
        pt = PointF(win->selectionMeasure.dx, win->selectionMeasure.dy);
        selStr = FormatCursorPositionTemp(engine, pt, cursorPosUnit);
    }

    TempStr posInfo = fmt("%s %s", Tr("Cursor position:"), posStr);
    if (selStr) {
        posInfo = fmt("%s - %s %s", posInfo, Tr("Selection:"), selStr);
    }
    NotificationUpdateMessage(wnd, posInfo);
}

void ToggleCursorPositionInDoc(MainWindow* win) {
    // "cursor position" tip: make figuring out the current
    // cursor position in cm/in/pt possible (for exact layouting)
    if (!win->AsFixed()) {
        return;
    }
    auto* notif = GetNotificationForGroup(win, kNotifCursorPos);
    if (!notif) {
        NotificationCreateArgs args;
        args.win = win;
        args.groupId = kNotifCursorPos;
        args.timeoutMs = kNotifNoTimeout;
        args.plainText = true;
        notif = ShowNotification(args);
        cursorPosUnit = MeasurementUnit::pt;
    } else {
        if (cursorPosUnit == MeasurementUnit::pt) {
            cursorPosUnit = MeasurementUnit::mm;
        } else if (cursorPosUnit == MeasurementUnit::mm) {
            cursorPosUnit = MeasurementUnit::in;
        } else {
            cursorPosUnit = MeasurementUnit::pt;
            RemoveNotificationsForGroup(win, kNotifCursorPos);
            return;
        }
    }
    UpdateCursorPositionHelper(win, win->dragPrevPos, notif);
}

// A sibling .md / .html is already a page of this model. The browser reports
// the new file only after it finishes loading, so the tab title is set now.
static bool GoToFileInBrowserView(MainWindow* win, Str path) {
    MarkdownModel* md = win->ctrl ? win->ctrl->AsMarkdown() : nullptr;
    if (!md) {
        return false;
    }
    for (int i = 0; i < len(md->pages); i++) {
        if (!path::IsSame(md->pages[i], path)) {
            continue;
        }
        md->GoToPage(i + 1, true);
        WindowTab* tab = win->CurrentTab();
        if (tab && !path::IsSame(tab->filePath, path)) {
            tab->SetFilePath(path);
            tab->SetDisplayName({});
            TabsOnChangedDoc(win);
            UpdateWindowTitle(win);
        }
        return true;
    }
    return false;
}

// pathToDelete is removed from disk once another document has loaded
struct NextPrevLoadCtx {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    bool forward = true;
    Str path;         // owned
    Str pathToDelete; // owned
    ~NextPrevLoadCtx() {
        str::Free(path);
        str::Free(pathToDelete);
    }
};

static void LoadNextPrevFile(NextPrevLoadCtx* c, bool canProceed);

void OpenNextPrevFileInFolder(MainWindow* win, bool forward, Str pathToDelete) {
    if (!win || win->IsCurrentTabAbout() || !CanAccessDisk() || gPluginMode) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || len(tab->filePath) == 0) {
        return;
    }
    // dismiss document error notifications from the previous document
    RemoveNotificationsForGroup(win, kNotifDocErrors);
    DismissNextFileScrollHint(win);
    Str path = tab->filePath;
    StrVec* files = GetNextPrevFilesReady(path);
    if (!files) {
        DeferNextPrevNav(win, tab, forward, pathToDelete);
        logf("OpenNextPrevFileInFolder: folder scan in progress, deferring\n");
        return;
    }
    int nFiles = len(*files);
    int idx = files->Find(path);
    if (nFiles < 2 || idx < 0) {
        ShowNoFileToOpenNotif(win, forward);
        return;
    }
    // do not wrap around at the ends of the folder; skip files that vanished
    int step = forward ? 1 : -1;
    int next = idx + step;
    Str chosen;
    while (next >= 0 && next < nFiles) {
        Str cand = files->At(next);
        if (file::Exists(cand)) {
            chosen = cand;
            break;
        }
        next += step;
    }
    if (len(chosen) == 0) {
        ShowNoFileToOpenNotif(win, forward);
        return;
    }
    logf("OpenNextPrevFileInFolder: %s -> '%s'\n", Str(forward ? "next" : "prev"), chosen);
    // a sibling .md / .html is already a page of this model. Loading it again
    // would rebuild the outline (#5918).
    if (len(pathToDelete) == 0 && GoToFileInBrowserView(win, chosen)) {
        return;
    }

    // the load replaces the document: offer to save its annotations first
    auto* c = new NextPrevLoadCtx;
    c->win = win;
    c->tab = tab;
    c->forward = forward;
    c->path = str::Dup(chosen);
    c->pathToDelete = str::Dup(pathToDelete);
    MaybeSaveAnnotations(tab, MkFunc1(LoadNextPrevFile, c));
}

static void OnNextPrevFileLoaded(NextPrevLoadCtx* c, bool ok) {
    AutoDelete delCtx(c);
    MainWindow* win = c->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // superseded: next / prev again, or another open, while loading
    WindowTab* tab = win->CurrentTab();
    bool samePath = tab && (str::EqI(tab->filePath, c->path) || path::IsSame(tab->filePath, c->path));
    if (!samePath) {
        return;
    }
    if (ok) {
        if (len(c->pathToDelete) > 0) {
            DeleteFileFromDiskAndHistory(c->pathToDelete);
        }
        return;
    }
    // skip the file that failed to open and go on in the same direction
    gFilesFailedToOpen.Append(c->path);
    OpenNextPrevFileInFolder(win, c->forward, c->pathToDelete);
}

static void LoadNextPrevFile(NextPrevLoadCtx* c, bool canProceed) {
    MainWindow* win = c->win;
    WindowTab* tab = c->tab;
    bool stillCurrent = IsMainWindowValidAndNotClosing(win) && win->CurrentTab() == tab;
    if (!canProceed || !stillCurrent) {
        delete c;
        return;
    }
    UpdateTabFileDisplayStateForTab(tab);
    // loads on a thread; OnNextPrevFileLoaded deletes pathToDelete or skips a
    // file that fails to open
    TempStr path = str::DupTemp(c->path);
    StartLoadDocument(win, path, LoadPrefs::Save, LoadReuse::CurrentTab, MkFunc1(OnNextPrevFileLoaded, c));
}

// --- annotations (step 13a) -------------------------------------------------

void MainWindowRerender(MainWindow* win, bool) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!dm) {
        return;
    }
    // restyle/layout can shrink engine pageCount; paint uses dm page numbers
    dm->SyncWithEngineLayout();
    // don't wait for in-flight renders: dm stays alive and a render that lands
    // after this is either still valid or dropped by the darkModeEpoch check
    gRenderCache->AbortRendering(dm);
    gRenderCache->KeepForDisplayModel(dm, dm);
    win->RedrawAll(true);
}

// Re-render one page after an annotation edit, leaving other cached pages alone.
void RerenderTabPage(WindowTab* tab, int pageNo) {
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!dm || pageNo < 1 || pageNo > dm->PageCount()) {
        return;
    }
    gRenderCache->Invalidate(dm, pageNo, dm->GetEngine()->PageMediabox(pageNo));
    MainWindow* win = tab->win;
    if (!IsCurrentTab(win, tab)) {
        return;
    }
    // the following paint queues the render; keep frames coming until it lands
    win->repaintPending = true;
    gRenderCache->RequestRendering(dm, pageNo);
    SidebarRefreshThumbnailPage(win, pageNo);
    AppShellInvalidate(win);
}

#if OS_WIN
// Value of GetClipboardSequenceNumber() right after the last annotation copy.
// If it still matches, our annotation is the most recent copy and Ctrl+V should
// paste it; if something else copied since, that wins instead.
static DWORD gAnnotClipboardSeqNo = 0;
#else
// Clipboard image at the last annotation copy. A later copy has different
// bytes; an image that was already there does not.
static int gAnnotClipImageLen = 0;
static u64 gAnnotClipImageHash = 0;

// FNV-1a. Distinguishes one clipboard image from the next.
static u64 HashBytes(const u8* p, int n) {
    const u64 kFnvOffset = 14695981039346656037ULL;
    const u64 kFnvPrime = 1099511628211ULL;
    u64 h = kFnvOffset;
    for (int i = 0; i < n; i++) {
        h ^= (u64)p[i];
        h *= kFnvPrime;
    }
    return h;
}

static void NoteClipboardImageAtAnnotCopy(MainWindow* win) {
    gAnnotClipImageLen = 0;
    gAnnotClipImageHash = 0;
    if (!win || !win->gpuiWin) {
        return;
    }
    gp::ClipboardItem item = gp::ClipboardGetItem(gp::GetTempArena(), win->gpuiWin);
    if (!item.HasImage()) {
        return;
    }
    gAnnotClipImageLen = item.imageBytesLen;
    gAnnotClipImageHash = HashBytes(item.imageBytes, item.imageBytesLen);
}
#endif

// orig's: snapshot the annotation and put its contents on the OS clipboard.
// `cut` also marks it as the one to delete once the copy is pasted.
static bool CopyAnnotationToClipboard(MainWindow* win, Annotation* annot, bool cut) {
    bool ok = cut ? CutAnnotation(annot) : CopyAnnotation(annot);
    if (!ok) {
        return false;
    }
    Str contents = Contents(annot);
    if (!str::IsEmptyOrWhiteSpace(contents)) {
        CopyTextToClipboard(win, contents);
    }
#if OS_WIN
    gAnnotClipboardSeqNo = GetClipboardSequenceNumber();
#else
    NoteClipboardImageAtAnnotCopy(win);
#endif
    return true;
}

// true if our copied annotation is newer than whatever is on the OS clipboard.
// An image copied after the annotation wins. One that was already there does not.
static bool CopiedAnnotationIsFresh(MainWindow* win, Pixmap* clipboardImage) {
    if (!HasCopiedAnnotation()) {
        return false;
    }
#if OS_WIN
    (void)win;
    (void)clipboardImage;
    return GetClipboardSequenceNumber() == gAnnotClipboardSeqNo;
#else
    if (!clipboardImage) {
        return true;
    }
    if (!win || !win->gpuiWin || gAnnotClipImageLen <= 0) {
        return false;
    }
    gp::ClipboardItem item = gp::ClipboardGetItem(gp::GetTempArena(), win->gpuiWin);
    if (!item.HasImage() || item.imageBytesLen != gAnnotClipImageLen) {
        return false;
    }
    return HashBytes(item.imageBytes, item.imageBytesLen) == gAnnotClipImageHash;
#endif
}

// A cut removes the original only after its copy has landed, so a failed paste
// can't lose the annotation (issue #5222).
static void DeleteCutAnnotationAfterPaste(WindowTab* tab) {
    Annotation* cut = TakeCutAnnotation();
    if (!cut || !tab || !EngineOwnsAnnotation(tab->GetEngine(), cut)) {
        return;
    }
    DeleteAnnotationAndUpdateUI(tab, cut);
}

static void PasteAnnotationInTab(MainWindow* win, WindowTab* tab) {
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    if (!HasCopiedAnnotation() || !win || !dm) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    Point pt = win->dragPrevPos;
    int pageNoUnderCursor = dm->GetPageNoByPoint(pt);
    if (pageNoUnderCursor < 0 && !SetPointToVisiblePage(dm, pt, pageNoUnderCursor)) {
        return;
    }
    PointF ptOnPage = dm->CvtFromScreen(pt, pageNoUnderCursor);
    // pasting a cut annotation is a move: the new annotation and the delete of
    // the original make one undo step
    EngineMupdfBeginOperation(engine, "Paste annotation");
    Annotation* pasted = PasteCopiedAnnotation(engine, pageNoUnderCursor, ptOnPage);
    if (pasted) {
        DeleteCutAnnotationAfterPaste(tab);
    }
    EngineMupdfEndOperation(engine);
    if (!pasted) {
        return;
    }
    RefreshAnnotationLists(tab);
    MainWindowRerender(win);
    ToolbarUpdateStateForWindow(win, true);
    EnablePdfAnnotationsToolbar(win);
    SetSelectedAnnotation(tab, pasted);
}

void DeleteSelectedAnnotation(MainWindow* win) {
    WindowTab* tab = IsMainWindowValidAndNotClosing(win) ? win->CurrentTab() : nullptr;
    Annotation* annot = tab ? tab->selectedAnnotation : nullptr;
    if (annot) {
        DeleteAnnotationAndUpdateUI(tab, annot);
    }
}

// orig's FrameOnCommand annotation half. `isPlacementCommit` is orig's
// kAnnotationPlacementCommandCode, `pt` the canvas point the command applies to
// (empty when it comes from a menu or the toolbar).
void ExecuteAnnotCreateCmd(MainWindow* win, int invokedCmdId, bool isPlacementCommit, Point pt) {
    if (!win || win->isBeingClosed) {
        return;
    }
    CustomCommand* cmd = FindCustomCommand(invokedCmdId);
    int cmdId = cmd ? cmd->origId : invokedCmdId;
    // Add Comment on a text selection: a highlight with its comment editor,
    // in Edit PDF only while the editor is open
    bool addComment = cmdId == CmdAddComment;
    bool editPdfWasOn = win->pdfAnnotationsToolbarEnabled;
    if (addComment) {
        cmdId = CmdCreateAnnotHighlight;
    }
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = win->AsFixed();
    AnnotationType annotType = CmdIdToAnnotationType(cmdId);
    Annotation* lastCreatedAnnot = nullptr;
    bool hasPt = !pt.IsEmpty();

    if (cmdId == CmdAnnotationHighlightBrush) {
        // The highlighter is a mode: every text selection finished while it's
        // on is highlighted (the placement commit), until Esc. Text already
        // selected when it's picked is highlighted right away.
        if (!tab) {
            return;
        }
        if (isPlacementCommit || tab->selectionOnPage) {
            AnnotCreateArgs args{AnnotationType::Highlight};
            SetAnnotCreateArgs(args, cmd);
            Annotation* created = MakeAnnotationsFromSelection(tab, &args);
            if (created) {
                if (!KeepCaretAfterMarkup(win)) {
                    StopSelectTextWithKeyboard(win);
                    DeleteOldSelectionInfo(win, true);
                }
                RefreshAnnotationLists(tab);
                MainWindowRerender(win);
                ToolbarUpdateStateForWindow(win, true);
                if (!win->pdfAnnotationsToolbarEnabled) {
                    SetSelectedAnnotation(tab, created);
                }
            }
        }
        if (!isPlacementCommit) {
            StartAnnotationPlacement(win, invokedCmdId);
        }
        return;
    }

    bool isTextMarkup = cmdId == CmdCreateAnnotHighlight || cmdId == CmdCreateAnnotSquiggly ||
                        cmdId == CmdCreateAnnotStrikeOut || cmdId == CmdCreateAnnotUnderline;
    if (isTextMarkup) {
        if (!tab) {
            return;
        }
        AnnotCreateArgs args{annotType};
        if (addComment) {
            SetCommentHighlightArgs(args, cmd);
        } else {
            SetAnnotCreateArgs(args, cmd);
        }
        lastCreatedAnnot = MakeAnnotationsFromSelection(tab, &args);
    } else {
        if (cmdId == CmdCreateAnnotRedact && !isPlacementCommit && tab) {
            AnnotCreateArgs selArgs{annotType};
            SetAnnotCreateArgs(selArgs, cmd);
            lastCreatedAnnot = MakeAnnotationsFromSelection(tab, &selArgs);
        }
        if (!lastCreatedAnnot) {
            if (CommandUsesPlacementMode(cmdId) && !isPlacementCommit && !hasPt) {
                StartAnnotationPlacement(win, invokedCmdId);
                return;
            }
            if (!tab || !dm) {
                return;
            }
            EngineBase* engine = dm->GetEngine();
            if (!engine || !EngineSupportsAnnotations(engine)) {
                return;
            }
            int pageNoUnderCursor = -1;
            PointF ptOnPage;
            PointF lineEndOnPage;
            AnnotCreateArgs args{annotType};
            SetAnnotCreateArgs(args, cmd);
            if (isPlacementCommit) {
                if (!AnnotationPlacementFillCreate(win, annotType, pt, pageNoUnderCursor, ptOnPage, lineEndOnPage,
                                                   args)) {
                    return;
                }
            } else {
                if (!hasPt) {
                    pt = win->dragPrevPos;
                }
                pageNoUnderCursor = dm->GetPageNoByPoint(pt);
                if (pageNoUnderCursor < 0 && !SetPointToVisiblePage(dm, pt, pageNoUnderCursor)) {
                    return;
                }
                ptOnPage = dm->CvtFromScreen(pt, pageNoUnderCursor);
                args.viewRotation = NormalizeRotation(dm->PageRotation(pageNoUnderCursor));
            }
            lastCreatedAnnot = EngineMupdfCreateAnnotation(engine, pageNoUnderCursor, ptOnPage, &args);
        }
    }

    if (!lastCreatedAnnot) {
        return;
    }
    bool openEdit = addComment || GetCommandBoolArg(cmd, kCmdArgOpenEdit, false);
    // CmdCreateAnnot* turns on Edit PDF only when the command has `openedit`
    if (openEdit) {
        EnablePdfAnnotationsToolbar(win);
    }
    // The text selection has done its job: it would sit on top of the markup
    // annotation it just made and keep the selection toolbar open over it.
    // Keyboard caret mode stays on, at the free end of that markup.
    bool keptCaret = AnnotationIsTextMarkup(lastCreatedAnnot->type) && KeepCaretAfterMarkup(win);
    if (!keptCaret) {
        StopSelectTextWithKeyboard(win);
        DeleteOldSelectionInfo(win, true);
    }
    RefreshAnnotationLists(tab);
    MainWindowRerender(win);
    ToolbarUpdateStateForWindow(win, true);

    // In Edit PDF a new annotation is selected. Outside it, selection is only
    // a blue border, including text markup.
    if (win->pdfAnnotationsToolbarEnabled) {
        SetSelectedAnnotation(tab, lastCreatedAnnot);
    }
    // a new free text annotation is a box of placeholder text: put the caret
    // in it rather than make the user find it again
    if (cmdId == CmdCreateAnnotFreeText && lastCreatedAnnot->type == AnnotationType::FreeText) {
        StartFreeTextInPlaceEdit(win, lastCreatedAnnot);
    } else if (addComment) {
        PostCommentEdit(win, !editPdfWasOn);
    } else if (openEdit) {
        PostForWindow(win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
    }
    logf("ExecuteAnnotCreateCmd: cmd %d -> annotation type %d on page %d\n", cmdId, (int)lastCreatedAnnot->type,
         lastCreatedAnnot->pageNo);
}

// --- saving annotations -----------------------------------------------------

static void ShowSavedAnnotationsNotification(MainWindow* win, Str path) {
    NotificationCreateArgs nargs;
    nargs.win = win;
    nargs.timeoutMs = kNotif5SecsTimeOut;
    nargs.msg = fmt(Tr("Saved annotations to '%s'").s, path);
    ShowNotification(nargs);
}

struct ShowErrorData {
    MainWindow* win;
    Str path;
};

static void ShowSaveAnnotationError(ShowErrorData* d, Str err) {
    ShowWarningNotification(d->win, fmt(Tr("Failed to save '%s': %s").s, d->path, err), kNotifNoTimeout);
}

bool SaveAnnotationsToExistingFile(WindowTab* tab) {
    MainWindow* win = nullptr;
    EngineBase* engine = GetLiveTabEngine(tab, &win);
    if (!engine) {
        return false;
    }
    if (!IsCurrentTab(win, tab)) {
        SelectTabInWindow(tab);
        engine = GetLiveTabEngine(tab, &win);
        if (!engine || !IsCurrentTab(win, tab)) {
            return false;
        }
    }
    Str path = engine->FilePath();
    BeginOwnSave(tab);
    ShowErrorData data{win, path};
    auto fn = MkFunc1(ShowSaveAnnotationError, &data);
    bool ok = EngineMupdfSaveUpdated(engine, {}, fn);
    if (!ok) {
        tab->ignoreNextAutoReload = false;
        return false;
    }
    EndOwnSave(tab);
    ShowSavedAnnotationsNotification(win, path);

    ReloadDocument(win, false);
    // Re-arm: the save notifies the file watcher, which schedules an
    // auto-reload. We already reloaded above; skip that one watcher event.
    tab->ignoreNextAutoReload = true;
    return true;
}

static void OnTrimmedPathPicked(WindowTab* tab, SavePathArgs* args) {
    MainWindow* win = nullptr;
    EngineBase* engine = GetLiveTabEngine(tab, &win);
    if (len(args->path) == 0 || !engine || !IsCurrentTab(win, tab)) {
        return;
    }
    if (path::IsSame(args->path, tab->filePath)) {
        // the open file can't be replaced while it's read from
        ShowTemporaryNotification(win, Tr("Failed to save a file"));
        return;
    }
    SaveTrimmedPages(win, args->path);
}

// ask where to save a copy of the PDF that keeps the view's trim (#6520)
static void SaveTrimmedPagesAs(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !CanSaveTrimmedPages(win)) {
        return;
    }
    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(Tr("Save As"));
    args->initialPath = str::Dup(TrimmedPagesPathTemp(tab->filePath));
    args->defExt = str::Dup(StrL(".pdf"));
    args->filter = str::Dup(fmt("%s\1*.pdf\1\1*.*\1", Tr("PDF documents")));
    args->onDone = MkFunc1(OnTrimmedPathPicked, tab);
    ShowSavePathDialog(args);
}

// what the save-as dialog's answer is applied to
struct SaveAnnotsCtx {
    WindowTab* tab = nullptr;
    Str srcPath; // owned
    Func1<bool> onDone;
};

static void OnSaveAnnotsPathPicked(SaveAnnotsCtx* ctx, SavePathArgs* args) {
    WindowTab* tab = ctx->tab;
    TempStr srcPath = str::DupTemp(ctx->srcPath);
    Func1<bool> onDone = ctx->onDone;
    str::Free(ctx->srcPath);
    delete ctx;

    TempStr dstFilePath = str::DupTemp(args->path);
    if (len(dstFilePath) == 0) {
        onDone.Call(false);
        return;
    }
    MainWindow* win = nullptr;
    EngineBase* engine = GetLiveTabEngine(tab, &win);
    if (!engine || !IsCurrentTab(win, tab) || !str::Eq(engine->FilePath(), srcPath)) {
        onDone.Call(false);
        return;
    }
    if (path::IsSame(dstFilePath, srcPath)) {
        onDone.Call(SaveAnnotationsToExistingFile(tab));
        return;
    }

    ShowErrorData data{win, dstFilePath};
    auto fn = MkFunc1(ShowSaveAnnotationError, &data);
    if (!EngineMupdfSaveUpdated(engine, dstFilePath, fn)) {
        onDone.Call(false);
        return;
    }

    // Capture selection before the engine (and Annotation*) is torn down.
    SavedAnnotSel sel = CaptureSelectedAnnotation(tab);
    CloseAnnotationUiForTab(tab);

    UpdateTabFileDisplayStateForTab(tab);
    TempStr newPath = path::NormalizeTemp(dstFilePath);
    LoadDocument(win, newPath, LoadPrefs::DontSave, LoadReuse::CurrentTab);

    ShowSavedAnnotationsNotification(win, newPath);
    if (sel.valid) {
        WindowTab* curr = win->CurrentTab();
        SetSelectedAnnotation(curr, FindMatchingAnnotation(curr, sel));
    }
    onDone.Call(true);
}

// ng: orig blocks in GetSaveFileNameW; here the dialog calls back
void SaveAnnotationsToMaybeNewPdfFile(WindowTab* tab, const Func1<bool>& onDone) {
    MainWindow* win = nullptr;
    EngineBase* engine = GetLiveTabEngine(tab, &win);
    if (engine && !IsCurrentTab(win, tab)) {
        SelectTabInWindow(tab);
        engine = GetLiveTabEngine(tab, &win);
    }
    if (!engine || !IsCurrentTab(win, tab)) {
        onDone.Call(false);
        return;
    }
    TempStr srcFileName = str::DupTemp(engine->FilePath());
    // Seed the dialog with "foo Copy.pdf" so Save doesn't overwrite the source
    // unless the user deliberately picks the original name. For our copy of an
    // Outlook / OneNote attachment, just the name: not our cache folder (#6435)
    TempStr seed = IsOpenCachePath(srcFileName) ? path::GetBaseNameTemp(srcFileName) : srcFileName;
    TempStr noExt = path::GetPathNoExtTemp(seed);
    TempStr ext = path::GetExtTemp(srcFileName);
    TempStr suggested = fmt("%s Copy%s", noExt, ext);

    auto* ctx = new SaveAnnotsCtx();
    ctx->tab = tab;
    ctx->srcPath = str::Dup(srcFileName);
    ctx->onDone = onDone;

    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(Tr("Save As"));
    args->initialPath = str::Dup(suggested);
    args->defExt = str::Dup(StrL(".pdf"));
    args->filter = str::Dup(fmt("%s\1*.pdf\1\1*.*\1", Tr("PDF documents")));
    args->onDone = MkFunc1(OnSaveAnnotsPathPicked, ctx);
    ShowSavePathDialog(args);
}

bool AnnotationsNeedSavePrompt(WindowTab* tab) {
    if (!tab || tab->askedToSaveAnnotations) {
        return false;
    }
    // edits typed into a free text box or the contents editor are not in the
    // document until committed; teardown would commit them only after the
    // prompt, into a closing engine
    if (tab->win && IsEditingFreeTextInPlace(tab->win)) {
        EndFreeTextInPlaceEdit(true);
    }
    if (tab->win && IsEditingAnnotContents(tab->win)) {
        EndAnnotContentsEdit(true);
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return false;
    }
    // if the file no longer exists (e.g. USB removed, network drive gone),
    // don't touch it: the engine memory-maps it
    if (!file::Exists(dm->GetFilePath())) {
        return false;
    }
    return EngineHasUnsavedAnnotations(dm->GetEngine());
}

struct SavePromptCtx {
    WindowTab* tab = nullptr;
    Func1<bool> onDone;
};

static void OnSaveAnnotsPromptDone(SavePromptCtx* ctx, bool didSave) {
    WindowTab* tab = ctx->tab;
    Func1<bool> onDone = ctx->onDone;
    delete ctx;
    if (!didSave && IsWindowTabValid(tab)) {
        tab->askedToSaveAnnotations = false;
    }
    onDone.Call(didSave);
}

static void OnSaveAnnotsChoice(SavePromptCtx* ctx, int answer) {
    WindowTab* tab = ctx->tab;
    if (!IsWindowTabValid(tab)) {
        Func1<bool> onDone = ctx->onDone;
        delete ctx;
        onDone.Call(true);
        return;
    }
    auto choice = (SaveChoice)answer;
    if (choice == SaveChoice::Discard) {
        Func1<bool> onDone = ctx->onDone;
        delete ctx;
        onDone.Call(true);
        return;
    }
    if (choice == SaveChoice::Cancel) {
        tab->askedToSaveAnnotations = false;
        Func1<bool> onDone = ctx->onDone;
        delete ctx;
        onDone.Call(false);
        return;
    }
    if (choice == SaveChoice::SaveNew) {
        // the save-as dialog answers through the same "did it save?" callback
        SaveAnnotationsToMaybeNewPdfFile(tab, MkFunc1(OnSaveAnnotsPromptDone, ctx));
        return;
    }
    OnSaveAnnotsPromptDone(ctx, SaveAnnotationsToExistingFile(tab));
}

// ng: orig's MaybeSaveAnnotations blocks in a win32 TASKDIALOG; a gpui dialog
// cannot block, so the four choices come back through a callback
void MaybeSaveAnnotations(WindowTab* tab, const Func1<bool>& onDone) {
    if (!AnnotationsNeedSavePrompt(tab) || IsStressTesting()) {
        onDone.Call(true);
        return;
    }
    tab->askedToSaveAnnotations = true;
    auto* ctx = new SavePromptCtx();
    ctx->tab = tab;
    ctx->onDone = onDone;
    ShowUnsavedAnnotationsDialog(tab->win, path::GetBaseNameTemp(tab->filePath), MkFunc1(OnSaveAnnotsChoice, ctx));
}

// the bytes the save-path dialog is about to write out
struct PendingSaveData {
    Str data; // owned
};

static void OnEmbeddedFilePathPicked(PendingSaveData* d, SavePathArgs* args) {
    if (len(args->path) > 0) {
        file::WriteFile(args->path, d->data);
    }
    str::Free(d->data);
    delete d;
}

void SaveEmbeddedFileAs(MainWindow* win, Annotation* annot, Str fileName) {
    if (!win || !CanAccessDisk() || !HasEmbeddedFile(annot)) {
        return;
    }
    Str data = LoadEmbeddedFile(annot);
    if (len(data) == 0) {
        return;
    }
    auto* pending = new PendingSaveData();
    pending->data = data;
    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(Tr("Save As"));
    args->initialPath = str::Dup(fileName);
    args->defExt = str::Dup(path::GetExtTemp(fileName));
    args->noDefExt = true;
    args->onDone = MkFunc1(OnEmbeddedFilePathPicked, pending);
    ShowSavePathDialog(args);
}

// Step the document's edit history. MuPDF restores the objects; every wrapper,
// selection and cached rendering that pointed at the old state has to go.
void UndoRedoUnavailable(MainWindow* win, bool redo) {
    ShowWarningNotification(win, redo ? Tr("Nothing to redo") : Tr("Nothing to undo"), kNotif5SecsTimeOut);
}

void CancelDrag(MainWindow* win) {
    CanvasCancelDrag(win);
}

// what the plain Save As dialog's answer is applied to
struct SaveFileAsCtx {
    MainWindow* win = nullptr;
    Str srcPath; // owned
    Str defExt;  // owned
};

// Apply a chosen Save As path. False when nothing was written.
static bool SaveLoadedFileTo(MainWindow* win, Str srcFileName, Str defExt, Str dstIn) {
    TempStr dstFilePath = str::DupTemp(dstIn);
    if (len(dstFilePath) == 0 || !IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded()) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    logf("SaveCurrentFileAs: '%s' -> '%s'\n", srcFileName, dstFilePath);

    bool convertedAsPdf =
        engine &&
        (engine->kind == kindEngineDvi || engine->kind == kindEnginePostScript || engine->kind == kindEngineCaj) &&
        str::EndsWithI(dstFilePath, StrL(".pdf"));
    // Make sure that the file has a valid extension
    if (!convertedAsPdf && !str::EndsWithI(dstFilePath, defExt)) {
        dstFilePath = str::JoinTemp(dstFilePath, defExt);
    }
    bool ok = true;
    if (convertedAsPdf || (!file::Exists(srcFileName) && engine)) {
        // Recreate nonexistent files from memory
        ok = engine->SaveFileAs(dstFilePath);
    } else if (!path::IsSame(srcFileName, dstFilePath)) {
        ok = file::Copy(dstFilePath, srcFileName, false);
    }
    // Belt-and-suspenders: some failure modes report success while nothing was
    // written, so the user has no way to tell the save silently failed (#1016)
    if (ok && !file::Exists(dstFilePath)) {
        logf("SaveCurrentFileAs(): '%s' doesn't exist after a successful save\n", dstFilePath);
        ok = false;
    }
    return ok;
}

static void OnSaveFileAsPathPicked(SaveFileAsCtx* ctx, SavePathArgs* args) {
    MainWindow* win = ctx->win;
    TempStr srcFileName = str::DupTemp(ctx->srcPath);
    TempStr defExt = str::DupTemp(ctx->defExt);
    str::Free(ctx->srcPath);
    str::Free(ctx->defExt);
    delete ctx;

    if (len(args->path) == 0 || !IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded()) {
        return;
    }
    if (!SaveLoadedFileTo(win, srcFileName, defExt, args->path)) {
        MessageBoxWarning(win, Tr("Failed to save a file"));
    }
}

// -dbg-control TestSaveFileAs: Save As without the dialog
TempStr SaveFileAsResultTemp(Str dstPath, int* exitCodeOut) {
    *exitCodeOut = 1;
    if (len(gWindows) == 0 || !gWindows[0] || !gWindows[0]->IsDocLoaded()) {
        return StrL("NOTREADY no-document");
    }
    MainWindow* win = gWindows[0];
    Str srcFileName = win->ctrl->GetFilePath();
    if (len(srcFileName) == 0) {
        return StrL("FAIL no-path");
    }
    if (!SaveLoadedFileTo(win, srcFileName, win->ctrl->GetDefaultFileExt(), dstPath)) {
        return StrL("FAIL save");
    }
    *exitCodeOut = 0;
    return StrL("OK");
}

static void SaveCurrentFileAs(MainWindow* win) {
    if (!CanAccessDisk() || !win->IsDocLoaded()) {
        return;
    }
    auto* ctrl = win->ctrl;
    TempStr srcFileName = str::DupTemp(ctrl->GetFilePath());
    if (len(srcFileName) == 0) {
        ShowTemporaryNotification(win, Tr("File path not available"), kNotif5SecsTimeOut);
        return;
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (EngineHasUnsavedAnnotations(engine)) {
        SaveAnnotationsToMaybeNewPdfFile(win->CurrentTab(), {});
        return;
    }
    TempStr defExt = str::DupTemp(ctrl->GetDefaultFileExt());

    auto* ctx = new SaveFileAsCtx();
    ctx->win = win;
    ctx->srcPath = str::Dup(srcFileName);
    ctx->defExt = str::Dup(defExt);

    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(Tr("Save As"));
    args->initialPath = str::Dup(srcFileName);
    args->defExt = str::Dup(defExt);

    // Prepare the file filters (use \1 instead of \0 so that the
    // double-zero terminated string isn't cut by the string handling
    // methods too early on)
    str::Builder fileFilter;
    fileFilter.Reserve(256);
    if (AppendFileFilterForDoc(ctrl, fileFilter)) {
        fileFilter.Append(fmt("\1*%s\1", defExt));
    }
    fileFilter.Append(Tr("All files"));
    fileFilter.Append(StrL("\1*.*\1"));
    args->filter = str::Dup(ToStr(fileFilter));

    // note: no directory, so that the OS picks a reasonable default
    TempStr dstFileName = str::DupTemp(path::GetBaseNameTemp(srcFileName));
    int colonOff = str::IndexOfChar(dstFileName, ':');
    if (colonOff >= 0) {
        // handle embed-marks (for embedded PDF documents):
        // remove the container document's extension and include
        // the embedding reference in the suggested filename
        TempStr mark = str::DupTemp(Str(dstFileName.s + colonOff, len(dstFileName) - colonOff));
        str::TransCharsInPlace(mark, StrL(":"), StrL("_"));
        int extOff = colonOff;
        while (extOff > 0 && dstFileName.s[extOff] != '.') {
            extOff--;
        }
        if (extOff == 0 && dstFileName.s[0] != '.') {
            extOff = colonOff;
        }
        dstFileName = str::JoinTemp(Str(dstFileName.s, extOff), mark);
    } else if (str::EndsWithI(dstFileName, defExt)) {
        // Remove the extension so that it can be re-added depending on the chosen filter
        dstFileName.len -= len(defExt);
    }
    args->nativeFile = str::Dup(dstFileName);
    args->onDone = MkFunc1(OnSaveFileAsPathPicked, ctx);
    ShowSavePathDialog(args);
}

// --- rename / delete / shortcut / cached files (orig SumatraPDF.cpp) -------

// orig keeps its caches (the local cbx copies, the open-cache, the EUTL trust
// list) in <local appdata>/SumatraPDF-data. ng: the app data directory is
// already that - or the exe's directory in portable mode - so they go in a
// "data" subdirectory of it
TempStr GetSumatraDataDirTemp() {
    TempStr dir = GetAppDataDirTemp();
    if (len(dir) == 0) {
        return {};
    }
    return path::JoinTemp(dir, StrL("data"));
}

// already next to the exe for a portable copy
TempStr GetConverterDataDirTemp() {
    return GetSumatraDataDirTemp();
}

// ng: orig's CloseDocumentInCurrentTab. The tab keeps its identity and its
// path; the controller goes, so the file is no longer open - which a rename
// on Windows needs
static void CloseDocumentInCurrentTab(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->ctrl) {
        return;
    }
    HideFindBar(win);
    HideSelectionToolbar(win);
    CloseAnnotationUiForTab(tab);
    CloseMeasurement(win);
    ExitContentEdit(win);
    ResetReadAloudStateForTab(tab);
    ReadingAutoScrollHideBar(win);
    ReadingBarCancelDrag(win);
    DeleteOldSelectionInfo(win, true);
    RemoveNotificationsForGroup(win, kNotifPageInfo);
    RemoveNotificationsForGroup(win, kNotifCursorPos);
    // as orig: the citation popup belongs to the document going away
    RefHoverHide(win->refHover);
    DocController* prev = tab->ctrl;
    tab->ctrl = nullptr;
    win->ctrl = nullptr;
    DeleteControllerAsync(prev);
}

// the file the rename dialog is about to move
struct RenameFileCtx {
    MainWindow* win = nullptr;
    Str srcPath; // owned
};

// the work half of Rename File: moves srcPath to dstPath and reloads the
// document from there. false when the move failed
static Kind kNotifTemporaryFile = "notifTemporaryFile";

// TemporaryFileShowNotification: say the document is from a temporary folder
// and offer to copy it to a permanent one, once per file (#6437)
static void MaybeShowTemporaryFileNotification(MainWindow* win, WindowTab* tab) {
#if OS_WASM
    (void)win;
    (void)tab;
#else
    if (!gSettings->temporaryFileShowNotification || !CanAccessDisk() || !tab) {
        return;
    }
    if (tab->temporaryFileNotified || !IsTemporaryFile(tab->filePath)) {
        return;
    }
    tab->temporaryFileNotified = true;
    NotificationCreateArgs args;
    args.win = win;
    args.groupId = kNotifTemporaryFile;
    args.tab = tab;
    args.corner = NotifCorner::BottomLeft;
    args.timeoutMs = kNotifNoTimeout;
    args.msg = fmt("%s ([%s](Help/Handling-temporary-files)). [%s](CmdCopyTemporaryFileToNonTemporary)",
                   Tr("File from a temporary folder"), Tr("learn more"), Tr("Copy to a permanent folder"));
    args.onClosed = MkFunc1Void(OnTemporaryFileNotifClosed);
    ShowNotification(args);
#endif
}

// Open from URL...: the download finished (OpenFromUrlCommon.cpp)
void OpenDownloadedFile(MainWindow* win, Str path) {
    LoadDocument(win, path);
}

// CmdCopyTemporaryFileToNonTemporary: copies the document from a temporary
// folder to TemporaryFileDestDir (asked for when not set) and re-opens it from
// there; its history entry moves along (#6437)
static void CopyTemporaryFileToPermanent(MainWindow* win) {
    if (!CanAccessDisk() || !win->IsDocLoaded()) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    TempStr srcPath = str::DupTemp(tab->filePath);
    if (!IsTemporaryFile(srcPath) || !file::Exists(srcPath)) {
        return;
    }
    TempStr dir = TemporaryFileDestDirTemp();
    if (len(dir) == 0) {
        dir = AppShellPromptForFolderTemp(win, Tr("Copy temporary files to"));
        if (len(dir) == 0 || !dir::Exists(dir)) {
            return;
        }
        str::ReplaceWithCopy(&gSettings->temporaryFileDestDir, dir);
        ScheduleSaveSettings();
    }
    TempStr dstPath = CopyTemporaryFileTo(srcPath, dir);
    if (len(dstPath) == 0) {
        ShowWarningNotification(win, Tr("Failed to copy the file"), kNotif5SecsTimeOut);
        return;
    }
    RemoveNotificationsForGroup(win, kNotifTemporaryFile);
    UpdateTabFileDisplayStateForTab(tab);
    RenameFileInHistory(srcPath, dstPath);
    LoadDocument(win, dstPath, LoadPrefs::Save, LoadReuse::CurrentTab);
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    UpdateWindowTitle(win);
    TabsUIOnTabsChanged(win);
    ShowPlainNotification(win, fmt("%s %s", Tr("Copied to"), dstPath), kNotif5SecsTimeOut);
}

// The current document: from a temporary folder?, is the notification about
// that up, and its path. "dismiss" closes the notification the way its close
// button does. Used by tests/issue-6437.ts
TempStr TemporaryFileResultTemp(Str action, int* exitCodeOut) {
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (!tab || len(tab->filePath) == 0 || !win->IsDocLoaded()) {
        if (exitCodeOut) {
            *exitCodeOut = 2;
        }
        return str::DupTemp(StrL("NOTREADY no-doc"));
    }
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifTemporaryFile);
    if (str::Eq(action, StrL("dismiss")) && wnd) {
        CloseNotification(wnd, NotifCloseReason::User);
        wnd = GetNotificationForGroup(win, kNotifTemporaryFile);
    }
    return fmt("OK temp=%d notif=%d show=%d path=%s", IsTemporaryFile(tab->filePath) ? 1 : 0, wnd ? 1 : 0,
               gSettings->temporaryFileShowNotification ? 1 : 0, tab->filePath);
}

static bool RenameCurrentFileTo(MainWindow* win, Str srcPath, Str dstPath) {
    dstPath = path::NormalizeTemp(dstPath);
    if (path::IsSame(path::NormalizeTemp(srcPath), dstPath)) {
        return true;
    }

    UpdateTabFileDisplayStateForTab(win->CurrentTab());
    CloseDocumentInCurrentTab(win);

    bool moveOk = file::RenameReplace(dstPath, srcPath);
    if (!moveOk) {
        // ng: orig passes MOVEFILE_COPY_ALLOWED so the rename may cross
        // volumes; file::RenameReplace cannot, so copy and delete instead
        moveOk = file::Copy(dstPath, srcPath, false) && file::Delete(srcPath);
    }
    if (!moveOk) {
        logf("RenameCurrentFile: '%s' -> '%s' failed\n", srcPath, dstPath);
        LoadDocument(win, srcPath, LoadPrefs::Save, LoadReuse::CurrentTab);
        ShowPlainWarningNotification(win, Tr("Failed to rename the file!"), kNotifNoTimeout);
        return false;
    }
    RenameFileInHistory(srcPath, dstPath);
    LoadDocument(win, dstPath, LoadPrefs::Save, LoadReuse::CurrentTab);
    if (!IsMainWindowValidAndNotClosing(win)) {
        return true;
    }
    // the tab and the frame carry the old name until something repaints them
    UpdateWindowTitle(win);
    TabsUIOnTabsChanged(win);
    return true;
}

static void OnRenameFilePathPicked(RenameFileCtx* c, SavePathArgs* args) {
    MainWindow* win = c->win;
    TempStr srcPath = str::DupTemp(c->srcPath);
    str::Free(c->srcPath);
    delete c;
    if (len(args->path) == 0 || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    RenameCurrentFileTo(win, srcPath, args->path);
}

// -dbg-control TestRenameFile: Rename File without its dialog
TempStr RenameFileResultTemp(Str dstPath, int* exitCodeOut) {
    *exitCodeOut = 1;
    if (len(gWindows) == 0 || !gWindows[0] || !gWindows[0]->IsDocLoaded()) {
        return StrL("NOTREADY no-document");
    }
    MainWindow* win = gWindows[0];
    TempStr srcPath = str::DupTemp(win->ctrl->GetFilePath());
    if (!RenameCurrentFileTo(win, srcPath, dstPath)) {
        return StrL("FAIL rename");
    }
    *exitCodeOut = 0;
    return StrL("OK");
}

static void RenameCurrentFile(MainWindow* win) {
    if (!CanAccessDisk() || !win->IsDocLoaded() || gPluginMode) {
        return;
    }
    auto* ctrl = win->ctrl;
    TempStr srcPath = str::DupTemp(ctrl->GetFilePath());
    // this happens e.g. for embedded documents and directories
    if (!file::Exists(srcPath)) {
        return;
    }
    auto* c = new RenameFileCtx();
    c->win = win;
    c->srcPath = str::Dup(srcPath);

    auto* args = new SavePathArgs();
    args->win = win;
    // note: the other two dialogs are named "Open" and "Save As"
    args->title = str::Dup(Tr("Rename To"));
    args->initialPath = str::Dup(srcPath);
    args->defExt = str::Dup(ctrl->GetDefaultFileExt());
    args->nativeTitle = true;
    str::Builder fileFilter;
    fileFilter.Reserve(256);
    AppendFileFilterForDoc(ctrl, fileFilter);
    fileFilter.Append(fmt("\1*%s\1", args->defExt));
    args->filter = str::Dup(ToStr(fileFilter));
    // Remove the extension so that it can be re-added depending on the chosen filter
    TempStr dstFileName = str::DupTemp(path::GetBaseNameTemp(srcPath));
    if (str::EndsWithI(dstFileName, args->defExt)) {
        dstFileName.len -= len(args->defExt);
    }
    args->nativeFile = str::Dup(dstFileName);
    args->nativeDir = str::Dup(path::GetDirTemp(srcPath));
    args->onDone = MkFunc1(OnRenameFilePathPicked, c);
    ShowSavePathDialog(args);
}

static void DeleteCurrentFile(MainWindow* win) {
    if (!CanAccessDisk() || !win->IsDocLoaded() || gPluginMode) {
        return;
    }
    TempStr path = str::DupTemp(win->ctrl->GetFilePath());
    // this happens e.g. for embedded documents and directories
    if (!file::Exists(path)) {
        return;
    }
    CloseCurrentTab(win, false);
    DeleteFileFromDiskAndHistory(path);
    // CloseCurrentTab may have destroyed the window if it had no more tabs
    if (IsMainWindowValid(win)) {
        win->RedrawAll(true);
    }
}

#if OS_WIN
// the .lnk the shortcut dialog is about to write
struct LnkShortcutCtx {
    Str args; // owned
    Str desc; // owned
};

static void DeleteLnkShortcutCtx(LnkShortcutCtx* c) {
    str::Free(c->args);
    str::Free(c->desc);
    delete c;
}

static void OnLnkShortcutPathPicked(LnkShortcutCtx* c, SavePathArgs* args) {
    TempStr fileName = str::DupTemp(args->path);
    if (len(fileName) > 0) {
        if (!str::EndsWithI(fileName, StrL(".lnk"))) {
            fileName = str::JoinTemp(fileName, StrL(".lnk"));
        }
        auto exePath = GetSelfExePathTemp();
        CreateShortcut(fileName, exePath, c->args, c->desc, 1);
    }
    DeleteLnkShortcutCtx(c);
}

static void CreateLnkShortcut(MainWindow* win) {
    if (!CanAccessDisk() || gPluginMode || !win->IsDocLoaded()) {
        return;
    }
    auto* ctrl = win->ctrl;
    Str path = ctrl->GetFilePath();

    // Remove the extension so that it can be replaced with .lnk
    TempStr defExt = str::DupTemp(ctrl->GetDefaultFileExt());
    TempStr dstFileName = str::DupTemp(path::GetBaseNameTemp(path));
    str::TransCharsInPlace(dstFileName, StrL(":"), StrL("_"));
    if (str::EndsWithI(dstFileName, defExt)) {
        dstFileName.len -= len(defExt);
    }

    ScrollState ss(ctrl->CurrentPageNo(), 0, 0);
    if (win->AsFixed()) {
        ss = win->AsFixed()->GetScrollState();
    }
    Str viewMode = DisplayModeToString(ctrl->GetDisplayMode());
    TempStr zoomVirtual = fmt("%.2f", ctrl->GetZoomVirtual());
    if (kZoomFitPage == ctrl->GetZoomVirtual()) {
        zoomVirtual = StrL("fitpage");
    } else if (kZoomFitWidth == ctrl->GetZoomVirtual()) {
        zoomVirtual = StrL("fitwidth");
    } else if (kZoomFitHeight == ctrl->GetZoomVirtual()) {
        zoomVirtual = StrL("fitheight");
    } else if (kZoomFitContent == ctrl->GetZoomVirtual()) {
        zoomVirtual = StrL("fitcontent");
    }
    TempStr label = ctrl->GetPageLabelTemp(ss.page);

    auto* c = new LnkShortcutCtx();
    c->args = str::Dup(fmt("\"%s\" -page %d -view \"%s\" -zoom %s -scroll %d,%d", path, ss.page, viewMode, zoomVirtual,
                           (int)ss.x, (int)ss.y));
    c->desc = str::Dup(fmt(Tr("Bookmark shortcut to page %s of %s").s, label, path));

    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(Tr("Bookmark Shortcuts"));
    args->initialPath = str::Dup(path::JoinTemp(path::GetDirTemp(path), str::JoinTemp(dstFileName, StrL(".lnk"))));
    args->defExt = str::Dup(StrL(".lnk"));
    args->filter = str::Dup(fmt("%s\1*.lnk\1", Tr("Bookmark Shortcuts")));
    args->nativeFile = str::Dup(dstFileName);
    args->onDone = MkFunc1(OnLnkShortcutPathPicked, c);
    ShowSavePathDialog(args);
}
#endif

// CmdShowGeneratedHTML: the HTML the markdown viewer renders, as a file
static void ShowGeneratedMarkdownHtml(MainWindow* win) {
    if (!win || !win->IsDocLoaded() || !CanAccessDisk()) {
        return;
    }
    DocController* ctrl = win->ctrl;
    Str path = ctrl->GetFilePath();
    bool isMarkdown = str::EndsWithI(path, StrL(".md")) || str::EndsWithI(path, StrL(".markdown"));
    if (!isMarkdown) {
        return;
    }

    Str html;
    bool ownsHtml = false;
    MarkdownModel* model = ctrl->AsMarkdown();
    if (model && len(model->currentPageUrl) > 0) {
        html = model->GetDataForUrl(model->currentPageUrl);
    } else {
        Str markdown = file::ReadFile(path);
        if (len(markdown) > 0) {
            html = MarkdownToHtmlPage(markdown);
            ownsHtml = true;
        }
        str::Free(markdown);
    }
    if (len(html) == 0) {
        return;
    }

    TempStr tempPath = GetTempFilePathTemp(StrL("smd"));
    TempStr htmlPath = str::JoinTemp(tempPath, StrL(".html"));
    bool ok = len(tempPath) > 0 && file::Rename(htmlPath, tempPath) && file::WriteFile(htmlPath, html);
    if (ownsHtml) {
        str::Free(html);
    }
    if (!ok) {
        file::Delete(tempPath);
        file::Delete(htmlPath);
        logf("ShowGeneratedMarkdownHtml: failed to create temporary HTML file\n");
        return;
    }
    // ng: orig launches Notepad from the Windows system directory so the user
    // sees the source. There is no portable equivalent, so the file opens in
    // whatever the OS registered for .html
    if (!LaunchFileIfExists(htmlPath)) {
        logf("ShowGeneratedMarkdownHtml: failed to open '%s'\n", htmlPath);
    }
}

// orig's Ctrl+V for an image: save what the clipboard holds as a PNG in our
// data directory and open it as a document. Takes ownership of `image`.
static void PasteImageFromClipboard(MainWindow* win, Pixmap* image) {
    if (!image) {
        ShowWarningNotification(win, Tr("No image in the clipboard"), kNotifDefaultTimeOut);
        return;
    }
    Str png = EncodePngFromPixmap(image);
    FreePixmap(image);
    if (len(png) == 0) {
        return;
    }
    // generate unique path in our data dir: clipboard.png, clipboard.1.png, etc.
    TempStr dataDir = GetAppDataDirTemp();
    dir::CreateAll(dataDir);
    TempStr basePath = path::JoinTemp(dataDir, StrL("clipboard.png"));
    TempStr destPath = MakeUniqueFilePathTemp(basePath);
    bool ok = file::WriteFile(destPath, png);
    str::Free(png);
    if (!ok) {
        logf("PasteImageFromClipboard: failed to write '%s'\n", destPath);
        return;
    }
    OptimizePngFileAsync(destPath);
    LoadDocument(win, destPath);
}

// --- closing ----------------------------------------------------------------

// ng: the unsaved-annotations prompt is asynchronous (a gpui dialog cannot
// block), so the close is re-entered once the answer is in
struct PendingCloseTab {
    WindowTab* tab = nullptr;
    bool quitIfLast = false;
};

struct PendingCloseWindow {
    MainWindow* win = nullptr;
    Vec<WindowTab*> tabs;
    int tabIdx = 0;
    bool quitIfLast = false;
};

static void ContinueCloseWindow(PendingCloseWindow* p);

// a close was cancelled: tabs answered with Discard stay open, so ask again
static void ResetSavePrompts(const Vec<WindowTab*>& tabs) {
    for (WindowTab* tab : tabs) {
        if (IsWindowTabValid(tab)) {
            tab->askedToSaveAnnotations = false;
        }
    }
}

static void OnCloseWindowAfterSavePrompt(PendingCloseWindow* p, bool canClose) {
    MainWindow* win = p->win;
    if (!canClose) {
        ResetSavePrompts(p->tabs);
        if (IsMainWindowValid(win)) {
            win->isClosePending = false;
        }
        delete p;
        return;
    }
    p->tabIdx++;
    ContinueCloseWindow(p);
}

static void ContinueCloseWindow(PendingCloseWindow* p) {
    MainWindow* win = p->win;
    if (!IsMainWindowValid(win) || win->isBeingClosed) {
        delete p;
        return;
    }
    while (p->tabIdx < len(p->tabs)) {
        WindowTab* tab = p->tabs[p->tabIdx];
        if (!TabStillInWindow(win, tab) || !AnnotationsNeedSavePrompt(tab)) {
            p->tabIdx++;
            continue;
        }
        MaybeSaveAnnotations(tab, MkFunc1(OnCloseWindowAfterSavePrompt, p));
        return;
    }

    bool quitIfLast = p->quitIfLast;
    win->isClosePending = false;
    delete p;
    CloseWindow(win, quitIfLast);
}

// Exit's save prompts are running
static bool gExitPending = false;

void RequestCloseWindow(MainWindow* win, bool quitIfLast) {
    // Exit closes it anyway, after its own prompts
    if (gExitPending) {
        return;
    }
    if (!IsMainWindowValid(win) || win->isBeingClosed || win->isClosePending) {
        return;
    }
    win->isClosePending = true;
    auto* p = new PendingCloseWindow();
    p->win = win;
    p->quitIfLast = quitIfLast;
    for (WindowTab* tab : win->Tabs()) {
        VecAppend(p->tabs, tab);
    }
    ContinueCloseWindow(p);
}

struct PendingCanClose {
    MainWindow* win = nullptr;
    bool quitIfLast = false;
};

static void OnCanCloseAnswer(PendingCanClose* p, int res) {
    MainWindow* win = p->win;
    bool quitIfLast = p->quitIfLast;
    delete p;
    if (res == MbRetYes && IsMainWindowValidAndNotClosing(win)) {
        RequestCloseWindow(win, quitIfLast);
    }
}

// orig's `if (CanCloseWindow(win)) CloseWindow(win, ...)`: CanCloseWindow asks
// before a print job is abandoned. ng: the message box answers through a
// callback, so the close is its continuation
void CloseWindowIfCan(MainWindow* win, bool quitIfLast) {
    if (!win) {
        return;
    }
    if (!win->printThread) {
        RequestCloseWindow(win, quitIfLast);
        return;
    }
    uint flags = MbIconWarning | MbYesNo;
    Str caption = Tr("Printing in progress.");
    Str msg = Tr("Printing is still in progress. Abort and quit?");
    auto* p = new PendingCanClose{win, quitIfLast};
    MsgBox(win, msg, caption, flags, MkFunc1<PendingCanClose, int>(OnCanCloseAnswer, p));
}

static void OnCloseTabAfterSavePrompt(PendingCloseTab* p, bool canClose) {
    WindowTab* tab = p->tab;
    bool quitIfLast = p->quitIfLast;
    delete p;
    if (canClose && IsWindowTabValid(tab)) {
        CloseTab(tab, quitIfLast);
    }
}

void CloseTab(WindowTab* tab, bool quitIfLast) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    if (!TabStillInWindow(win, tab)) {
        return;
    }
    if (AnnotationsNeedSavePrompt(tab)) {
        auto* p = new PendingCloseTab{tab, quitIfLast};
        MaybeSaveAnnotations(tab, MkFunc1(OnCloseTabAfterSavePrompt, p));
        return;
    }
    logf("CloseTab: '%s', quitIfLast: %d\n", tab->filePath, (int)quitIfLast);
    if (IsCurrentTab(win, tab)) {
        // Cancel while win->ctrl still belongs to the closing tab. The toolbar
        // update in cancellation needs CurrentTab and ctrl to agree.
        CancelAnnotationPlacement(win);
        // as orig: a signature placed after the close would land in another tab
        CloseSignDocumentDialog(win);
    }
    CloseAnnotationUiForTab(tab);

    if (IsCurrentTab(win, tab)) {
        AbortFinding(win, true);
    }
    if (!TabStillInWindow(win, tab)) {
        return;
    }
    // the find UI holds the closing tab's document; so does the selection
    // toolbar, which would otherwise stay on screen after the tab is gone
    if (IsCurrentTab(win, tab)) {
        HideFindBar(win);
        ResetTabFind(win);
        HideSelectionToolbar(win);
    }
    // Stop eventual TTS reading. The full reset (rather than just
    // StopReadAloudIfSourceTab) also drops the pointers to this tab held by the
    // playback bar and the session, which is about to be a dangling one
    ResetReadAloudStateForTab(tab);
    ReadingAutoScrollForgetTab(tab);
    ReadingBarForgetTab(tab);
    RemoveNotificationsForGroup(win, kNotifZoomOrView);
    RemoveNotificationsForTab(tab);
    RememberRecentlyClosedDocument(tab->filePath);
    MarkTabDocumentClosed(tab);

    int tabCount = win->TabCount();
    if (tabCount == 1 || (tabCount == 0 && quitIfLast)) {
        CloseWindow(win, quitIfLast);
        return;
    }
    if (win->GetTabIdx(tab) < 0) {
        return;
    }
    // closing a Home tab isn't "the last document is gone"
    bool closedHome = tab->IsAboutTab();
    RemoveTab(tab);
    delete tab;
    if (!IsMainWindowValid(win)) {
        return;
    }
    // only the home tab left, and another window is open: this one goes away
    WindowTab* lastTab = (win->TabCount() == 1) ? win->GetTab(0) : nullptr;
    if (lastTab && lastTab->IsAboutTab() && len(gWindows) > 1 && !closedHome) {
        CloseWindow(win, false);
        return;
    }
    UpdateWindowTitle(win);
    RebuildMenuBar(win);
    ScheduleSaveSettings();
    AppShellInvalidate(win);
}

void CloseCurrentTab(MainWindow* win, bool quitIfLast) {
    if (!win) {
        return;
    }
    // Home is a tab. Closing it selects the neighbor, same as a document.
    WindowTab* tab = win->CurrentTab();
    if (tab) {
        CloseTab(tab, quitIfLast);
        return;
    }
    if (quitIfLast) {
        CloseWindow(win, true);
    }
}

// ng: Menu.cpp and the other non-gpui files reach the clipboard through this
// (gpui's ClipboardSetText needs the window)
void CopyTextToClipboard(MainWindow* win, Str s) {
    if (!win || !win->gpuiWin || len(s) == 0) {
        return;
    }
    gp::ClipboardSetText(win->gpuiWin, ToGpui(s));
}

void CopyPngToClipboard(MainWindow* win, Str png) {
    if (!win || !win->gpuiWin || len(png) == 0) {
        return;
    }
    if (!gp::ClipboardSetImage(win->gpuiWin, (const u8*)png.s, len(png))) {
        logf("CopyPngToClipboard: ClipboardSetImage() failed\n");
    }
}

// takes ownership of bmp, as orig's PixmapFromRenderedBitmap does
void CopyRenderedBitmapToClipboard(MainWindow*, RenderedBitmap* bmp) {
    if (!bmp) {
        return;
    }
#if OS_WIN
    // via the Pixmap, so an image with an alpha channel reaches the clipboard
    // with its transparency intact (#5844, #5598)
    Pixmap* px = PixmapFromRenderedBitmap(bmp);
    ImageEditCopyToClipboard(px);
    FreePixmap(px);
#else
    // ng: nothing creates a RenderedBitmap off Windows (it is a win32 HBITMAP
    // wrapper and is not even a complete type there), so bmp is always null
#endif
}

// orig's WindowTab.cpp SaveDataToFile: a save prompt, then the bytes.
// ng: the prompt is the port's own dialog, so this returns before the write
void SaveDataToFile(MainWindow* win, Str fileName, Str data) {
    if (!CanAccessDisk() || len(data) == 0) {
        return;
    }
    auto* pending = new PendingSaveData();
    pending->data = str::Dup(data);
    auto* args = new SavePathArgs();
    args->win = win;
    args->title = str::Dup(Tr("Save As"));
    args->initialPath = str::Dup(fileName);
    args->defExt = str::Dup(path::GetExtTemp(fileName));
    args->noDefExt = true;
    args->onDone = MkFunc1(OnEmbeddedFilePathPicked, pending);
    ShowSavePathDialog(args);
}

static void OnHomeDeleteTabClosed(MainWindow* win, Str path, bool ok) {
    if (!ok || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    DeleteFileFromDiskAndHistory(path);
    win->RedrawAll(true);
}

struct HomeDeleteCtx {
    MainWindow* win;
    Str path; // owned
    Func1<bool> onDone;
};

static void OnHomeDeleteDone(HomeDeleteCtx* c, bool ok) {
    bool deleteFile = ok && IsMainWindowValidAndNotClosing(c->win);
    if (deleteFile) {
        WindowTab* tab = FindTabByFilePath(c->path);
        if (tab) {
            CloseTab(tab, false);
        }
        OnHomeDeleteTabClosed(c->win, c->path, true);
    }
    c->onDone.Call(deleteFile);
    str::Free(c->path);
    delete c;
}

// orig's CmdDeleteFile in the home page's context menu: a file that is gone
// only leaves the history, one that is there goes to the trash
static void DeleteHomeFile(MainWindow* win, Str path, Func1<bool> onDone) {
    if (!CanAccessDisk() || gPluginMode || !IsMainWindowValidAndNotClosing(win)) {
        onDone.Call(false);
        return;
    }
    TempStr owned = str::DupTemp(path);
    if (!file::Exists(owned)) {
        ForgetFileFromFrequentlyRead(win, owned);
        onDone.Call(true);
        return;
    }
    WindowTab* tab = FindTabByFilePath(owned);
    auto* c = new HomeDeleteCtx{win, str::Dup(owned), onDone};
    if (!tab) {
        OnHomeDeleteDone(c, true);
        return;
    }
    MaybeSaveAnnotations(tab, MkFunc1(OnHomeDeleteDone, c));
}

void DeleteFileFromHomePage(MainWindow* win, Str path) {
    DeleteHomeFile(win, path, {});
}

struct HomeDeleteBatch {
    MainWindow* win;
    StrVec paths;
    int next = 0;
};

static void DeleteNextHomeFile(HomeDeleteBatch* batch);

static void HomeFileDeleted(HomeDeleteBatch* batch, bool ok) {
    if (!ok || batch->next == len(batch->paths)) {
        delete batch;
        return;
    }
    uitask::Post(MkFunc0(DeleteNextHomeFile, batch), "DeleteNextHomeFile");
}

static void DeleteNextHomeFile(HomeDeleteBatch* batch) {
    Str path = batch->paths[batch->next++];
    DeleteHomeFile(batch->win, path, MkFunc1(HomeFileDeleted, batch));
}

void DeleteFilesFromHomePage(MainWindow* win, const StrVec& paths) {
    if (!paths.IsEmpty()) {
        DeleteNextHomeFile(new HomeDeleteBatch{win, paths});
    }
}

// ng: orig opens an attachment straight out of memory (a tab with no file
// path). Every load here goes through a path, so the bytes land in a temp file
// under the data directory and that is what is opened.
bool OpenDocumentFromMemory(MainWindow* win, Str data, Str nameHint) {
    if (!win || len(data) == 0) {
        return false;
    }
    TempStr name = path::GetBaseNameTemp(nameHint);
    if (len(name) == 0) {
        name = StrL("attachment");
    }
    TempStr dir = path::JoinTemp(GetSumatraDataDirTemp(), StrL("attachments"));
    dir::CreateAll(dir);
    TempStr filePath = MakeUniqueFilePathTemp(path::JoinTemp(dir, name));
    if (!file::WriteFile(filePath, data)) {
        return false;
    }
    logf("OpenDocumentFromMemory: '%s' -> '%s'\n", name, filePath);
    MainWindow* opened = LoadDocument(win, filePath);
    if (!opened) {
        return false;
    }
    // the temp file is uniquified; the tab keeps the attachment's name
    WindowTab* tab = opened->CurrentTab();
    if (tab) {
        tab->SetDisplayName(name);
        UpdateWindowTitle(opened);
    }
    return true;
}

void CopyFilePath(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    gp::ClipboardSetText(tab->win->gpuiWin, ToGpui(tab->filePath));
}

// Show in folder: Explorer (and select the file) unless File / Use SumatraPDF
// file picker is on, in which case open Navigate Files in Folder on that dir
void ShowFileInFolder(MainWindow* win, Str path) {
    if (!win || len(path) == 0 || gPluginMode || !CanAccessDisk()) {
        return;
    }
    if (FilePickerIsSumatraPDF() || OS_WASM) {
        ShowNavFilesInFolder(win, path, false);
        return;
    }
    OpenPathInDefaultFileManager(path);
}

void CloseWindow(MainWindow* win, bool quitIfLast) {
    if (!win || win->isBeingClosed) {
        return;
    }
    win->isClosePending = false;
    // Undo live layout previews before saving the closed window or session.
    CloseConfigureView(win);
    win->isBeingClosed = true;
    logf("CloseWindow: 0x%p, %d windows open\n", win, len(gWindows));
    for (WindowTab* tab : win->Tabs()) {
        MarkTabDocumentClosed(tab);
    }
    RememberClosedWindow(win);
    SyncTabGroup(win);
    // Stop eventual TTS reading
    StopReadAloudIfSourceWindow(win);
    // the provider processes hold a pipe this window's reader thread reads
    ShutdownAIChatForMainWindow(win);
    DestroyAIChatPanel(win);
    ManualWindowCloseFor(win);
    AbortPrinting(win);
    UpdateTabFileDisplayStateForTab(win->CurrentTab());
    RememberDefaultWindowPosition(win);
    // snapshot the last window before it leaves gWindows; an empty list wipes the session
    bool lastWindow = len(gWindows) == 1;
    if (lastWindow && quitIfLast) {
        gAppQuitting = true;
    }
    if (!gDontSaveSettings && lastWindow) {
        ScheduleSaveSettings();
        FlushScheduledSaveSettings();
    }
    RemoveNotificationsForWindow(win);
    TabsOnCloseWindow(win);
    // Last window, and this is not a quit: orig keeps the frame as an empty
    // window and drops the page number and the scrollbars (issue #6062).
    if (lastWindow && !quitIfLast) {
        ClearToolbarLocationEdits(win);
        CanvasHideScrollbars(win);
        UpdateWindowTitle(win);
        RebuildMenuBar(win);
        win->isBeingClosed = false;
        AppShellInvalidate(win);
        return;
    }
    // their close callbacks use win; the tool window layer would run them
    // only after it's deleted
    CloseSavePathDialogFor(win);
    DlgWindowsCloseFor(win);
    DialogsCloseFrameDialogsFor(win);
    VecRemove(gWindows, win);
    AppShellCloseWindow(win);
    HexViewDelete(win);
    DeleteContentEdit(win);
    delete win;
    // the closed window is no longer part of the session
    if (!gDontSaveSettings && !lastWindow) {
        ScheduleSaveSettings();
        FlushScheduledSaveSettings();
    }
    if (quitIfLast && len(gWindows) == 0) {
        // the exit flush must not snapshot the empty window list
        gDontSaveSettings = true;
        AppShellQuit();
    }
}

enum class ExitAction : u8 {
    Quit,
    InstallPortable,
};

struct PendingExit {
    Vec<WindowTab*> tabs;
    int tabIdx = 0;
    ExitAction action = ExitAction::Quit;
};

static void FinishExit(PendingExit* p) {
    defer {
        delete p;
    };
    // we want to preserve the session state of all windows, so we save it now:
    // since we are closing the windows one by one, CloseWindow() must not save
    // the session state every time (or we end up with just the last window)
    MarkAllDocumentsClosed();
    ScheduleSaveSettings();
    FlushScheduledSaveSettings();
#if OS_WIN
    if (p->action == ExitAction::InstallPortable && !LaunchPortableInstaller()) {
        ResetSavePrompts(p->tabs);
        gExitPending = false;
        if (len(gWindows) > 0) {
            MsgBox(gWindows[0], Tr("The installer could not be started."), Tr("Install SumatraPDF"),
                   MB_OK | MB_ICONERROR);
        }
        return;
    }
#endif
    gDontSaveSettings = true;
    gAppQuitting = true;

    Vec<MainWindow*> toClose = gWindows;
    for (MainWindow* win : toClose) {
        CloseWindow(win, false);
    }
    AppShellQuit();
}

static void ContinueExit(PendingExit* p);

static void OnExitSavePromptDone(PendingExit* p, bool canClose) {
    if (!canClose) {
        ResetSavePrompts(p->tabs);
        gExitPending = false;
        delete p;
        return;
    }
    p->tabIdx++;
    ContinueExit(p);
}

static void ContinueExit(PendingExit* p) {
    while (p->tabIdx < len(p->tabs)) {
        WindowTab* tab = p->tabs[p->tabIdx];
        if (!IsWindowTabValid(tab) || !AnnotationsNeedSavePrompt(tab)) {
            p->tabIdx++;
            continue;
        }
        MaybeSaveAnnotations(tab, MkFunc1(OnExitSavePromptDone, p));
        return;
    }
    FinishExit(p);
}

static void StartAppExit(ExitAction action) {
    if (gExitPending) {
        return;
    }
    // a window's close prompt is open: Exit would skip that tab (it is marked
    // as asked) and drop its unsaved annotations unanswered
    for (MainWindow* win : gWindows) {
        if (win->isClosePending) {
            return;
        }
    }
    gExitPending = true;
    auto* p = new PendingExit();
    p->action = action;
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            VecAppend(p->tabs, tab);
        }
    }
    ContinueExit(p);
}

void OnMenuExit() {
    StartAppExit(ExitAction::Quit);
}

// --- the sidebar ------------------------------------------------------------

// ng has no sidebar window to measure
int SidebarNativeDx(MainWindow*) {
    return 0;
}

#if OS_WIN
// SidebarWindowSize = grow opts in; by default the window keeps its size (#6205)
static bool FrameCanResizeForSidebar(MainWindow* win) {
    HWND hwnd = win ? AppShellNativeHwnd(win) : nullptr;
    if (!hwnd || gPluginMode) {
        return false;
    }
    if (!str::EqI(gSettings->sidebarWindowSize, StrL("grow"))) {
        return false;
    }
    if (win->IsFullScreenOrPresentation()) {
        return false;
    }
    if (IsZoomed(hwnd)) {
        return false;
    }
    if (!HwndIsVisible(hwnd)) {
        return false;
    }
    return true;
}
#endif

// The pane flags are already set. A frame that did not move still has to
// give the canvas up (25% zoom has margin) or hand it back (hide).
static void SyncCanvasAfterSidebar(MainWindow* win) {
    AppShellSyncCanvasSize(win);
}

// Grow the frame by sidebar minus unused canvas margin (Fit Width has
// none). Skip if already grown (tab switch). Hide undoes the grow.
// The sidebar and the canvas margin are in dips, the frame in pixels.
static void AdjustFrameForSidebarNow(MainWindow* win, bool show) {
    // a floating sidebar takes no space
    if (show && gSettings->sidebarAutoHide) {
        return;
    }
#if OS_WIN
    if (!FrameCanResizeForSidebar(win)) {
        if (!show) {
            win->sidebarGrewFrameDx = 0;
        }
        return;
    }

    HWND hwnd = AppShellNativeHwnd(win);
    Rect wr = HwndWindowRect(hwnd);
    Rect work = GetWorkAreaRect(wr, hwnd);
    bool onRight = AppShellSidebarOnRight();
    int dpi = AppShellWindowDpi(win);

    if (show) {
        if (win->sidebarGrewFrameDx > 0) {
            return;
        }
        int extra = SidebarExtraDx(win);
        int unused = 0;
        if (DisplayModel* dm = win->AsFixed()) {
            unused = dm->UnusedCanvasDx();
        }
        int spare = work.dx - wr.dx;
        int grow = limitValue(MulDiv(extra - unused, dpi, 96), 0, std::max(spare, 0));
        if (grow <= 0) {
            win->sidebarGrewFrameDx = 0;
            return;
        }
        wr.dx += grow;
        if (!onRight) {
            wr.x -= grow;
        }
        wr = ShiftRectToWorkArea(wr, hwnd, true);
        win->sidebarGrewFrameDx = grow;
        if (win->sidebarDx < kSidebarMinDx) {
            win->sidebarDx = extra - kSplitterDx;
        }
        HwndMoveWindow(hwnd, &wr);
        return;
    }

    int extra = win->sidebarGrewFrameDx;
    win->sidebarGrewFrameDx = 0;
    if (extra <= 0 || wr.dx <= extra) {
        return;
    }
    if (!onRight) {
        wr.x += extra;
    }
    wr.dx -= extra;
    wr = ShiftRectToWorkArea(wr, hwnd, true);
    HwndMoveWindow(hwnd, &wr);
#else
    if (!win || !win->gpuiWin || gPluginMode) {
        return;
    }
    if (!gSettings || !str::EqI(gSettings->sidebarWindowSize, StrL("grow"))) {
        if (!show) {
            win->sidebarGrewFrameDx = 0;
        }
        return;
    }
    if (win->IsFullScreenOrPresentation() || win->isMaximized) {
        if (!show) {
            win->sidebarGrewFrameDx = 0;
        }
        return;
    }

    Rect wr = AppShellWindowScreenRect(win);
    if (wr.IsEmpty()) {
        return;
    }
    Rect work = AppShellWorkArea(win);
    bool onRight = AppShellSidebarOnRight();
    int dpi = AppShellWindowDpi(win);

    if (show) {
        if (win->sidebarGrewFrameDx > 0) {
            return;
        }
        int extra = SidebarExtraDx(win);
        int unused = 0;
        if (DisplayModel* dm = win->AsFixed()) {
            unused = dm->UnusedCanvasDx();
        }
        int spare = work.IsEmpty() ? 0 : work.dx - wr.dx;
        int grow = limitValue(MulDiv(extra - unused, dpi, 96), 0, std::max(spare, 0));
        if (grow <= 0) {
            win->sidebarGrewFrameDx = 0;
            return;
        }
        wr.dx += grow;
        if (!onRight) {
            wr.x -= grow;
        }
        wr = AppShellShiftToWorkArea(wr, win, true);
        win->sidebarGrewFrameDx = grow;
        if (win->sidebarDx < kSidebarMinDx) {
            win->sidebarDx = extra - kSplitterDx;
        }
        AppShellPlaceWindow(win, wr, false);
        // the native frame is already the new size; frameRc updates on the
        // next draw, and the layout read in between would still see the old one
        win->frameRc.dx += grow;
        return;
    }

    int shrunk = win->sidebarGrewFrameDx;
    win->sidebarGrewFrameDx = 0;
    if (shrunk <= 0 || wr.dx <= shrunk) {
        return;
    }
    if (!onRight) {
        wr.x += shrunk;
    }
    wr.dx -= shrunk;
    wr = AppShellShiftToWorkArea(wr, win, true);
    AppShellPlaceWindow(win, wr, false);
    win->frameRc.dx -= shrunk;
#endif
}

struct SidebarFrameArgs {
    MainWindow* win = nullptr;
    bool show = false;
};

static void AdjustFrameForSidebarDeferred(SidebarFrameArgs* args) {
    AutoDelete delArgs(args);
    if (!IsMainWindowValidAndNotClosing(args->win)) {
        return;
    }
    // the sidebar may have been toggled again since this was posted
    bool nowSidebar = args->win->uiState.tocVisible || args->win->uiState.favVisible;
    if (nowSidebar == args->show) {
        AdjustFrameForSidebarNow(args->win, args->show);
        SyncCanvasAfterSidebar(args->win);
    }
}

// ng: resizing the frame renders it, which resets the temp arena under the
// callers of SetSidebarVisibility (see PlaceMainWindowLater), so it is posted
static void AdjustFrameForSidebar(MainWindow* win, bool show) {
    auto* args = new SidebarFrameArgs{win, show};
    uitask::Post(MkFunc0(AdjustFrameForSidebarDeferred, args), "AdjustFrameForSidebar");
}

// ng: orig records the wanted visibility in win->uiState and lets a deferred
// RelayoutFrame move the sidebar HWNDs; gpui lays the panes out from the same
// two flags on the next frame, so this only has orig's bookkeeping.
// Keep is a tab switch: the frame stays the size a toggle already grew it to.
// whether a sidebar panel has something to show for the current document
static bool PanelContentAvailable(MainWindow* win, SidebarContent content) {
    if (content == SidebarContent::Favorites && CanAccessDisk()) {
        return true;
    }
    if (content == SidebarContent::Layers) {
        return SidebarHasLayers(win);
    }
    if (content == SidebarContent::Signatures) {
        return TabHasSignatures(win->CurrentTab());
    }
    if (content == SidebarContent::Thumbnails) {
        return win->AsFixed() != nullptr;
    }
    return HasTocForTab(win->CurrentTab());
}

void SetSidebarVisibility(MainWindow* win, bool tocVisible, bool showFavorites, SidebarResizeFrame resizeFrame) {
    bool requestedFavorites = showFavorites;
    if (!CanAccessDisk()) {
        showFavorites = false;
        requestedFavorites = false;
    }
    // a QuickLook preview shows the page and nothing else; the heading ToC
    // arrives after ApplyExplorerQuickLookChrome() and would re-open the pane
    if (win->isQuickLook) {
        tocVisible = false;
        showFavorites = false;
    }

    bool requestedToc = tocVisible;
    WindowTab* tab = win->CurrentTab();
    SidebarResolveContents(win);
    SidebarContent topContent = tab ? tab->sidebarContent : SidebarContent::Bookmarks;
    SidebarContent middleContent = win->sidebarMiddleContent;
    SidebarContent bottomContent = win->sidebarBottomContent;
    EngineBase* engine = win->CurrentTab() ? win->CurrentTab()->GetEngine() : nullptr;
    bool headingPending = EngineMupdfHeadingTocPending(engine);

    bool topAvailable = PanelContentAvailable(win, topContent);
    bool bottomAvailable = PanelContentAvailable(win, bottomContent);
    bool middleAvailable = PanelContentAvailable(win, middleContent);
    tocVisible = tocVisible && topAvailable;
    showFavorites = showFavorites && bottomAvailable;
    // the middle panel shows only with the other two
    bool middleVisible = gSettings->showSidebarMiddle && tocVisible && showFavorites && middleAvailable;

    if (win->InBlankPresentation()) {
        tocVisible = false;
        middleVisible = false;
        showFavorites = false;
    }

    bool bookmarks = (tocVisible && topContent == SidebarContent::Bookmarks) ||
                     (middleVisible && middleContent == SidebarContent::Bookmarks) ||
                     (showFavorites && bottomContent == SidebarContent::Bookmarks);
    if (bookmarks) {
        LoadTocTree(win);
        if (!win->tocLoaded) {
            tocVisible = tocVisible && topContent != SidebarContent::Bookmarks;
            middleVisible = middleVisible && middleContent != SidebarContent::Bookmarks;
            showFavorites = showFavorites && bottomContent != SidebarContent::Bookmarks;
        }
    }
    middleVisible = middleVisible && tocVisible && showFavorites;

    bool favorites = (tocVisible && topContent == SidebarContent::Favorites) ||
                     (middleVisible && middleContent == SidebarContent::Favorites) ||
                     (showFavorites && bottomContent == SidebarContent::Favorites);
    if (favorites) {
        PopulateFavTreeIfNeeded(win);
    }

    if (!tab) {
        ReportIf(tocVisible);
    } else if (!win->InPresentation()) {
        bool pending = topContent == SidebarContent::Bookmarks && headingPending;
        if (topAvailable || pending) {
            tab->showToc = requestedToc;
        } else {
            tab->showToc = tocVisible;
        }
    } else if (win->windowMode == WindowMode::Presentation) {
        tab->showTocPresentation = tocVisible;
    }

    // TODO: make this a per-window setting as well?
    gSettings->showFavorites = requestedFavorites;

    if (win->sidebarHidden) {
        tocVisible = middleVisible = showFavorites = false;
    }

    // orig: a panel going away takes the focus with it. ng: so does a search
    // field going away, which gpui leaves focused when it isn't drawn; it then
    // swallows the document's keys (arrows, Home, End)
    auto shown = [&](SidebarContent c) {
        return (tocVisible && topContent == c) || (middleVisible && middleContent == c) ||
               (showFavorites && bottomContent == c);
    };
    bool panelLost = (!tocVisible && SidebarPanelHasFocus(win, SidebarSlot::Top)) ||
                     (!middleVisible && SidebarPanelHasFocus(win, SidebarSlot::Middle)) ||
                     (!showFavorites && SidebarPanelHasFocus(win, SidebarSlot::Bottom));
    bool filterLost = (!shown(SidebarContent::Bookmarks) && SidebarFilterHasFocus(win, SidebarContent::Bookmarks)) ||
                      (!shown(SidebarContent::Favorites) && SidebarFilterHasFocus(win, SidebarContent::Favorites));
    if (panelLost || filterLost) {
        AppShellFocusFrame(win);
    }

    bool wasSidebar = win->uiState.tocVisible || win->uiState.favVisible;
    win->uiState.tocVisible = tocVisible;
    win->uiState.middleVisible = middleVisible;
    win->uiState.favVisible = showFavorites;
    bool nowSidebar = tocVisible || showFavorites;
    if (resizeFrame == SidebarResizeFrame::Adjust && wasSidebar != nowSidebar) {
        AdjustFrameForSidebar(win, nowSidebar);
    }
    logf("SetSidebarVisibility: toc %d, fav %d\n", (int)tocVisible, (int)showFavorites);
    if (bookmarks) {
        UpdateTocSelection(win, win->currPageNo);
    }
    AppShellInvalidate(win);
}

void SetTocVisibility(MainWindow* win, bool tocVisible, SidebarResizeFrame resizeFrame) {
    SetSidebarVisibility(win, tocVisible, gSettings->showFavorites, resizeFrame);
}

// --- view and zoom ----------------------------------------------------------

// if pt is given, it's a position on the canvas that we try to keep put
void SmartZoom(MainWindow* win, float factor, Point* pt, bool) {
    if (!win->IsDocLoaded()) {
        return;
    }
    if (factor < 0) {
        // if factor is one of the kZoomFit* constants there's no point to zoom around
        pt = nullptr;
    }
    win->ctrl->SetZoomVirtual(factor, pt);
    if (WindowTab* tab = win->CurrentTab()) {
        tab->prevZoomVirtual = kInvalidZoom;
    }
    ShowZoomNotification(win, factor);
}

static void ChangeZoomLevel(MainWindow* win, float newZoom, bool pagesContinuously) {
    if (!win->IsDocLoaded()) {
        return;
    }
    float zoom = win->ctrl->GetZoomVirtual();
    DisplayMode mode = win->ctrl->GetDisplayMode();
    DisplayMode newMode = pagesContinuously ? DisplayMode::Continuous : DisplayMode::SinglePage;
    WindowTab* tab = win->CurrentTab();

    if (mode != newMode || zoom != newZoom) {
        float prevZoom = tab->prevZoomVirtual;
        DisplayMode prevMode = tab->prevDisplayMode;
        // SwitchToDisplayMode() to a single page mode resets the columns
        DisplayModel* dm = win->AsFixed();
        int columns = dm ? dm->GetColumns() : 0;
        bool automaticColumns = dm && dm->GetAutomaticColumns();
        if (mode != newMode) {
            SwitchToDisplayMode(win, newMode);
        }
        OnMenuZoom(win, CmdIdFromVirtualZoom(newZoom));
        // remember the previous values for when the toolbar button is unchecked
        if (kInvalidZoom == prevZoom) {
            tab->prevZoomVirtual = zoom;
            tab->prevDisplayMode = mode;
            tab->prevColumns = columns;
            tab->prevAutomaticColumns = automaticColumns;
        } else {
            tab->prevZoomVirtual = prevZoom;
            tab->prevDisplayMode = prevMode;
        }
    } else if (tab->prevZoomVirtual != kInvalidZoom) {
        float prevZoom = tab->prevZoomVirtual;
        SwitchPageLayout(win, tab->prevDisplayMode, tab->prevColumns, tab->prevAutomaticColumns);
        SmartZoom(win, prevZoom, nullptr, true);
        // the next use remembers the layout it replaces, not this one
        tab->prevZoomVirtual = kInvalidZoom;
    }
}

// --- command dispatch -------------------------------------------------------

static void ToggleFilePicker() {
    Str want = FilePickerIsSumatraPDF() ? StrL("os") : StrL("sumatrapdf");
    str::ReplaceWithCopy(&gSettings->filePicker, want);
    ScheduleSaveSettings();
}

#if OS_WIN
struct OpenDocsData {
    MainWindow* win = nullptr;
    bool skipHistory = false;
};

// orig's OpenFileWithOSFilePicker: IFileOpenDialog with multi-select
static void OpenDocsWithOsPicker(OpenDocsData* d) {
    MainWindow* win = d->win;
    bool skipHistory = d->skipHistory;
    delete d;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    StrVec paths;
    if (NativeOpenDocsDlg(win, &paths) && IsMainWindowValidAndNotClosing(win)) {
        StartLoadDocuments(paths, win, skipHistory);
    }
}
#endif

static void OpenFileCmd(MainWindow* win, bool skipHistory, bool forceOsPicker) {
    // don't allow opening different files in plugin mode
    if (!CanAccessDisk() || gPluginMode) {
        return;
    }
    // ng: without an OS picker File / Open did nothing at all
    if ((!forceOsPicker && FilePickerIsSumatraPDF()) || !AppShellHasOsFilePicker()) {
        ShowNavFilesInFolder(win, {}, skipHistory);
        return;
    }
#if OS_WIN
    if (NativeFileDlgEnabled()) {
        // ng: the dialog runs a message loop, so it is shown once gpui has
        // unwound from the key or the menu click
        auto* d = new OpenDocsData{win, skipHistory};
        uitask::Post(MkFunc0(OpenDocsWithOsPicker, d), "OpenFileWithOSFilePicker");
        return;
    }
#endif
    TempStr path = AppShellPromptForFileTemp(win);
    if (len(path) == 0) {
        return;
    }
    WindowTab* tab = LoadDocument(win, path) ? win->CurrentTab() : nullptr;
    if (tab && skipHistory) {
        tab->skipHistory = true;
    }
}

// --- images stamped onto a page (orig's CmdInsertImage / paste) -------------

static Annotation* CreateImageStampAnnotation(MainWindow* win, WindowTab* tab, DisplayModel* dm, Pixmap* image,
                                              Point pt) {
    if (!win || !tab || !dm || !image) {
        return nullptr;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return nullptr;
    }
    if (pt.IsEmpty()) {
        pt = win->dragPrevPos;
    }
    int pageNoUnderCursor = dm->GetPageNoByPoint(pt);
    if (pageNoUnderCursor < 0) {
        if (!SetPointToVisiblePage(dm, pt, pageNoUnderCursor)) {
            return nullptr;
        }
    }
    PointF ptOnPage = dm->CvtFromScreen(pt, pageNoUnderCursor);
    AnnotCreateArgs args{AnnotationType::Stamp};
    args.stampImage = image;
    return EngineMupdfCreateAnnotation(engine, pageNoUnderCursor, ptOnPage, &args);
}

// what ExecuteAnnotCreateCmd does after a new annotation: select it, refresh
static void FinishImageStamp(MainWindow* win, WindowTab* tab, Annotation* annot) {
    if (!annot) {
        return;
    }
    DeleteOldSelectionInfo(win, true);
    RefreshAnnotationLists(tab);
    MainWindowRerender(win);
    ToolbarUpdateStateForWindow(win, true);
    if (win->pdfAnnotationsToolbarEnabled) {
        SetSelectedAnnotation(tab, annot);
    }
    logf("CreateImageStampAnnotation: page %d\n", annot->pageNo);
}

static void InsertTextSnippet(MainWindow* win, CustomCommand* cmd, Point pt) {
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (!tab || !dm || !cmd) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    if (pt.IsEmpty()) {
        pt = win->dragPrevPos;
    }
    int pageNo = dm->GetPageNoByPoint(pt);
    if (pageNo < 0 && !SetPointToVisiblePage(dm, pt, pageNo)) {
        return;
    }
    PointF ptOnPage = dm->CvtFromScreen(pt, pageNo);
    AnnotCreateArgs args;
    SetInsertTextCreateArgs(args, cmd);
    if (args.annotType == AnnotationType::FreeText) {
        SetFreeTextBox(args, dm, pageNo, ptOnPage, FreeTextPlacementPageSize(args));
    }
    Annotation* annot = EngineMupdfCreateAnnotation(engine, pageNo, ptOnPage, &args);
    if (!annot) {
        return;
    }
    StopSelectTextWithKeyboard(win);
    DeleteOldSelectionInfo(win, true);
    RefreshAnnotationLists(tab);
    MainWindowRerender(win);
    ToolbarUpdateStateForWindow(win, true);
    if (win->pdfAnnotationsToolbarEnabled) {
        SetSelectedAnnotation(tab, annot);
    }
    logf("InsertTextSnippet: page %d\n", annot->pageNo);
}

static void CreateImageStampFromClipboard(MainWindow* win, Point pt) {
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = win->AsFixed();
    Pixmap* image = ImageEditGetClipboard(win);
    if (!image) {
        ShowWarningNotification(win, Tr("No image in the clipboard"), kNotifDefaultTimeOut);
        return;
    }
    Annotation* annot = CreateImageStampAnnotation(win, tab, dm, image, pt);
    FreePixmap(image);
    FinishImageStamp(win, tab, annot);
}

#if OS_WASM
enum class ClipboardImageUse {
    Open,
    Stamp,
};

struct ClipboardImageRead {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    ClipboardImageUse use = ClipboardImageUse::Open;
    Point pt;
};

static ClipboardImageRead gClipboardImageRead;

static void ClipboardImageReady(void*, gp::App*, gp::Window*, const gp::ClipboardItem& item) {
    ClipboardImageRead op = gClipboardImageRead;
    gClipboardImageRead = {};
    if (!IsMainWindowValidAndNotClosing(op.win) || !IsCurrentTab(op.win, op.tab)) {
        return;
    }
    Pixmap* image = nullptr;
    if (item.HasImage()) {
        image = PixmapFromData(Str((char*)item.imageBytes, item.imageBytesLen));
    }
    if (op.use == ClipboardImageUse::Open) {
        if (!image && op.win->pdfAnnotationsToolbarEnabled && HasCopiedAnnotation()) {
            PasteAnnotationInTab(op.win, op.tab);
            return;
        }
        PasteImageFromClipboard(op.win, image);
        return;
    }
    if (!image) {
        ShowWarningNotification(op.win, Tr("No image in the clipboard"), kNotifDefaultTimeOut);
        return;
    }
    Annotation* annot = CreateImageStampAnnotation(op.win, op.tab, op.win->AsFixed(), image, op.pt);
    FreePixmap(image);
    FinishImageStamp(op.win, op.tab, annot);
}

static bool ReadClipboardImage(MainWindow* win, ClipboardImageUse use, Point pt = {}) {
    if (gClipboardImageRead.win) {
        return true;
    }
    gClipboardImageRead = {win, win->CurrentTab(), use, pt};
    if (gp::ClipboardReadAsync(win->gpuiWin, ClipboardImageReady, nullptr)) {
        return true;
    }
    gClipboardImageRead = {};
    return false;
}
#endif

// stamp an image file on the page as a Fill & Sign-style signature (#1744)
enum class ImageStampSource {
    Prompt,
    Signature
};

static void InsertImageAtPath(MainWindow* win, Point pt, Str path) {
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = win->AsFixed();
    if (!tab || !dm || !CanAccessDisk()) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    logf("InsertImageFromFile: '%s'\n", path);
    Str data = file::ReadFile(path);
    Pixmap* image = PixmapFromData(data);
    str::Free(data);
    if (!image) {
        ShowWarningNotification(win, fmt(Tr("Couldn't load image '%s'").s, path::GetBaseNameTemp(path)),
                                kNotifDefaultTimeOut);
        return;
    }
    Annotation* annot = CreateImageStampAnnotation(win, tab, dm, image, pt);
    FreePixmap(image);
    FinishImageStamp(win, tab, annot);
}

// ng: for the platforms whose picker answers later (AppShellPickFileAsync)
struct ImagePickCtx {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    Point pt;
};

static ImagePickCtx gImagePick;

static void OnImagePicked(ImagePickCtx* ctx, Str path) {
    if (!IsMainWindowValidAndNotClosing(ctx->win) || !IsCurrentTab(ctx->win, ctx->tab)) {
        return;
    }
    InsertImageAtPath(ctx->win, ctx->pt, path);
}

// orig's PickImageFilePathTemp filter
static TempStr ImageFileFilterTemp() {
    return fmt("%s\1*.png;*.jpg;*.jpeg;*.jfif;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.heic;*.heif;*.ico\1%s\1*.*\1",
               Tr("Image files"), Tr("All files"));
}

// the embedded image Replace Image... was picked for
struct ImageReplacePick {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    int pageNo = 0;
    int imageIdx = 0;
};

static ImageReplacePick gImageReplacePick;

static void OnReplaceImagePicked(ImageReplacePick* p, Str path) {
    ReplaceImageFromPath(p->win, p->tab, p->pageNo, p->imageIdx, path);
}

// Replace Image...: asks for the image file to draw in place of the image
void ReplaceImageFromFile(MainWindow* win, IPageElement* imageEl) {
    int pageNo = 0;
    int imageIdx = 0;
    if (!ImageElementPos(imageEl, &pageNo, &imageIdx) || !CanAccessDisk()) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    TempStr filter = ImageFileFilterTemp();
    gImageReplacePick = {win, tab, pageNo, imageIdx};
    if (AppShellPickFileAsync(win, Tr("Image files"), filter, MkFunc1(OnReplaceImagePicked, &gImageReplacePick))) {
        return;
    }
    TempStr path = AppShellPromptForPathTemp(win, Tr("Image files"), filter);
    ReplaceImageFromPath(win, tab, pageNo, imageIdx, path);
}

// the tab Insert Pages from PDF... was picked for
struct PdfPagesPick {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
};

static PdfPagesPick gPdfPagesPick;

static void OnPdfPagesPicked(PdfPagesPick* p, Str path) {
    if (!IsMainWindowValidAndNotClosing(p->win) || !IsCurrentTab(p->win, p->tab)) {
        return;
    }
    InsertPdfPagesInTab(p->tab, path);
}

// Insert Pages from PDF...: the PDF comes from the command's argument or a
// file dialog
static void InsertPdfPagesCmd(MainWindow* win, CustomCommand* cmd) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !tab->AsFixed() || !CanAccessDisk()) {
        return;
    }
    Str path = GetCommandStringArg(cmd, kCmdArgFilePath, {});
    if (len(path) == 0) {
        TempStr filter = fmt("%s\1*.pdf\1%s\1*.*\1", Tr("PDF documents"), Tr("All files"));
        gPdfPagesPick = {win, tab};
        if (AppShellPickFileAsync(win, Tr("PDF documents"), filter, MkFunc1(OnPdfPagesPicked, &gPdfPagesPick))) {
            return;
        }
        path = AppShellPromptForPathTemp(win, Tr("PDF documents"), filter);
    }
    InsertPdfPagesInTab(tab, path);
}

static void InsertImageFromFile(MainWindow* win, Point pt, ImageStampSource source) {
    WindowTab* tab = win->CurrentTab();
    DisplayModel* dm = win->AsFixed();
    if (!tab || !dm || !CanAccessDisk()) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return;
    }
    TempStr path;
    Str signaturePath = gSettings->annotations.signatureImage;
    if (source == ImageStampSource::Signature && len(signaturePath) > 0 && file::Exists(signaturePath)) {
        path = str::DupTemp(signaturePath);
    }
    if (len(path) == 0) {
        // orig's PickImageFilePathTemp
        TempStr filter = ImageFileFilterTemp();
        gImagePick = {win, tab, pt};
        if (AppShellPickFileAsync(win, Tr("Image files"), filter, MkFunc1(OnImagePicked, &gImagePick))) {
            return;
        }
        path = AppShellPromptForPathTemp(win, Tr("Image files"), filter);
    }
    if (len(path) == 0) {
        return;
    }
    InsertImageAtPath(win, pt, path);
}

struct ListPrintersResult {
    MainWindow* win = nullptr;
    Str text; // owned; freed in ListPrintersShowResult
};

static void ListPrintersShowResult(ListPrintersResult* d) {
    MainWindow* win = d->win;
    Str text = d->text;
    d->text = {};
    delete d;

    if (IsMainWindowValidAndNotClosing(win)) {
        RemoveNotificationsForGroup(win, kNotifActionResponse);
        ShowTextInWindow(win, StrL("SumatraPDF - Printers"), text);
    }
    str::Free(text);
}

static void ListPrintersThread(MainWindow** winPtr) {
    str::Builder out;
    GetPrintersInfo(out);
    auto* d = new ListPrintersResult;
    d->win = *winPtr;
    d->text = str::Dup(ToStr(out));
    delete winPtr;
    uitask::Post(MkFunc0<ListPrintersResult>(ListPrintersShowResult, d));
}

static void LaunchBrowserWithSelection(WindowTab* tab, Str urlPattern) {
    if (!tab || !HasPermission(Perm::InternetAccess) || !HasPermission(Perm::CopySelection)) {
        return;
    }
    bool isTextOnlySelectionOut; // if false, a rectangular selection
    TempStr selText = GetSelectedTextTemp(tab, StrL("\n"), isTextOnlySelectionOut);
    if (len(selText) == 0) {
        return;
    }
    // The budget is for the whole URL, so subtract the pattern around the
    // selection.
    int budget = kMaxUrlEncodedLen - len(urlPattern);
    bool didTruncate = false;
    TempStr encodedSelection = URLEncodeMayTruncateTemp(selText, budget, &didTruncate);
    if (didTruncate) {
        NotifyUrlSelectionTruncated(tab);
    }
    // ${userLang} and ${selection} are typed by the user in the settings file,
    // so a different case is accepted too
    Str lang = trans::GetCurrentLangCode();
    if (str::Eq(lang, StrL("kr"))) {
        lang = StrL("ko");
    }
    TempStr countryCode = GetISO639LangCodeFromLangTemp(lang);
    TempStr uri = str::ReplaceNoCaseTemp(urlPattern, StrL("${userlang}"), countryCode);
    uri = str::ReplaceNoCaseTemp(uri, StrL("${selectionposition}"), FormatSelectionPositionTemp(tab));
    uri = str::ReplaceNoCaseTemp(uri, StrL("${selection}"), encodedSelection);
    logf("LaunchBrowserWithSelection: '%s'\n", uri);
#if OS_WASM
    // through the host's openUrl hook, like every other link
    LaunchBrowser(uri);
#else
    gp::OpenUrl(ToGpui(uri));
#endif
}

// orig's CmdSelectionHandler case: one SelectionHandlers entry from the
// settings file, sent the way its Method says
static void RunSelectionHandler(WindowTab* tab, CustomCommand* cmd) {
    if (!HasPermission(Perm::CopySelection)) {
        return;
    }
    Str exe = GetCommandStringArg(cmd, kCmdArgExe, {});
    if (exe) {
        // ${selectionfile} lets a helper program read arbitrarily long
        // text without going near a command-line length limit
        bool isTextOnly;
        TempStr sel = GetSelectedTextTemp(tab, StrL("\n"), isTextOnly);
        if (len(sel) == 0) {
            return;
        }
        TempStr cmdLine = ExpandSelectionVarsTemp(exe, sel, false, 0, nullptr, tab);
        logf("SelectionHandler: exec '%s'\n", cmdLine);
        RunWithExe(tab, cmdLine, {});
        return;
    }
    TempStr url = str::DupTemp(GetCommandStringArg(cmd, kCmdArgURL, {}));
    if (len(url) == 0) {
        return;
    }
    // try to auto-fix url
    bool isValidURL = str::Contains(url, StrL("://"));
    if (!isValidURL) {
        url = str::JoinTemp(StrL("https://"), url);
    }
    auto method = ParseSelectionSendMethod(GetCommandStringArg(cmd, kCmdArgMethod, {}));
    if (method == SelectionSendMethod::Get) {
        LaunchBrowserWithSelection(tab, url);
        return;
    }
    if (!HasPermission(Perm::InternetAccess)) {
        return;
    }
    bool isTextOnlySelection;
    TempStr selText = GetSelectedTextTemp(tab, StrL("\n"), isTextOnlySelection);
    if (len(selText) == 0) {
        return;
    }
    Str body = GetCommandStringArg(cmd, kCmdArgBody, {});
    if (method == SelectionSendMethod::PostViaBrowser) {
        SelectionHandlerPostViaBrowser(tab, url, body, selText);
        return;
    }
    Str contentType = GetCommandStringArg(cmd, kCmdArgContentType, {});
    Str headers = GetCommandStringArg(cmd, kCmdArgHeaders, {});
    SelectionHandlerPost(tab, url, body, contentType, headers, selText);
}

// ng: orig asks the canvas HWND for the cursor position; here the canvas
// records it on every mouse move (DocCanvas.cpp's OnMouseMove)
static void InvokeInverseSearch(WindowTab* tab) {
    if (!tab) {
        return;
    }
    if (!gSettings->enableTeXEnhancements) {
        return;
    }
    MainWindow* win = tab->win;
    Point pt = win->dragPrevPos;
    OnInverseSearch(win, pt.x, pt.y);
}

// Copy the current view as the cmd-line args that re-open it:
//   -page 33 -zoom "193%" -scroll 0,0 "C:\dir\file.pdf"
static void CopyLocationToClipboard(MainWindow* win, WindowTab* tab) {
    if (!tab || !tab->ctrl) {
        return;
    }
    DocController* ctrl = tab->ctrl;
    DisplayModel* dm = tab->AsFixed();

    int pageNo = ctrl->CurrentPageNo();
    // -scroll is relative to the page the scroll state reports, not the current one
    TempStr scrollArg = StrL("");
    if (dm) {
        ScrollState ss = dm->GetScrollState();
        pageNo = ss.page;
        // -1 means "unchanged" on either axis, so both -1 is nothing to say
        if (ss.x != -1 || ss.y != -1) {
            scrollArg = fmt(" -scroll %d,%d", (int)ss.x, (int)ss.y);
        }
    }
    TempStr loc = fmt("-page %d -zoom \"%s\"%s \"%s\"", pageNo, ZoomArgTemp(ctrl), scrollArg, tab->filePath);
    CopyTextToClipboard(win, loc);
}

// --- fullscreen and presentation mode ---------------------------------------

// orig's EnterFullScreen. The window frame is AppShellSetFullScreen's job;
// this is the chrome state around it - no tabs, no sidebar in presentation,
// Fullscreen.Toolbar for the toolbar and Fullscreen.ShowMenubar for the menu.
void EnterFullScreen(MainWindow* win, bool presentation) {
    if (!HasPermission(Perm::FullscreenAccess) || gPluginMode) {
        return;
    }
    // callers exit one mode before entering the other
    if (win->IsFullScreenOrPresentation()) {
        return;
    }

    if (presentation) {
        if (!win->IsDocLoaded()) {
            return;
        }
        win->windowStateBeforePresentation = win->isMaximized ? WIN_STATE_MAXIMIZED : WIN_STATE_NORMAL;
        win->windowMode = WindowMode::Presentation;
        win->hideCursorOnNextMove = true;
        win->presCursorHide.Arm(1);
    } else {
        win->windowMode = WindowMode::FullScreen;
    }

    // TODO: make showFavorites a per-window pref
    bool showFavoritesTmp = gSettings->showFavorites;
    if (presentation && (win->uiState.tocVisible || gSettings->showFavorites)) {
        SetSidebarVisibility(win, false, false);
    }
    win->menuBarVisibleBeforeFS = win->isMenuBarVisible;
    win->isMenuBarVisible = !presentation && gSettings->fullscreen.showMenubar;
    ShowOrHideToolbar(win);

    AppShellSetFullScreen(win, true, false);

    if (presentation) {
        win->ctrl->SetInPresentation(true);
    } else if (DisplayModel* dm = win->AsFixed()) {
        dm->ApplyFullscreenDisplayMode(true);
        UpdateToolbarState(win);
    }
    gSettings->showFavorites = showFavoritesTmp;
    RebuildMenuBar(win);
    if (gSettings->preventSleepInFullscreen) {
        AppShellPreventSleep(true);
    }
    logf("EnterFullScreen: presentation %d\n", (int)presentation);
    AppShellSyncCanvasSize(win);
    LayoutProbeNote(win);
    win->RedrawAll(true);
}

// orig's ExitFullScreen
void ExitFullScreen(MainWindow* win) {
    if (!win->IsFullScreenOrPresentation()) {
        return;
    }
    if (gSettings->preventSleepInFullscreen) {
        AppShellPreventSleep(false);
    }
    bool wasPresentation = win->InPresentation();
    if (wasPresentation) {
        win->windowMode = WindowMode::Normal;
        if (win->IsDocLoaded()) {
            win->ctrl->SetInPresentation(false);
        }
        // re-enable the auto-hidden cursor
        win->presCursorHide.Cancel();
        AppShellShowCursor(win, true);
        // ensure that no ToC is shown when entering presentation mode the next time
        for (WindowTab* tab : win->Tabs()) {
            tab->showTocPresentation = false;
        }
    } else {
        win->windowMode = WindowMode::Normal;
        if (DisplayModel* dm = win->AsFixed()) {
            dm->ApplyFullscreenDisplayMode(false);
            UpdateToolbarState(win);
        }
    }

    bool tocVisible = win->CurrentTab() && win->CurrentTab()->showToc;
    SetTocVisibility(win, tocVisible);
    win->isMenuBarVisible = win->menuBarVisibleBeforeFS;
    ShowOrHideToolbar(win);

    bool wasMaximized = wasPresentation && win->windowStateBeforePresentation == WIN_STATE_MAXIMIZED;
    AppShellSetFullScreen(win, false, wasMaximized);
    RebuildMenuBar(win);
    logf("ExitFullScreen: was presentation %d\n", (int)wasPresentation);
    AppShellSyncCanvasSize(win);
    LayoutProbeNote(win);
    win->RedrawAll(true);
}

// --- orig's FrameOnKeydown / FrameOnChar: the keys that are
// not accelerators. ng: the modifier state comes with the gpui key event
// instead of GetKeyState()

static bool gIsDivideKeyDown = false;

// Shift+arrows extend an existing text selection instead of scrolling (#5814).
static bool TryExtendTextSelectionFromKey(MainWindow* win, int key, bool isCtrl, bool isShift, bool isAlt) {
    if (!win || !isShift || isCtrl || isAlt) {
        return false;
    }
    if (!CanExtendTextSelection(win)) {
        return false;
    }
    TextSelectUnit unit;
    int delta = 0;
    if (!TextSelectExtendFromVk(key, unit, delta)) {
        return false;
    }
    ExtendTextSelection(win, unit, delta);
    return true;
}

void AdvanceFocus(MainWindow* win, bool isShift) {
    // Tab order: Frame -> Chapter -> Page -> ToC -> Favorites -> Frame -> ...

    bool hasToolbar =
        !win->IsFullScreenOrPresentation() && gSettings->showToolbar && win->IsDocLoaded() && ToolbarHasPageBox();
    int direction = isShift ? -1 : 1;

    // ng: orig's tabOrder is an array of HWNDs
    enum class Stop {
        Frame,
        Chapter,
        Page,
        SidebarTop,
        SidebarMiddle,
        SidebarBottom
    };
    constexpr int kMaxWindows = 7;
    Stop tabOrder[kMaxWindows] = {Stop::Frame};
    int nWindows = 1;
    if (hasToolbar && ShowChapterUi(win->ctrl) && ToolbarHasChapterBox(win)) {
        tabOrder[nWindows++] = Stop::Chapter;
    }
    if (hasToolbar && win->toolbar) {
        tabOrder[nWindows++] = Stop::Page;
    }
    // note: the find edit is no longer in the toolbar tab order; it lives in the
    // floating findBar and is reached via Ctrl+F / the search toolbar icon
    // the sidebar panels, top to bottom
    if (SidebarPanelVisible(win, SidebarSlot::Top)) {
        tabOrder[nWindows++] = Stop::SidebarTop;
    }
    if (SidebarPanelVisible(win, SidebarSlot::Middle)) {
        tabOrder[nWindows++] = Stop::SidebarMiddle;
    }
    if (SidebarPanelVisible(win, SidebarSlot::Bottom)) {
        tabOrder[nWindows++] = Stop::SidebarBottom;
    }
    ReportIf(nWindows > kMaxWindows);

    auto isFocused = [win](Stop s) {
        switch (s) {
            case Stop::Frame:
                return AppShellIsFrameFocused(win);
            case Stop::Chapter:
                return IsToolbarLocationBoxFocused(win, true);
            case Stop::Page:
                return IsToolbarLocationBoxFocused(win, false);
            case Stop::SidebarTop:
                return SidebarPanelHasFocus(win, SidebarSlot::Top);
            case Stop::SidebarMiddle:
                return SidebarPanelHasFocus(win, SidebarSlot::Middle);
            case Stop::SidebarBottom:
                return SidebarPanelHasFocus(win, SidebarSlot::Bottom);
        }
        return false;
    };

    // find the currently focused element
    int i = 0;
    while (i < nWindows) {
        if (isFocused(tabOrder[i])) {
            break;
        }
        i++;
    }
    // if it's not in the tab order, start at the beginning
    if (i == nWindows) {
        i = wrapIdx(-direction, nWindows);
    }
    // focus the next available element
    i = wrapIdx(i + direction, nWindows);
    switch (tabOrder[i]) {
        case Stop::Frame:
            AppShellFocusFrame(win);
            break;
        case Stop::Chapter:
            ToolbarFocusLocationBox(win, true);
            break;
        case Stop::Page:
            ToolbarFocusLocationBox(win, false);
            break;
        case Stop::SidebarTop:
            SidebarFocusPanel(win, SidebarSlot::Top);
            break;
        case Stop::SidebarMiddle:
            SidebarFocusPanel(win, SidebarSlot::Middle);
            break;
        case Stop::SidebarBottom:
            SidebarFocusPanel(win, SidebarSlot::Bottom);
            break;
    }
}

bool FrameOnKeydown(MainWindow* win, int key, bool isCtrl, bool isShift, bool isAlt) {
    if (!win->IsDocLoaded()) {
        return false;
    }
    if (TryExtendTextSelectionFromKey(win, key, isCtrl, isShift, isAlt)) {
        return true;
    }
    if (isAlt) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (VK_MULTIPLY == key && dm) {
        dm->RotateBy(90);
    } else if (VK_DIVIDE == key && dm) {
        dm->RotateBy(-90);
        gIsDivideKeyDown = true;
    } else if (VK_DELETE == key && !isCtrl && !isShift) {
        WindowTab* tab = win->CurrentTab();
        if (!tab || !tab->selectedAnnotation) {
            return false;
        }
        DeleteAnnotationAndUpdateUI(tab, tab->selectedAnnotation);
    } else {
        return false;
    }
    return true;
}

static void OnMenuGoToPage(MainWindow* win, Str typed = {}) {
    if (!win->IsDocLoaded()) {
        return;
    }
    if (win->InPresentation() || !ToolbarFocusPageBox(win, typed)) {
        ShowGoToPageDialog(win, typed);
    }
}

// TypePageNumber: a digit starts Go To Page with itself typed in
bool TypePageNumber(MainWindow* win, u32 key) {
    if (!gSettings->typePageNumber || key < '0' || key > '9' || !win->IsDocLoaded() || ReadingAutoScrollIsOn(win)) {
        return false;
    }
    OnMenuGoToPage(win, fmt("%c", (char)key));
    return true;
}

// the characters orig's FrameOnChar acts on after the link-hint and caret
// modes had their turn; true when `key` was one of them
bool FrameOnChar(MainWindow* win, u32 key, bool isShift) {
    if (!win->IsDocLoaded()) {
        return false;
    }
    if (key >= 'A' && key <= 'Z') {
        key = key - 'A' + 'a';
    }
    switch (key) {
        // '+' unshifted, or the two Swiss-layout alternatives.
        // '=' opens the settings palette instead.
        case '+':
        case 0xE0:
        case 0xE4:
            ExecuteCmd(win, CmdZoomIn);
            return true;
        case '-':
            ExecuteCmd(win, CmdZoomOut);
            return true;
        case '/':
            if (!gIsDivideKeyDown) {
                FindFirst(win);
            }
            gIsDivideKeyDown = false;
            return true;
        case 'b':
            OnFrameKeyB(win, isShift);
            return true;
    }
    return false;
}

// orig's FlagsEnterFullscreen: -fullscreen / -presentation on the command line
void EnterFullScreenFromFlags(const Flags& flags, MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return;
    }
    if (!flags.enterPresentation && !flags.enterFullScreen) {
        return;
    }
    SwitchToFullScreen(win, flags.enterPresentation);
}

// orig's LoadOnStartup: -view, -zoom, -page, -named-dest and -scroll win over
// the saved view. They apply to the document the command line opened.
static void ApplyStartupViewFlags(const Flags& flags, MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return;
    }
    if (len(flags.namedDest) > 0) {
        win->linkHandler->GotoNamedDest(flags.namedDest);
    } else if (flags.pageNumber > 0 && win->ctrl->ValidPageNo(flags.pageNumber)) {
        // Load stored page 1 while the canvas was still 0x0. The first real
        // layout applies that pending scroll and would undo GoToPage.
        DisplayModel* dm = win->AsFixed();
        if (dm && dm->hasPendingScroll) {
            dm->pendingScroll.page = flags.pageNumber;
            dm->pendingScroll.x = -1;
            dm->pendingScroll.y = -1;
            dm->pendingScroll.loc = {};
        }
        win->ctrl->GoToPage(flags.pageNumber, false);
    }
    if (flags.startView != DisplayMode::Automatic) {
        // facing means two pages, not the columns remembered for the file
        SwitchPageLayout(win, flags.startView, 0, false);
    }
    if (flags.startZoom != kInvalidZoom) {
        SmartZoom(win, flags.startZoom, nullptr, false);
    }
    if ((flags.startScroll.x != -1 || flags.startScroll.y != -1) && win->AsFixed()) {
        DisplayModel* dm = win->AsFixed();
        ScrollState ss = dm->GetScrollState();
        ss.x = flags.startScroll.x;
        ss.y = flags.startScroll.y;
        // The page flag above zeros pendingScroll. A layout that is still
        // waiting would apply that and drop this -scroll.
        if (dm->hasPendingScroll) {
            dm->pendingScroll.x = ss.x;
            dm->pendingScroll.y = ss.y;
        }
        dm->SetScrollState(ss);
    }
}

bool gLastCmdFellThrough = false;

// CmdDebugShowNotif: one of each notification the shell can draw, so the
// corner, the stacking and the warning colors can be eyeballed at once.
// ng: orig also shows a VirtCtrl tree in a notification; here a notification
// is a message, so that one is dropped
static void ShowDebugNotifications(MainWindow* win) {
    {
        NotificationCreateArgs args;
        args.win = win;
        args.groupId = kNotifAdHoc;
        args.msg = StrL("This is a second notification\nMy friend.");
        args.timeoutMs = kNotifDefaultTimeOut;
        ShowNotification(args);
    }
    {
        NotificationCreateArgs args;
        args.win = win;
        args.groupId = kNotifAdHoc;
        args.msg = StrL("This is a notification");
        args.warning = true;
        args.timeoutMs = kNotifNoTimeout;
        ShowNotification(args);
    }
    {
        NotificationCreateArgs args;
        args.win = win;
        args.groupId = kNotifAdHoc;
        args.timeoutMs = kNotifNoTimeout;
        NotificationWnd* wnd = ShowNotification(args);
        UpdateNotificationProgress(wnd, StrL("Progress"), 50);
    }
}

// CmdDebugCorruptMemory: orig's double-free crash test, which is #if 0 there
// (it is meant to be turned on by hand when testing the crash handler)
static void DebugCorruptMemory() {}

static void ReadAloudAtPoint(WindowTab* tab, Point pt) {
    if (!tab) {
        return;
    }
    if (TtsIsSpeaking()) {
        TtsStop();
    }
    ReadAloudFromCursorInTab(tab, pt);
}

// the annotation a context menu command was opened on, while it runs
static Annotation* gMenuAnnot = nullptr;

// The annotation a command acts on before the selected one, as in orig: the
// right-clicked one (context menu), the one under the caret in keyboard
// selection mode (#6579), else the one under the mouse.
static Annotation* PointerAnnotation(MainWindow* win) {
    if (gMenuAnnot) {
        return gMenuAnnot;
    }
    Annotation* annot = AnnotationAtCaret(win);
    return annot ? annot : win->annotationUnderCursor;
}

// copy / cut: orig's pointer annotation when it can be copied, else the selected one
static Annotation* CopyTargetAnnotation(MainWindow* win, WindowTab* tab) {
    Annotation* annot = PointerAnnotation(win);
    if (annot && AnnotationCanBeCopied(annot->type)) {
        return annot;
    }
    return tab->selectedAnnotation;
}

void ExecuteCmd(MainWindow* win, int cmdId) {
    gLastCmdFellThrough = false;
    if (!win || win->isBeingClosed) {
        return;
    }
    // the Read Aloud menus carry ids of their own, above CmdLast
    if (HandleReadAloudMenuCommand(win, cmdId)) {
        return;
    }
    logf("ExecuteCmd: %d (%s)\n", cmdId, GetCommandName(cmdId));
    WindowTab* tab = win->CurrentTab();
    DocController* ctrl = win->ctrl;
    DisplayModel* dm = win->AsFixed();

    // a Shortcuts / menu entry is a clone with its own id, so map it back to
    // the command it stands for before anything dispatches on the id (#6184)
    int invokedCmdId = cmdId;
    CustomCommand* cmd = FindCustomCommand(cmdId);
    if (cmd != nullptr) {
        cmdId = cmd->origId;
    }
    if (ToggleCmdIsNoOp(win, cmd, cmdId)) {
        return;
    }
    // a favorite in the Favorites menu carries its file path and page as args
    if (cmdId == CmdFavorite) {
        GoToFavoriteByCmd(win, cmd);
        return;
    }
    // a recent file in the File menu carries its path as an argument
    if (cmdId == CmdFileHistory && CanAccessDisk()) {
        Str filePath = GetCommandStringArg(cmd, kCmdArgFilePath, {});
        if (len(filePath) > 0) {
            StartLoadDocument(win, filePath);
        }
        return;
    }
    if (cmdId == CmdInsertPdfPages) {
        InsertPdfPagesCmd(win, cmd);
        return;
    }
    if (StripGroupCmd(win, tab, invokedCmdId)) {
        return;
    }
    // one of the viewers we detect ourselves (Explorer, Acrobat, ...)
    if (!win->IsCurrentTabAbout() && IsOpenWithKnownExternalViewerCmd(cmdId)) {
        ViewWithKnownExternalViewer(tab, cmdId);
        return;
    }
    // an ExternalViewers entry from the settings file
    if (cmdId == CmdViewWithExternalViewer) {
        Str cmdLine = GetCommandStringArg(cmd, kCmdArgCommandLine, {});
        if (len(cmdLine) == 0 || !CanAccessDisk() || !tab || !file::Exists(tab->filePath)) {
            return;
        }
        Str filter = GetCommandStringArg(cmd, kCmdArgFilter, {});
        RunWithExe(tab, cmdLine, filter);
        return;
    }
    // a SelectionHandlers entry from the settings file
    if (cmdId == CmdSelectionHandler) {
        RunSelectionHandler(tab, cmd);
        return;
    }

    switch (cmdId) {
        case CmdOpenFile:
        case CmdOpenFileNoHistory:
        case CmdOpenFileWithOSFilePicker:
            OpenFileCmd(win, cmdId == CmdOpenFileNoHistory, cmdId == CmdOpenFileWithOSFilePicker);
            break;

        case CmdOpenFileWithSumatraFilePicker:
            ShowNavFilesInFolder(win, {}, false);
            break;

        case CmdOpenFromURL:
            if (CanAccessDisk()) {
                ShowOpenFromUrlDialog(win);
            }
            break;

        case CmdClose:
            if (win->CurrentTab() && win->CurrentTab()->multiSelected) {
                CloseTabSelection(win->CurrentTab());
                break;
            }
            CloseCurrentTab(win, false);
            break;

        case CmdCloseCurrentDocument:
            CloseCurrentTab(win, true);
            break;

        case CmdCloseWindow:
            AppShellRequestCloseWindow(win);
            break;

        case CmdCloseAllTabs:
            CloseAllTabs(win);
            if (!IsMainWindowValidAndNotClosing(win)) {
                return;
            }
            UpdateWindowTitle(win);
            RebuildMenuBar(win);
            break;

        case CmdCloseMissingTabs:
            CloseMissingFileTabs(win);
            if (!IsMainWindowValidAndNotClosing(win)) {
                return;
            }
            break;

        case CmdCloseOtherTabs:
        case CmdCloseTabsToTheRight:
        case CmdCloseTabsToTheLeft: {
            Vec<WindowTab*> toCloseOther;
            Vec<WindowTab*> toCloseRight;
            Vec<WindowTab*> toCloseLeft;
            CollectTabsToClose(win, tab, toCloseOther, toCloseRight, toCloseLeft);
            Vec<WindowTab*>& toClose = toCloseOther;
            if (cmdId == CmdCloseTabsToTheRight) {
                toClose = toCloseRight;
            }
            if (cmdId == CmdCloseTabsToTheLeft) {
                toClose = toCloseLeft;
            }
            CloseCollectedTabs(win, toClose);
            if (!IsMainWindowValidAndNotClosing(win)) {
                return;
            }
            break;
        }

        case CmdReopenLastClosedFile:
            ReopenLastClosedFile(win);
            break;

        case CmdNextTab:
        case CmdPrevTab:
            TabsOnCtrlTab(win, cmdId == CmdPrevTab);
            break;

        case CmdAllTools:
            RunCommandPalette(win, {}, 0, true);
            break;
        case CmdCommandPalette: {
            Str mode = GetCommandStringArg(cmd, kCmdArgMode, {});
            RunCommandPalette(win, mode, 0);
            break;
        }

        case CmdNavigateTableOfContents:
            // alias for `CmdCommandPalette %`: open the palette in TOC mode
            RunCommandPalette(win, Str(kPalettePrefixTOC), 0);
            break;

        case CmdNavigateFavorites:
            // alias for `CmdCommandPalette $`: open the palette in favorites mode
            RunCommandPalette(win, Str(kPalettePrefixFavorites), 0);
            break;

        case CmdNavigateTabs:
            RunCommandPalette(win, Str(kPalettePrefixTabs), 0);
            break;

        case CmdNavigateHistory:
            RunCommandPalette(win, Str(kPalettePrefixFileHistory), 0);
            break;

        case CmdNavigateAnnotations:
            RunCommandPalette(win, Str(kPalettePrefixAnnotations), 0);
            break;

        case CmdQuickEditSettings:
            RunCommandPalette(win, Str(kPalettePrefixBoolSettings), 0);
            break;

        case CmdNextTabSmart:
        case CmdPrevTabSmart: {
            if (gSettings->ctrlTabSimple) {
                // simple (pre-3.6) behavior: switch tabs immediately, in tab-strip order
                TabsOnCtrlTab(win, cmdId == CmdPrevTabSmart);
                break;
            }
            TabSwitcherStart(win, cmdId == CmdNextTabSmart ? 1 : -1);
            break;
        }

        case CmdMoveTabRight:
            MoveTab(win, 1);
            break;

        case CmdMoveTabLeft:
            MoveTab(win, -1);
            break;

        case CmdShowInFolder:
            if (tab) {
                ShowFileInFolder(win, tab->filePath);
            }
            break;

        case CmdCopyFilePath:
            CopyFilePath(tab);
            break;

        case CmdSendByEmail:
            SendAsEmailAttachment(tab);
            break;

        case CmdPrint:
            // not PrintCurrentFile(win): see PrintCurrentFileDeferred
            PostForWindow(win, PrintCurrentFileDeferred, "CmdPrint");
            break;

        case CmdPrintSelection:
            PostForWindow(win, PrintSelectionDeferred, "CmdPrintSelection");
            break;

        case CmdListPrinters: {
            NotificationCreateArgs nargs;
            nargs.win = win;
            nargs.msg = Tr("Collecting list of printers");
            ShowNotification(nargs);
            auto* data = new MainWindow*(win);
            RunAsync(MkFunc0<MainWindow*>(ListPrintersThread, data), StrL("ListPrinters"));
            break;
        }

        case CmdShowGeneratedHTML:
            ShowGeneratedMarkdownHtml(win);
            break;

        case CmdRenameFile:
            RenameCurrentFile(win);
            break;

        case CmdCopyTemporaryFileToNonTemporary:
            CopyTemporaryFileToPermanent(win);
            break;

        case CmdDeleteFile:
            DeleteCurrentFile(win);
            if (!IsMainWindowValidAndNotClosing(win)) {
                return;
            }
            break;

        case CmdDeleteFileAndOpenNext:
            DeleteCurrentFileAndOpenNext(win);
            if (!IsMainWindowValidAndNotClosing(win)) {
                return;
            }
            break;

        case CmdDeleteCachedFiles:
            DeleteCachedFiles(win);
            break;

#if OS_WIN
        case CmdCreateShortcutToFile:
            CreateLnkShortcut(win);
            break;
#endif

        case CmdSaveAs:
            SaveCurrentFileAs(win);
            break;

        case CmdSaveAnnotations:
            if (tab) {
                SaveAnnotationsToExistingFile(tab);
            }
            break;

        case CmdToggleReadAloud: {
            if (!tab) {
                break;
            }
            if (ReadAloudIsPlaying()) {
                ReadAloudStopRememberPos();
                ToolbarUpdateStateForWindow(win, true);
            } else if (CanContinueReadAloud(tab)) {
                ReadAloudContinueInTab(tab);
            } else {
                ReadAloudInTab(tab);
            }
            break;
        }

        case CmdPauseReadAloud: {
            ReadAloudStopRememberPos();
            ToolbarUpdateStateForWindow(win, true);
            break;
        }

        case CmdContinueReadAloud: {
            if (!ReadAloudIsPlaying()) {
                ReadAloudContinueInTab(tab);
            }
            break;
        }

        case CmdStopReadAloud:
            ReadAloudPlaybackStop();
            break;

        case CmdReadAloudFromTopPage: {
            if (!tab) {
                break;
            }
            if (TtsIsSpeaking()) {
                TtsStop();
            }
            ReadAloudFromViewportTopInTab(tab);
            break;
        }

        case CmdReadAloudSelection: {
            if (!tab) {
                break;
            }
            if (TtsIsSpeaking()) {
                TtsStop();
            }
            ReadAloudSelectionInTab(tab);
            break;
        }

        case CmdReadAloudFromCursorPosition: {
            ReadAloudAtPoint(tab, win->dragPrevPos);
            break;
        }

        case CmdSaveAnnotationsNewFile:
            if (tab) {
                SaveAnnotationsToMaybeNewPdfFile(tab, {});
            }
            break;

        case CmdDiscardChanges:
            // revert to the on-disk version, discarding unsaved changes
            if (tab && win->IsDocLoaded()) {
                if (tab->selectedAnnotation) {
                    SetSelectedAnnotation(tab, nullptr);
                }
                CloseAnnotationUiForTab(tab);
                ReloadDocument(win, false);
            }
            break;

        case CmdToggleEditPDF:
            TogglePdfAnnotationsToolbar(win);
            break;

        case CmdToggleEditContent:
            ToggleContentEdit(win);
            break;

        case CmdFindAnnotation:
            EnablePdfAnnotationsToolbar(win);
            ToggleFloatingAnnotList(win);
            break;

        case CmdGoToNextAnnotation:
        case CmdGoToPrevAnnotation:
            GoToAdjacentAnnotation(win, cmdId == CmdGoToNextAnnotation);
            break;

        case CmdShowAnnotationText:
            if (tab && PointerAnnotation(win)) {
                ShowAnnotationTextPopup(win, PointerAnnotation(win));
            } else if (tab && tab->selectedAnnotation) {
                StartSelectedAnnotContentsEdit(win);
            }
            break;

        case CmdCopyAnnotation:
            if (tab && HasPermission(Perm::CopySelection)) {
                CopyAnnotationToClipboard(win, CopyTargetAnnotation(win, tab), false);
            }
            break;

        case CmdCutAnnotation:
            // The original stays until paste. CutAnnotation only marks it.
            if (tab && HasPermission(Perm::CopySelection)) {
                if (CopyAnnotationToClipboard(win, CopyTargetAnnotation(win, tab), true)) {
                    ShowTemporaryNotification(tab->win, Tr("Annotation cut. Paste to move it."));
                }
            }
            break;

        case CmdPasteAnnotation:
            PasteAnnotationInTab(win, tab);
            break;

        case CmdPasteClipboardImage: {
            // ng: orig's Ctrl+V chain starts by forwarding WM_PASTE to the
            // focused win32 edit; gpui's text fields consume Ctrl+V
            // themselves, so it never gets here. orig then prefers a copied
            // annotation while ours is the most recent copy
            Pixmap* image = ImageEditGetClipboard(win);
            if (win->pdfAnnotationsToolbarEnabled && CopiedAnnotationIsFresh(win, image)) {
                FreePixmap(image);
                PasteAnnotationInTab(win, tab);
                break;
            }
#if OS_WASM
            if (!image && ReadClipboardImage(win, ClipboardImageUse::Open)) {
                break;
            }
#endif
            if (!image && win->pdfAnnotationsToolbarEnabled && HasCopiedAnnotation()) {
                PasteAnnotationInTab(win, tab);
                break;
            }
            PasteImageFromClipboard(win, image);
            break;
        }

        case CmdApplyRedactions:
            ApplyRedactionsInTab(tab);
            break;

        case CmdEditAnnotationText: {
            // the annotation under the cursor (context menu), else the selected one
            Annotation* annot = tab ? PointerAnnotation(win) : nullptr;
            if (!annot && tab) {
                annot = tab->selectedAnnotation;
            }
            if (!annot || annot->type == AnnotationType::Widget) {
                break;
            }
            // text is edited in Edit PDF, on the selected annotation: free
            // text in place, other annotations in the contents editor
            EnablePdfAnnotationsToolbar(win);
            SetSelectedAnnotation(tab, annot);
            if (annot->type == AnnotationType::FreeText && StartFreeTextInPlaceEdit(win, annot)) {
                break;
            }
            PostForWindow(win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
            break;
        }

        case CmdToggleInkHighlight: {
            if (tab) {
                Annotation* a = PointerAnnotation(win);
                if (!a) {
                    a = tab->selectedAnnotation;
                }
                if (ToggleInkHighlight(a)) {
                    RerenderTabPage(tab, PageNo(a));
                    ToolbarUpdateStateForWindow(win, true);
                }
            }
            break;
        }
        case CmdDeleteAnnotation:
            // A dialog owns the keyboard. As orig: the annotation under the
            // cursor (or the caret), else the selected one.
            if (DialogsAccelTable(win) != DialogAccels::All || !tab) {
                break;
            }
            if (Annotation* annot = PointerAnnotation(win)) {
                DeleteAnnotationAndUpdateUI(tab, annot);
            } else if (tab->selectedAnnotation) {
                DeleteAnnotationAndUpdateUI(tab, tab->selectedAnnotation);
            }
            break;

        case CmdCreateAnnotHighlight:
        case CmdCreateAnnotSquiggly:
        case CmdCreateAnnotStrikeOut:
        case CmdCreateAnnotUnderline:
        case CmdCreateAnnotText:
        case CmdCreateAnnotFreeText:
        case CmdCreateAnnotStamp:
        case CmdCreateAnnotCaret:
        case CmdCreateAnnotSquare:
        case CmdCreateAnnotLine:
        case CmdCreateAnnotCircle:
        case CmdCreateAnnotPolygon:
        case CmdCreateAnnotPolyLine:
        case CmdInkHighlighter:
        case CmdCreateAnnotInk:
        case CmdCreateAnnotRedact:
        case CmdCreateAnnotFileAttachment:
        case CmdAnnotationHighlightBrush:
            // the id the user invoked, not the one it maps to: a custom command
            // carries the color / openedit arguments
            ExecuteAnnotCreateCmd(win, invokedCmdId, false, Point{});
            break;

        case CmdAddComment:
            // the text selection becomes a commented highlight, else the
            // selected annotation's comment is edited
            if (tab && tab->selectionOnPage) {
                ExecuteAnnotCreateCmd(win, invokedCmdId, false, Point{});
            } else if (tab) {
                AddCommentToAnnotation(win, tab->selectedAnnotation);
            }
            break;

        case CmdInkEraser:
            StartAnnotationPlacement(win, invokedCmdId);
            break;

        case CmdInsertBlankPage:
            InsertBlankPageInTab(tab);
            break;

        case CmdRotatePdfPageLeft:
            RotatePageInTab(tab, -90);
            break;

        case CmdRotatePdfPageRight:
            RotatePageInTab(tab, 90);
            break;

        case CmdInsertTextSnippet:
        case CmdInsertTextStamp:
            InsertTextSnippet(win, cmd, Point{});
            break;

        case CmdUndo:
        case CmdRedo:
            UndoRedoInTab(tab, cmdId == CmdRedo);
            break;

        case CmdViewAsHex:
            ViewTabAsHex(tab);
            break;

        case CmdDuplicateInNewTab:
            if (tab && !tab->IsAboutTab() && win->IsDocLoaded()) {
                DuplicateTabInNewTab(tab);
            }
            break;

        case CmdNewWindow:
            CreateAndShowMainWindow(nullptr);
            return;

        case CmdDuplicateInNewWindow:
            DuplicateTabInNewWindow(tab);
            return;

        case CmdReloadDocument:
            ReloadDocument(win, false);
            break;

#if IS_DEBUG
        case CmdDebugStartStressTest: {
            // TODO: ideally would ask user for the cmd-line args but this will do
            Flags f;
            f.stressTestPath = str::Dup(GetPermArena(), StrL("docs/test"));
            f.stressRandomizeFiles = true;
            f.stressTestMax = 25;
            StartStressTest(&f, win);
            return;
        }
#endif

        case CmdOpenNextFileInFolder:
            OpenNextPrevFileInFolder(win, true);
            return;

        case CmdOpenPrevFileInFolder:
            OpenNextPrevFileInFolder(win, false);
            return;

        case CmdNavigateFilesInFolder:
            ShowNavFilesInFolder(win, {}, false);
            return;

        case CmdToggleFilePicker:
            ToggleFilePicker();
            break;

        case CmdTabGroupSave:
            ShowSaveTabGroupDialog(win);
            break;

        case CmdTabGroupRestore:
            ShowOpenTabGroupDialog(win);
            break;

        case CmdFavoriteShowInTab:
            ToggleFavoritesTab(win);
            break;

        case CmdEditFavorites:
            ShowEditFavoritesDialog(win);
            break;

        case CmdToggleMenuBar:
            ToggleMenuBar(win, false);
            break;

        case CmdTogglePresentationMode:
            TogglePresentationMode(win);
            break;

        case CmdToggleFullscreen:
#if OS_DARWIN
            // The green button enters AppKit's full screen independently of ours.
            if (!win->IsFullScreenOrPresentation() && AppShellExitNativeFullScreen(win)) {
                break;
            }
#endif
            ToggleFullScreen(win);
            break;

        case CmdPresentationBlackBackground:
            if (win->InPresentation()) {
                // toggle: pressing the key again restores the slide (so a
                // presenter remote bound to '.' can black out and back)
                bool isBlack = win->windowMode == WindowMode::PresentationBlack;
                win->ChangePresentationMode(isBlack ? WindowMode::Presentation : WindowMode::PresentationBlack);
            }
            break;

        case CmdPresentationWhiteBackground:
            if (win->InPresentation()) {
                bool isWhite = win->windowMode == WindowMode::PresentationWhite;
                win->ChangePresentationMode(isWhite ? WindowMode::Presentation : WindowMode::PresentationWhite);
            }
            break;

        case CmdToggleLaserPointer:
            // the cursor itself is the feedback, so no notification
            ToggleLaserPointer(win);
            break;

        case CmdStartAutoScroll:
            // start middle-click-style auto-scroll without needing a middle button
            StartAutoScrollAtCursor(win);
            break;

        case CmdToggleAutomaticallyScroll:
            ReadingAutoScrollToggle(win);
            break;

        case CmdAutomaticallyScrollFaster:
            ReadingAutoScrollFaster(win);
            break;

        case CmdAutomaticallyScrollSlower:
            ReadingAutoScrollSlower(win);
            break;

        case CmdCompareWithFile:
        case CmdComparePdfs:
        case CmdNextPdfChange:
        case CmdPrevPdfChange:
        case CmdRevisionOverlay:
        case CmdIncreaseOverlayOpacity:
        case CmdDecreaseOverlayOpacity:
        case CmdAlignOverlay:
        case CmdResetOverlay:
        case CmdSaveOverlay:
        case CmdCloseComparison:
            CompareCommand(win, cmdId);
            break;

        case CmdToggleSplitView:
        case CmdToggleStackedSplit:
        case CmdSplitWithNextTab:
        case CmdSwitchSplitPane:
        case CmdCloseSplitView:
            SplitCommand(win, cmdId);
            break;

        case CmdToggleVerticalTabs:
            ToggleVerticalTabs();
            break;
        case CmdToggleReadMode:
            ToggleReadMode(win);
            break;

        case CmdToggleReadingBar:
            ReadingBarToggle(win);
            break;

        case CmdMeasure:
            ToggleMeasurement(win);
            break;

        case CmdToggleReadingBarInvert:
            ReadingBarToggleInvert(win);
            break;

        case CmdToggleCaption:
            ToggleCaption(cmd);
            break;

        case CmdToggleSidebarAutoHide:
            ToggleSidebarAutoHide(cmd);
            break;

        case CmdToggleToolbar:
            if (GetCommandArg(cmd, kCmdArgState)) {
                // explicit state: on -> show (pinned), off -> hide
                bool on = GetCommandBoolArg(cmd, kCmdArgState, true);
                int mode = on ? kToolbarShow : kToolbarHide;
                if (win->IsFullScreen()) {
                    SetFullscreenToolbarMode(mode);
                } else {
                    SetToolbarMode(mode);
                }
                for (MainWindow* w : gWindows) {
                    ShowOrHideToolbar(w);
                    AppShellSyncCanvasSize(w);
                    LayoutProbeNote(w);
                }
                ScheduleSaveSettings();
            } else {
                OnMenuViewShowHideToolbar(win);
            }
            break;

        case CmdToggleToolbarShowReadAloud: {
            bool show = !gSettings->toolbarShowReadAloud;
            if (GetCommandArg(cmd, kCmdArgState)) {
                show = GetCommandBoolArg(cmd, kCmdArgState, true);
            }
            gSettings->toolbarShowReadAloud = show;
            for (MainWindow* w : gWindows) {
                ToolbarUpdateStateForWindow(w, true);
            }
            ScheduleSaveSettings();
            break;
        }

        case CmdGoToNextPage:
        case CmdGoToPrevPage: {
            if (!win->IsDocLoaded()) {
                break;
            }
            int n = GetCommandIntArg(cmd, kCmdArgN, 1);
            for (int i = 0; i < n; i++) {
                if (cmdId == CmdGoToPrevPage) {
                    ctrl->GoToPrevPage();
                } else {
                    ctrl->GoToNextPage();
                }
            }
            OnDocumentVerticalScrollIntent(win, cmdId == CmdGoToNextPage);
            break;
        }

        case CmdGoToPrevChapter:
        case CmdGoToNextChapter:
            if (win->IsDocLoaded()) {
                GoToAdjacentChapter(win, cmdId == CmdGoToNextChapter);
            }
            break;

        case CmdGoToFirstPage:
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, ScrollMsg::Top, 0);
                break;
            }
            if (win->IsDocLoaded()) {
                ctrl->GoToFirstPage();
                OnDocumentVerticalScrollIntent(win, false);
            }
            break;

        case CmdGoToLastPage:
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, ScrollMsg::Bottom, 0);
                break;
            }
            if (win->IsDocLoaded()) {
                if (!ctrl->GoToLastPage()) {
                    CanvasOnVScroll(win, ScrollMsg::Bottom);
                }
                OnDocumentVerticalScrollIntent(win, true);
            }
            break;

        case CmdGoToPage:
            OnMenuGoToPage(win);
            break;

        case CmdScrollUp:
        case CmdScrollDown: {
            if (!win->IsDocLoaded()) {
                break;
            }
            if (dm && dm->NeedVScroll() && dm->GetZoomVirtual() != kZoomFitContent) {
                int n = GetCommandIntArg(cmd, kCmdArgN, 1);
                for (int i = 0; i < n; i++) {
                    CanvasOnVScroll(win, cmdId == CmdScrollUp ? ScrollMsg::LineUp : ScrollMsg::LineDown);
                }
            } else if (cmdId == CmdScrollUp) {
                // in single page view or fit content, scrolls by page
                ctrl->GoToPrevPage(true);
                OnDocumentVerticalScrollIntent(win, false);
            } else {
                ctrl->GoToNextPage();
                OnDocumentVerticalScrollIntent(win, true);
            }
            break;
        }

        case CmdScrollUpHalfPage:
        case CmdScrollDownHalfPage: {
            if (!win->IsDocLoaded()) {
                break;
            }
            bool up = cmdId == CmdScrollUpHalfPage;
            int currentPos = CanvasScrollPosV(win);
            CanvasOnVScroll(win, up ? ScrollMsg::HalfPageUp : ScrollMsg::HalfPageDown);
            if (CanvasScrollPosV(win) == currentPos) {
                if (up) {
                    ctrl->GoToPrevPage(true);
                } else {
                    ctrl->GoToNextPage();
                }
                OnDocumentVerticalScrollIntent(win, !up);
            }
            break;
        }

        case CmdScrollUpPage:
        case CmdScrollDownPage: {
            if (!win->IsDocLoaded()) {
                break;
            }
            bool up = cmdId == CmdScrollUpPage;
            int currentPos = CanvasScrollPosV(win);
            if (ctrl->GetZoomVirtual() != kZoomFitContent) {
                CanvasOnVScroll(win, up ? ScrollMsg::PageUp : ScrollMsg::PageDown);
            }
            if (CanvasScrollPosV(win) == currentPos) {
                if (up) {
                    ctrl->GoToPrevPage(true);
                } else {
                    ctrl->GoToNextPage();
                }
                OnDocumentVerticalScrollIntent(win, !up);
            }
            break;
        }

        case CmdScrollLeft:
        case CmdScrollRight: {
            if (!win->IsDocLoaded()) {
                break;
            }
            bool right = cmdId == CmdScrollRight;
            if (dm && dm->NeedHScroll()) {
                int n = GetCommandIntArg(cmd, kCmdArgN, 1);
                for (int i = 0; i < n; i++) {
                    CanvasOnHScroll(win, right ? ScrollMsg::LineRight : ScrollMsg::LineLeft);
                }
            } else if (dm) {
                // manga (R2L): Left advances, Right goes back (issue #3964)
                bool goNext = right != dm->GetDisplayR2L();
                dm->GoToPageHorizontal(right);
                OnDocumentVerticalScrollIntent(win, goNext);
            } else if (right) {
                ctrl->GoToNextPage();
                OnDocumentVerticalScrollIntent(win, true);
            } else {
                ctrl->GoToPrevPage();
                OnDocumentVerticalScrollIntent(win, false);
            }
            break;
        }

        case CmdScrollLeftPage:
            CanvasOnHScroll(win, ScrollMsg::PageLeft);
            break;

        case CmdScrollRightPage:
            CanvasOnHScroll(win, ScrollMsg::PageRight);
            break;

        case CmdZoomFitWidthAndContinuous:
            ChangeZoomLevel(win, kZoomFitWidth, true);
            break;

        case CmdZoomFitPageAndSinglePage:
            ChangeZoomLevel(win, kZoomFitPage, false);
            break;

        case CmdZoomOut:
        case CmdZoomIn: {
            if (!win->IsDocLoaded()) {
                break;
            }
            float towards = (cmdId == CmdZoomIn) ? kZoomMax : kZoomMin;
            float zoom = ctrl->GetNextZoomStep(towards);
            SmartZoom(win, zoom, nullptr, true);
            break;
        }

        case CmdZoom6400:
        case CmdZoom3200:
        case CmdZoom1600:
        case CmdZoom800:
        case CmdZoom400:
        case CmdZoom200:
        case CmdZoom150:
        case CmdZoom125:
        case CmdZoom100:
        case CmdZoom50:
        case CmdZoom25:
        case CmdZoom12_5:
        case CmdZoom8_33:
        case CmdZoomFitPage:
        case CmdZoomFitWidth:
        case CmdZoomFitHeight:
        case CmdZoomFitByOrientation:
        case CmdZoomFitContent:
        case CmdZoomFitVisible:
        case CmdZoomShrinkToFit:
        case CmdZoomActualSize:
            OnMenuZoom(win, cmdId);
            break;

        case CmdSinglePageView:
            SetPageColumns(win, 1);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdFacingView:
            SetPageColumns(win, 2);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdBookView:
            SwitchToDisplayMode(win, DisplayMode::BookView, true);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdSetColumns: {
            int columns = GetCommandIntArg(cmd, kCmdArgN, 0);
            if (columns >= 1) {
                SetPageColumns(win, columns);
                ShowViewModeNotification(win, cmdId);
            }
            break;
        }

        case CmdConfigureView:
            ShowConfigureViewDialog(win);
            break;

        case CmdToggleAutomaticColumns:
            ToggleAutomaticColumns(win);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdToggleContinuousView:
            ToggleContinuousView(win);
            break;

        case CmdToggleMangaMode:
            ToggleMangaMode(win);
            break;

        case CmdToggleFacingStepOne:
            ToggleFacingStepOne(win);
            break;

        case CmdToggleMirror:
            ToggleMirror(win);
            break;

        case CmdCountWords:
            CountWordsInDoc(win);
            break;

        case CmdShowSelectedText:
            ShowSelectedText(win);
            break;

        case CmdMinimizeWindow:
            AppShellMinimizeWindow(win);
            break;

        case CmdToggleAutoRotateWidePages:
            ToggleAutoRotateWidePages();
            break;

        case CmdRotateLeft:
            if (dm) {
                dm->RotateBy(-90);
            }
            break;

        case CmdRotateRight:
            if (dm) {
                dm->RotateBy(90);
            }
            break;

        case CmdToggleUniformPageWidth:
            if (dm) {
                ScrollState state = dm->GetScrollState();
                dm->SetUniformPageWidth(!dm->GetUniformPageWidth());
                dm->Relayout(dm->GetZoomVirtual(), dm->GetRotation());
                dm->SetScrollState(state);
            }
            break;

        case CmdToggleTrimEmptyMargins:
            if (dm) {
                ScrollState state = dm->GetScrollState();
                dm->SetTrimEmptyMargins(!dm->GetTrimEmptyMargins());
                dm->SetScrollState(state);
            }
            break;

        case CmdToggleTrimTopBottom:
            if (dm) {
                ScrollState state = dm->GetScrollState();
                dm->SetTrimTopBottom(!dm->GetTrimTopBottom());
                dm->SetScrollState(state);
            }
            break;

        case CmdToggleTrimHeadersFooters:
            if (dm) {
                ScrollState state = dm->GetScrollState();
                dm->SetTrimHeadersFooters(!dm->GetTrimHeadersFooters());
                dm->SetScrollState(state);
            }
            break;

        case CmdTrimHeadersFootersDialog:
            ShowTrimHeadersFootersDialog(win);
            break;

        case CmdToggleFreePan:
            if (dm) {
                ScrollState state = dm->GetScrollState();
                dm->SetFreePan(!dm->GetFreePan());
                dm->SetScrollState(state);
            }
            break;

        case CmdToggleZoom:
            win->ToggleZoom();
            break;

        case CmdZoomToSelection:
            ZoomToSelection(win);
            break;

        case CmdTrimPagesToSelection:
            TrimPagesToSelection(win);
            break;
        case CmdBatchCropPages:
            CropPagesToSelection(win, CropSelectionScope::Batch);
            break;
        case CmdAddPdfBookmark:
            RunPdfBookmarkCommand(win, nullptr, cmdId);
            break;
        case CmdCropCurrentPage:
            CropPagesToSelection(win, CropSelectionScope::CurrentPage);
            break;
        case CmdLockSelectionRatio:
            win->lockSelectionRatio = !win->lockSelectionRatio;
            break;
        case CmdToggleCropPreview:
            ToggleCropPreview(win);
            break;

        case CmdShowWholePages:
            ShowWholePages(win);
            break;

        case CmdSaveTrimmedPagesAs:
            SaveTrimmedPagesAs(win);
            break;

        case CmdToggleReadColumns:
            ToggleReadColumns(win);
            break;

        case CmdToggleColumnsWholePage:
            if (win->AsFixed()) {
                win->AsFixed()->ToggleColumnsWholePage();
            }
            break;

        case CmdNavigateBack:
            if (ctrl) {
                ctrl->Navigate(-1);
            }
            break;

        case CmdNavigateForward:
            if (ctrl) {
                ctrl->Navigate(1);
            }
            break;

        case CmdNavigateThumbnail:
            RunCommandPalette(win, Str(kPalettePrefixThumbnails), 0);
            break;

        case CmdToggleThumbnails:
            SidebarToggleThumbnails(win);
            break;

        case CmdToggleLayers:
            SidebarToggleLayers(win);
            break;

        case CmdShowSignatures:
            SidebarShowSignatures(win);
            break;

        // swaps the page colors for this session, whatever they are and
        // whatever the theme is (orig's comment: issue #5887)
        case CmdInvertColors:
            SetInvertPageColors(!GetInvertPageColors());
            UpdateDocumentColors();
            break;

        case CmdToggleNightLight:
            gSettings->fixedPageUI.nightLight = !gSettings->fixedPageUI.nightLight;
            UpdateDocumentColors();
            ScheduleSaveSettings();
            break;

        case CmdToggleGrayscale:
            gSettings->fixedPageUI.grayscale = !gSettings->fixedPageUI.grayscale;
            UpdateDocumentColors();
            ScheduleSaveSettings();
            break;

        case CmdTogglePreservePdfImages:
            SetPreservePdfImagesInDarkMode(!GetPreservePdfImagesInDarkMode());
            UpdateDocumentColors();
            break;

        case CmdToggleLightDarkTheme:
            ToggleLightDarkTheme();
            ScheduleSaveSettings();
            break;

        case CmdToggleLineWeights:
        case CmdIncreaseLineWeight:
        case CmdDecreaseLineWeight:
            ChangeLineWeight(win, cmdId);
            break;

        case CmdToggleEngineeringDrawingEnhance:
            if (dm) {
                EngineMupdfToggleCadEnhance(dm->GetEngine());
                MainWindowRerender(win);
            }
            break;

        case CmdToggleShowAnnotations:
        case CmdShowAnnotations:
        case CmdHideAnnotations: {
            if (!tab) {
                break;
            }
            bool hide = !tab->hideAnnotations;
            if (cmdId == CmdShowAnnotations) {
                hide = false;
            } else if (cmdId == CmdHideAnnotations) {
                hide = true;
            }
            if (hide == tab->hideAnnotations) {
                break;
            }
            tab->hideAnnotations = hide;
            EngineBase* engine = tab->GetEngine();
            if (engine) {
                engine->hideAnnotations = hide;
            }
            MainWindowRerender(win);
            break;
        }

        case CmdToggleLinks:
            gSettings->showLinks = !gSettings->showLinks;
            RedrawAllWindows();
            break;

        case CmdToggleImages:
            ToggleShowImageOutlines();
            RedrawAllWindows();
            break;

        case CmdToggleTransparencyGrid:
            ToggleTransparencyGrid();
            RedrawAllWindows();
            break;

        case CmdDebugShowFitContentArea:
            ToggleShowFitContentArea();
            RedrawAllWindows();
            break;

        case CmdTogglePageBoxes:
            win->showPageBoxes = !win->showPageBoxes;
            win->RedrawAll(true);
            break;

        case CmdTogglePageInfo:
            TogglePageInfoHelper(win);
            break;

        case CmdToggleCursorPosition:
            ToggleCursorPositionInDoc(win);
            break;

        case CmdToggleHighlightFormFields:
            gSettings->highlightFormFields = !gSettings->highlightFormFields;
            RedrawAllWindows();
            break;

        case CmdToggleDisableLinks:
            gSettings->disableLinks = !gSettings->disableLinks;
            ScheduleSaveSettings();
            if (gSettings->disableLinks) {
                for (MainWindow* w : gWindows) {
                    RefHoverHide(w->refHover);
                    StopKeyboardLinkFollowing(w);
                }
            }
            break;

        case CmdToggleHoverPreview:
            if (gSettings->citationHoverDelay < 0) {
                gSettings->citationHoverDelay = kDefaultCitationHoverDelay;
            } else {
                gSettings->citationHoverDelay = -1;
                for (MainWindow* w : gWindows) {
                    RefHoverHide(w->refHover);
                }
            }
            ScheduleSaveSettings();
            break;

        case CmdCopyLocationToClipboard:
            CopyLocationToClipboard(win, tab);
            break;

        // ng: orig's CopySelectionInTabToClipboard, minus the focused edit box.
        // A text selection wins. Otherwise Ctrl+C copies the selected annotation.
        case CmdCopySelection: {
            if (CommandPaletteHandleCommand(win, cmdId)) {
                break;
            }
            // while the translation tip is up, Ctrl+C copies the translation
            Str tipText;
            Rect tipAnchor;
            if (TranslateTipFor(win, tipText, tipAnchor)) {
                CopyTextToClipboard(win, tipText);
                break;
            }
            if (!tab || !HasPermission(Perm::CopySelection)) {
                break;
            }
            if (tab->AsBrowser()) {
                tab->AsBrowser()->CopySelection();
                break;
            }
            if (tab->selectionOnPage) {
                CopySelectionToClipboard(win);
                break;
            }
            if (win->pdfAnnotationsToolbarEnabled && tab->selectedAnnotation) {
                CopyAnnotationToClipboard(win, tab->selectedAnnotation, false);
            }
            break;
        }

        case CmdSelectAll:
            if (!CommandPaletteHandleCommand(win, cmdId)) {
                OnSelectAll(win);
            }
            break;

        case CmdSelectCurrentPage:
            OnSelectCurrentPage(win);
            break;

        case CmdToggleKeyboardLinkFollowing:
            ToggleKeyboardLinkFollowing(win);
            break;

        case CmdFindInFiles:
            ShowFindInFiles(win);
            break;

        case CmdFindSidebar:
            DockFindOnLeft(win);
            break;
        case CmdFindHistory:
        case CmdFindFirst:
            // orig: Ctrl+F on the start page filters the file list instead
            if (win->IsCurrentTabAbout()) {
                HomePageFocusSearch(win);
            } else {
                FindFirst(win);
                if (cmdId == CmdFindHistory) {
                    FindEditShowHistory(win);
                }
            }
            break;

        case CmdFindNext:
            FindNext(win);
            break;

        case CmdFindPrev:
            FindPrev(win);
            break;

        case CmdFindToggleMatchCase:
            FindToggleMatchCase(win);
            break;

        case CmdFindToggleMatchWholeWord:
            FindToggleMatchWholeWord(win);
            break;
        case CmdFindToggleWildcards:
            FindToggleWildcards(win);
            break;

        case CmdFindNextSel:
            FindSelection(win, TextSearch::Direction::Forward);
            break;

        case CmdFindPrevSel:
            FindSelection(win, TextSearch::Direction::Backward);
            break;

        case CmdSelectTextViaKeyboard:
            ToggleSelectTextWithKeyboard(win);
            break;

        case CmdToggleTextSelecting:
            ToggleTextSelecting(win);
            break;

        // no default shortcut: Ctrl+Shift+Left / Right and friends are taken, so
        // these exist for the user to bind in the Shortcuts settings (#5922)
        case CmdExtendSelectionCharLeft:
            ExtendTextSelection(win, TextSelectUnit::Glyph, -1);
            break;

        case CmdExtendSelectionCharRight:
            ExtendTextSelection(win, TextSelectUnit::Glyph, 1);
            break;

        case CmdExtendSelectionWordLeft:
            ExtendTextSelection(win, TextSelectUnit::Word, -1);
            break;

        case CmdExtendSelectionWordRight:
            ExtendTextSelection(win, TextSelectUnit::Word, 1);
            break;

        // no default shortcut: for binding caret keys elsewhere (#6539)
        case CmdCaretUp:
        case CmdCaretDown:
        case CmdCaretLeft:
        case CmdCaretRight:
        case CmdCaretWordLeft:
        case CmdCaretWordRight:
        case CmdCaretLineStart:
        case CmdCaretLineEnd:
        case CmdCaretPageUp:
        case CmdCaretPageDown:
        case CmdCaretDocStart:
        case CmdCaretDocEnd:
            if (int fallback = RunCaretCmd(win, cmdId, CanvasShiftPressed())) {
                ExecuteCmd(win, fallback);
            }
            break;

        case CmdToggleSidebar:
            ToggleSidebar(win);
            break;

        case CmdToggleBookmarks:
        case CmdToggleTableOfContents:
            ToggleTocBox(win);
            break;

        case CmdFavoriteToggle:
            ToggleFavorites(win);
            break;

        case CmdGoToHomePage:
            GoToHomeTab(win);
            break;

        case CmdNewTab:
            AddExtraHomeTab(win);
            break;

        case CmdFavoriteAdd:
            AddFavoriteForCurrentPage(win);
            break;

        case CmdFavoriteDel:
            if (ctrl) {
                DelFavorite(ctrl->GetFilePath(), win->currPageNo, ctrl);
            }
            break;

        case CmdToggleFavoritesSort:
            ToggleSortFavoritesByName();
            break;

        case CmdGoToNextFavorite:
            GoToNextFavorite(win, true);
            break;

        case CmdGoToPrevFavorite:
            GoToNextFavorite(win, false);
            break;

        case CmdExpandAll:
            TocExpandAll(win);
            break;

        case CmdCollapseAll:
            TocCollapseAll(win);
            break;

        case CmdTocExpandToLevel1:
            TocExpandToLevel(win, 1);
            break;

        case CmdTocExpandToLevel2:
            TocExpandToLevel(win, 2);
            break;

        case CmdTocExpandToLevel3:
            TocExpandToLevel(win, 3);
            break;

        case CmdTocCollapseSameLevel:
            TocCollapseSameLevel(win, SidebarTocSelection(win));
            break;

        case CmdTocExpandChapter:
            TocExpandChapter(win, SidebarTocSelection(win));
            break;

        case CmdTocCollapseChapter:
            TocCollapseChapter(win, SidebarTocSelection(win));
            break;

        case CmdExpandToCurrentPage:
            ExpandTocToCurrentPage(win);
            break;

        case CmdAutoGenerateTOC: {
            DisplayModel* fixed = win->AsFixed();
            if (!fixed) {
                break;
            }
            win->CurrentTab()->showToc = true;
            fixed->StartHeadingToc(HeadingTocStart::Always);
            if (!EngineMupdfHeadingTocPending(fixed->GetEngine())) {
                SetTocVisibility(win, true);
            }
            break;
        }

        case CmdZoomCustom: {
            // a zoom-strip level carries the percent; the menu command does not
            if (cmd && cmd->firstArg) {
                SmartZoom(win, cmd->firstArg->floatVal, nullptr, true);
            } else {
                ShowCustomZoomDialog(win);
            }
            break;
        }

        case CmdChangeScrollbar:
            ShowChangeScrollbarDialog(win);
            break;

        case CmdChangeLanguage:
            ShowChangeLanguageDialog(win);
            break;

        case CmdCustomizeToolbar:
            ShowCustomizeToolbarDialog(win);
            break;

        case CmdManageStamps:
            ShowManageStampsDialog(win);
            break;

        case CmdChangeTheme:
            ShowChangeThemeDialog(win);
            break;

        case CmdSetDocumentColorsFollowTheme:
            if (!RunDocColorsFollowThemeCmd(cmd)) {
                ShowSetDocumentColorsFollowThemeDialog(win);
            }
            break;

        case CmdSetMouseMode:
            RunSetMouseModeCmd(win, cmd);
            break;

        case CmdSetToolbarMode:
            RunSetToolbarModeCmd(win, cmd);
            break;

        case CmdChangeBackgroundColor:
            ShowChangeBackgroundColorDialog(win);
            break;

        case CmdAdjustBrightness:
        case CmdAdjustContrast:
            ShowBrightnessContrastDialog(win);
            break;

        case CmdSetTabColor:
            ShowSetTabColorDialog(win, tab);
            break;

        case CmdSetInverseSearch:
            ShowInverseSearchDialog(win);
            break;

        case CmdInvokeInverseSearch:
            InvokeInverseSearch(tab);
            break;

        case CmdToggleInverseSearch:
            // https://github.com/sumatrapdfreader/sumatrapdf/issues/5289
            // allow to temporarily disable invoking tex inverse search
            // with left mouse click
            gDisableInteractiveInverseSearch = !gDisableInteractiveInverseSearch;
            break;

        case CmdChangeEbookSettings:
            ShowEbookSettingsDialog(win);
            break;

        case CmdOptions:
            ShowSettingsDialog(win);
            break;

        case CmdAdvancedSettings:
            ShowAdvancedSettingsDialog(win);
            break;

#if OS_WIN
        case CmdInstallPortable:
            if (CanInstallPortable()) {
                StartAppExit(ExitAction::InstallPortable);
            }
            break;
#endif

#if OS_DARWIN
        case CmdFileAssociations:
            ShowFileAssociationsDialog(win);
            break;
#endif

        case CmdRunPDFScript:
            ShowPDFScriptDialog(win);
            break;

        case CmdConfigureRestrictedUse:
            ShowConfigureRestrictedUseDialog(win);
            break;

        case CmdOpenSettingsFile:
            OpenSettingsFile();
            break;

        case CmdTogglePageGrid:
            TogglePageGrid();
            RedrawAllWindows();
            break;

        case CmdConfigurePageGrid:
            ShowPageGridDialog(win);
            break;

        case CmdToggleKeyboardHelp:
            ToggleKeyboardHelp(win);
            break;

        case CmdHelpOpenManual:
            ToggleDocumentationWindow();
            break;

        case CmdHelpOpenManualOnWebsite:
            SumatraLaunchBrowser(Str(kManualURL));
            break;

        case CmdHelpOpenKeyboardShortcuts:
            LaunchDocumentation(StrL("Keyboard-shortcuts"));
            break;

        case CmdHelpVisitWebsite:
            SumatraLaunchBrowser(Str(kWebsiteURL));
            break;
        case CmdReportBug:
        case CmdRequestFeature:
            ShowIssueReportDialog(win, cmdId == CmdReportBug ? IssueReportKind::Bug : IssueReportKind::Feature);
            break;

        case CmdContributeTranslation:
            SumatraLaunchBrowser(Str(kContributeTranslationsURL));
            break;

        case CmdHelpAbout:
            ShowAboutWindow(win);
            break;

        // e.g. [CmdToggleBoolSetting Fullscreen.ShowMenubar] in Shortcuts
        case CmdToggleBoolSetting: {
            Str settingName = GetCommandStringArg(cmd, kCmdArgName, {});
            if (len(settingName) == 0) {
                MaybeDelayedWarningNotification(StrL(
                    "CmdToggleBoolSetting requires a setting name, e.g. CmdToggleBoolSetting Fullscreen.ShowMenubar"));
                break;
            }
            bool* p = FindSettingsBoolSetting(settingName);
            if (!p) {
                MaybeDelayedWarningNotification(fmt("CmdToggleBoolSetting: unknown boolean setting '%s'", settingName));
                break;
            }
            ToggleSettingsBool(p);
            break;
        }

        case CmdSetTheme: {
            Str theme = GetCommandStringArg(cmd, kCmdArgTheme, {});
            if (len(theme) > 0) {
                SetTheme(theme);
                ScheduleSaveSettings();
            }
            break;
        }

        case CmdExec: {
            Str filter = GetCommandStringArg(cmd, kCmdArgFilter, {});
            Str cmdLine = GetCommandStringArg(cmd, kCmdArgExe, {});
            if (len(cmdLine) > 0 && CanAccessDisk()) {
                RunWithExe(tab, cmdLine, filter);
            }
            break;
        }

        case CmdRemoveDeletedFilesFromHistory:
            RemoveDeletedFilesFromHistory(win);
            break;

        // ng: orig clears on a worker and reports progress; the history is a
        // vector in gSettings, so clearing it is fast enough to do here
        case CmdClearHistory: {
            Vec<FileState*>* states = FileHistoryStates();
            int nFiles = states ? len(*states) : 0;
            FileHistoryClear(true);
            EmptyThumbnailCacheDirectory();
            ScheduleSaveSettings();
            MaybeRedrawHomePage();
            TempStr msg = fmt(Tr("Cleared history of %d files, deleted thumbnails.").s, nFiles);
            ShowTemporaryNotification(win, msg, kNotif5SecsTimeOut);
            break;
        }

        case CmdShowLog: {
            TempStr path = str::DupTemp(gLogFilePath);
            if (len(path) == 0) {
                path = GetTempFilePathTemp(StrL("slog"));
            }
#if OS_WASM
            // no program to show it in; the user gets the file, e.g. for a bug
            // report, named after what it is
            path = path::JoinTemp(GetTempDirPathTemp(), StrL("SumatraPDF-log.txt"));
            WriteCurrentLogToFile(path);
            WasmDownloadFile(path);
#else
            WriteCurrentLogToFile(path);
            LaunchFileIfExists(path);
#endif
            break;
        }

        // ng: one crashinfo folder for all builds
        case CmdDebugShowCrashMiniDumps: {
            TempStr dir = GetCrashInfoDirTemp();
            if (!dir::Exists(dir)) {
                ShowTemporaryNotification(win, fmt("No crash reports in %s", dir), kNotif5SecsTimeOut);
                break;
            }
            OpenPathInDefaultFileManager(dir);
            break;
        }

        case CmdDebugSaveSettings:
            SaveSettingsNow();
            break;

        case CmdDebugShowDownloadedFonts:
            ShowTextInWindow(win, StrL("SumatraPDF - Fonts"), DownloadedFontsReportTemp());
            break;

#if OS_WIN
        // open the OS "Open with" / Default apps UI for this extension
        case CmdFixDefaultApp: {
            Str ext = GetCommandStringArg(cmd, kCmdArgExt, {});
            if (len(ext) > 0) {
                LaunchDefaultAppDialogForExtension(ext);
            }
            break;
        }
#endif

        case CmdDebugTogglePredictiveRender:
            // no notification: the command palette shows the state it will
            // switch to, so announcing the same thing again is redundant
            gPredictiveRender = !gPredictiveRender;
            break;

        case CmdDebugToggleRenderInfo:
            ToggleRenderInfoWindow();
            break;

        case CmdDebugToggleCacheInfo:
            ToggleCacheInfoWindow();
            break;

        case CmdDebugToggleDpiOverride:
#if OS_WIN
            AppShellToggleDpiOverride();
#endif
            break;

        case CmdDebugToggleRtl:
            gForceRtl = !gForceRtl;
            AppShellSyncDirection();
            for (MainWindow* w : gWindows) {
                RebuildMenuBar(w);
                w->RedrawAll(true);
            }
            break;

        case CmdDebugShowNotif:
            ShowDebugNotifications(win);
            break;

        case CmdDebugCorruptMemory:
            DebugCorruptMemory();
            break;

        case CmdDebugCrashMe:
            CrashMe();
            break;

        case CmdCheckUpdate:
            StartAsyncUpdateCheck(win, UpdateCheck::UserInitiated);
            break;

        case CmdInstallPrereleaseUpdate:
            DownloadAndInstallPendingUpdate(win);
            break;

        case CmdScreenshot:
#if OS_WIN
            ShowScreenshotPicker(AppShellNativeHwnd(win));
#else
            TakeScreenshots(win);
#endif
            break;

        case CmdSetScreenshotHotkey:
            ShowSetScreenshotHotkeyDialog(win);
            break;

        case CmdCopySelectionAsImage:
            CopySelectionAsImage(win);
            break;

        case CmdCopyTextFromScannedRegion:
            CopyScannedRegionText(win, GetCommandStringArg(cmd, kCmdArgOcrLanguage, {}));
            break;
        case CmdRecognizeTextOnPage:
            RecognizeTextOnPage(win, GetCommandStringArg(cmd, kCmdArgOcrLanguage, {}));
            break;
        case CmdRedoPageOcr:
            RedoPageOcr(win, GetCommandStringArg(cmd, kCmdArgOcrPages, {}),
                        GetCommandStringArg(cmd, kCmdArgOcrLanguage, {}));
            break;
        case CmdRecognizeTextRange:
            RecognizeTextRange(win, GetCommandStringArg(cmd, kCmdArgOcrPages, {}),
                               GetCommandStringArg(cmd, kCmdArgOcrLanguage, {}));
            break;
        case CmdToggleAutoOcr:
            ToggleAutoOcr(win);
            break;
        case CmdSearchScannedPages:
            SearchScannedPages(win);
            break;
        case CmdChooseOcrLanguage:
            ShowOcrLanguageDialog(win);
            break;
        case CmdChooseOcrEngine:
            ShowOcrEngineDialog(win);
            break;
        case CmdOcrLanguageSetup:
            ShowOcrLanguageSetup(win, GetCommandStringArg(cmd, kCmdArgOcrLanguage, {}));
            break;
        case CmdCancelPageOcr:
            CancelPageOcr(win);
            break;
        case CmdShowOcrResults:
            ShowOcrResultsDialog(win);
            break;
        case CmdShowScannedRegionText:
            ShowScannedRegionText(win);
            break;

        case CmdTranslateSelection:
            ShowSelectionTranslateDialog(tab, TranslateEngine::Default);
            break;

        case CmdTranslateSelectionTooltip:
            ShowTranslateTip(tab);
            break;

        case CmdTranslateSelectionWithGoogle:
            ShowSelectionTranslateDialog(tab, TranslateEngine::Google);
            break;

        case CmdTranslateSelectionWithDeepL:
            ShowSelectionTranslateDialog(tab, TranslateEngine::DeepL);
            break;

        case CmdTranslateSelectionWithGrokBuild:
            ShowSelectionTranslateDialog(tab, TranslateEngine::Grok);
            break;

        case CmdTranslateSelectionWithClaudeCode:
            ShowSelectionTranslateDialog(tab, TranslateEngine::Claude);
            break;

        case CmdTranslateSelectionWithOpenAICodex:
            ShowSelectionTranslateDialog(tab, TranslateEngine::Codex);
            break;

        case CmdTranslateSelectionWithAntiGravity:
            ShowSelectionTranslateDialog(tab, TranslateEngine::AntiGravity);
            break;

        case CmdSearchSelectionWithGoogle:
            LaunchBrowserWithSelection(tab, StrL("https://www.google.com/search?q=${selection}"));
            break;

        case CmdSearchSelectionWithBing:
            LaunchBrowserWithSelection(tab, StrL("https://www.bing.com/search?q=${selection}"));
            break;

        case CmdSearchSelectionWithWikipedia:
            LaunchBrowserWithSelection(tab, StrL("https://wikipedia.org/w/index.php?search=${selection}"));
            break;

        case CmdSearchSelectionWithGoogleScholar:
            LaunchBrowserWithSelection(tab, StrL("https://scholar.google.com/scholar?q=${selection}"));
            break;

        case CmdSearchGoogleLens:
            SearchWithGoogleLens(tab);
            break;

        case CmdSearchGoogleLensPage:
            SearchGoogleLensPage(tab, tab && tab->ctrl ? tab->ctrl->CurrentPageNo() : 0);
            break;

        case CmdSearchGoogleLensImage:
            SearchGoogleLensImage(tab, nullptr);
            break;

        case CmdAIChatWithClaudeCode:
            OnAIChatToggle(win, (int)AIChatBackend::Claude);
            break;

        case CmdAIChatWithGrokBuild:
            OnAIChatToggle(win, (int)AIChatBackend::Grok);
            break;

        case CmdAIChatWithOpenAICodex:
            OnAIChatToggle(win, (int)AIChatBackend::Codex);
            break;

        case CmdAIChatWithCustomAPI:
            OnAIChatToggle(win, (int)AIChatBackend::CustomAPI);
            break;

        case CmdToggleAIChat:
            OnAIChatToggleCurrent(win);
            break;

        case CmdAIChatWithAntiGravity:
            OnAIChatToggle(win, (int)AIChatBackend::AntiGravity);
            break;

        case CmdSaveImage:
            ShowImageEditWindow(win, ImageEditMode::Save, CurrentImageTabPathTemp(win));
            break;

        case CmdCropImage:
            ShowImageEditWindow(win, ImageEditMode::Crop, CurrentImageTabPathTemp(win));
            break;

        case CmdResizeImage:
            ShowImageEditWindow(win, ImageEditMode::Resize, CurrentImageTabPathTemp(win));
            break;

        case CmdConvertImageToPdf:
            ShowImageEditWindow(win, ImageEditMode::Save, CurrentImageTabPathTemp(win), nullptr,
                                /* selectPdf */ true);
            break;

        case CmdSignDocument: {
            bool certify = cmd && GetCommandBoolArg(cmd, kCmdArgCertify, false);
            ShowSignDocumentDialog(win, {}, false, certify ? kPdfCertifyNoChanges : 0);
            break;
        }

        case CmdCreateAnnotImageFromClipboard:
#if OS_WASM
            if (ReadClipboardImage(win, ClipboardImageUse::Stamp)) {
                break;
            }
#endif
            CreateImageStampFromClipboard(win, Point{});
            break;

        case CmdInsertImage:
            InsertImageFromFile(win, Point{}, ImageStampSource::Prompt);
            break;

        case CmdSignWithImage:
            InsertImageFromFile(win, Point{}, ImageStampSource::Signature);
            break;

        case CmdPdfBake:
            ShowPdfBakeDialog(win);
            break;

        case CmdConvertToPDF:
            ShowConvertToPdfDialog(win);
            break;

        case CmdConvertEpubToPdf:
            ShowConvertEpubToPdfDialog(win);
            break;

        case CmdConvertCajToPDF:
            ShowConvertCajToPdfDialog(win);
            break;

        case CmdConvertPdfToImages:
            ShowConvertPdfToImagesDialog(win);
            break;

        case CmdPdfCompress:
            ShowPdfCompressDialog(win);
            break;

        case CmdPdfHeadersFooters:
        case CmdPdfPoster:
        case CmdPdfNup:
        case CmdPdfBooklet:
        case CmdPdfResizePages:
        case CmdPdfAddMargins:
        case CmdFindReplace:
        case CmdFindRedact:
        case CmdPdfInterleave:
        case CmdSaveAnnotationPreset:
        case CmdUseAnnotationPreset:
        case CmdReviewAnnotations:
        case CmdPdfEditPageLabels:
        case CmdPdfReplacePages:
            ShowPdfLayoutDialog(win, cmdId);
            break;

        case CmdAdjustPdfPages:
            ShowPdfAdjustDialog(win);
            break;

        case CmdSaveSearchablePdf:
            ShowSearchablePdfDialog(win);
            break;

        case CmdPdfWatermark:
            ShowPdfWatermarkDialog(win);
            break;

        case CmdPdfAddPageNumbers:
            ShowPdfPageNumbersDialog(win);
            break;

        case CmdPdfDecompress:
            ShowPdfDecompressDialog(win);
            break;

        case CmdPdfDeletePages:
            ShowPdfDeletePageDialog(win);
            break;

        case CmdImagesToPdf:
            MakePdfFromImages(win);
            break;

        case CmdMergePDF:
            ShowMergePdfDialog(win);
            break;

        case CmdMoveFrameFocus:
            if (!AppShellIsFrameFocused(win)) {
                AppShellFocusFrame(win);
            } else {
                SidebarFocusTop(win);
            }
            break;

        case CmdPdfExtractPages:
            ShowPdfExtractPagesDialog(win);
            break;

        case CmdPdfEncrypt:
            ShowPdfEncryptDialog(win);
            break;

        case CmdPdfDecrypt:
            ShowPdfDecryptDialog(win);
            break;

        case CmdPdfRemovePermissions:
            ShowPdfRemovePermissionsDialog(win);
            break;

        case CmdDocumentExtractText:
            ShowPdfExtractTextDialog(win);
            break;

        case CmdExportMarkdown:
        case CmdExportWord:
        case CmdExportJson:
        case CmdExportExcel:
            ShowDocumentExportDialog(win, cmdId);
            break;

        case CmdExportAnnotations:
            ExportAnnotations(win);
            break;

        case CmdSaveSelectionAsImage:
            ShowSaveSelectionAsImageDialog(win);
            break;

        case CmdPdfShowInfo:
            if (tab && len(tab->filePath) > 0 && CouldBePDFDoc(tab)) {
                TempStr info =
                    EngineMupdfGetPdfInfo(tab->filePath, EngineMupdfToolPasswordTemp(tab->GetEngine(), tab->filePath));
                if (info) {
                    ShowTextInWindow(win, StrL("PDF Info"), info);
                }
            }
            break;

        case CmdShowErrors: {
            EngineBase* engine = dm ? dm->GetEngine() : nullptr;
            if (engine && engine->HasErrors()) {
                // GetErrorsTextTemp is the engine's internal buffer; ShowTextInWindow
                // copies it before returning, so it must not be kept past this frame.
                TempStr text = engine->GetErrorsTextTemp();
                TextWindowOption opt = DocErrorsWindowOption();
                ShowTextInWindow(win, StrL("Errors"), text, &opt);
            }
            break;
        }

        case CmdDocumentShowOutline:
            if (tab && tab->ctrl && tab->ctrl->HasToc()) {
                if (len(tab->filePath) > 0 && CouldBePDFDoc(tab)) {
                    TempStr outline = EngineMupdfGetPdfOutline(tab->filePath);
                    if (outline) {
                        ShowTextInWindow(win, Tr("Document Outline"), outline);
                    }
                } else {
                    TocTree* tocTree = tab->ctrl->GetToc();
                    if (tocTree && tocTree->root) {
                        str::Builder s;
                        TocItemToText(s, tocTree->root, 0);
                        ShowTextInWindow(win, Tr("Document Outline"), ToStr(s));
                    }
                }
            }
            break;

        case CmdProperties:
            if (IsPropertiesDialogVisible()) {
                DeletePropertiesWindow(win);
            } else {
                ShowProperties(win, ctrl);
            }
            break;

        case CmdDefaultEsc:
            AppShellDefaultEsc(win);
            return;

        case CmdExit:
            OnMenuExit();
            return;

        case CmdSumatraPDFWeb:
            ShowSumatraPDFWebDialog(win);
            break;

        // the home page's selected entry
        case CmdLocateFile:
            if (win->IsCurrentTabAbout()) {
                HomePageLocateFile(win, HomePageSelectedFilePathTemp(win));
            }
            break;

        case CmdUploadToServer:
        case CmdDeleteFromServer: {
            Str path = win->IsCurrentTabAbout() ? HomePageSelectedFilePathTemp(win) : Str{};
            if (len(path) == 0) {
                break;
            }
            if (cmdId == CmdUploadToServer) {
                UploadFileToServer(win, path);
            } else {
                DeleteFileFromServer(win, path);
            }
            break;
        }

        default:
            // ng: cmd/port-commands.ts reads this through the automation
            // channel to confirm its static "not handled" list
            gLastCmdFellThrough = true;
            if (tab) {
                logf("ExecuteCmd: %d not handled yet\n", cmdId);
            }
            break;
    }
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    // a held key repeats a command many times a second (scroll, zoom): the menu
    // catches up once the commands pause, or as soon as a menu opens
    win->menuDirty = true;
    AppShellScheduleMenuRebuild(win);
    AppShellInvalidate(win);
}

// ng: orig forwards a context-menu command to FrameOnCommand with the canvas
// point in the WM_COMMAND's LPARAM. There are no window messages here, so the
// commands that need that point come through this instead.
void ExecuteCmdAtPoint(MainWindow* win, int cmdId, Point pt) {
    if (!win || win->isBeingClosed) {
        return;
    }
    CustomCommand* cmd = FindCustomCommand(cmdId);
    int origId = cmd ? cmd->origId : cmdId;
    WindowTab* tab = win->CurrentTab();
    if (origId == CmdReadAloudFromCursorPosition) {
        gLastCmdFellThrough = false;
        ReadAloudAtPoint(tab, pt);
        RebuildMenuBar(win);
        AppShellInvalidate(win);
        return;
    }
    if (origId == CmdCreateAnnotImageFromClipboard) {
#if OS_WASM
        if (ReadClipboardImage(win, ClipboardImageUse::Stamp, pt)) {
            return;
        }
#endif
        CreateImageStampFromClipboard(win, pt);
        return;
    }
    if (origId == CmdInsertImage) {
        InsertImageFromFile(win, pt, ImageStampSource::Prompt);
        return;
    }
    if (origId == CmdSignWithImage) {
        InsertImageFromFile(win, pt, ImageStampSource::Signature);
        return;
    }
    if (origId == CmdInsertTextSnippet || origId == CmdInsertTextStamp) {
        InsertTextSnippet(win, cmd, pt);
        return;
    }
    if (CmdIdToAnnotationType(origId) != AnnotationType::Unknown) {
        ExecuteAnnotCreateCmd(win, cmdId, false, pt);
        return;
    }
    // Delete / Cut / Copy always work on the annotation the menu was opened
    // on, even when the annotation list has a different selection
    DisplayModel* dm = win->AsFixed();
    Annotation* annot = nullptr;
    if (tab && dm) {
        annot = dm->GetAnnotationAtPos(pt, nullptr);
        if (annot) {
            SetSelectedAnnotation(tab, annot);
        } else if (origId == CmdDeleteAnnotation) {
            // A miss must not delete the selection or the hover.
            return;
        }
    }
    // paste reads dragPrevPos; a command sent with a point pastes there
    win->dragPrevPos = pt;
    gMenuAnnot = annot;
    ExecuteCmd(win, cmdId);
    gMenuAnnot = nullptr;
}

// --- startup ----------------------------------------------------------------

// The same file arguments should open the same way on a fresh launch
// and when forwarded to a running instance. -new-window-tabs explicitly
// groups them even if the user's default is separate windows.
static bool OpenEachFileInNewWindow(const Flags& flags) {
    return !flags.inNewWindowTabs && (flags.inNewWindow || (len(flags.fileNames) > 1 && !SettingsUseTabs()));
}

static void ParseCommandLine(Flags& flags, int argc, char** argv) {
    // the perm arena, as orig does: the flags outlive every frame and the
    // temp arena is reset on each one
#if OS_WIN
    (void)argc;
    (void)argv;
    ParseFlags(GetPermArena(), WStr(GetCommandLineW()), flags);
#else
    ParseFlagsArgv(GetPermArena(), argc, argv, flags);
#endif
}

#if OS_WIN

// ─── single instance / reuse instance (orig's, Windows only) ──────────────

// Finds a window of a previously running instance to reuse. Prefers a window on
// the current virtual desktop; if the instance only has windows on other
// desktops, returns one of them and sets *openInNewWindow so the caller opens
// the file in a new window (which Windows places on the current desktop),
// instead of switching to another desktop (#5630). Returns nullptr if we can't
// talk to the previous instance (e.g. it runs elevated and we don't), so the
// caller opens files in this process instead of sending DDE messages that the
// elevated process would never receive.
// a previous instance older than this without a window is not starting up
constexpr i64 kMaxStartingProcessAgeMs = 10 * 1000;

static HWND FindExistingSumatraProcessHwnd(HANDLE* hMutex, bool* openInNewWindow) {
    *openInNewWindow = false;
    // create a unique identifier for this executable and appdata combination
    // (allows independent side-by-side installations)
    TempStr combinedPath = str::JoinTemp(GetSelfExePathTemp(), StrL("|"), GetAppDataDirTemp());
    str::ToLowerInPlace(combinedPath);
    u32 hash = MurmurHash2(combinedPath);
    TempStr mapId = fmt("SumatraPDF-%08x", hash);

    // ~6s, see the retry below
    int retriesLeft = 60;
    DWORD prevProcId = 0;
Retry:
    // use a memory mapping containing a process id as mutex
    HANDLE hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(DWORD), CWStrTemp(mapId));
    if (hMap) {
        bool hasPrevInst = (GetLastError() == ERROR_ALREADY_EXISTS);
        DWORD* procId = (DWORD*)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DWORD));
        if (!procId) {
            CloseHandle(hMap);
        } else if (!hasPrevInst) {
            *procId = GetCurrentProcessId();
            UnmapViewOfFile(procId);
            *hMutex = hMap;
            return nullptr;
        } else {
            // if the mapping already exists, find one window belonging to the original process
            prevProcId = *procId;
            UnmapViewOfFile(procId);
            CloseHandle(hMap);
            // a non-admin process can't send DDE messages to an admin process, so
            // don't return its window; retrying won't help either
            if (!CanTalkToProcess(prevProcId)) {
                return nullptr;
            }
            Vec<HWND> hwnds;
            AppShellFindOtherInstanceWindows(prevProcId, hwnds);
            // nullptr on Win7 / no virtual desktops -> IsWindowOnCurrentDesktop()
            // returns true for every window, so we reuse the first one as before.
            ISumatraVirtualDesktopManager* vdm = CreateVirtualDesktopManager();
            HWND otherDesktopWnd = nullptr; // a window of the prev instance, on another desktop
            HWND found = nullptr;
            for (HWND hwnd : hwnds) {
                if (IsWindowOnCurrentDesktop(vdm, hwnd)) {
                    found = hwnd;
                    break;
                }
                otherDesktopWnd = hwnd;
            }
            if (vdm) {
                vdm->Release();
            }
            if (found) {
                AllowSetForegroundWindow(prevProcId);
                return found; // reuse the window on the current desktop
            }
            if (otherDesktopWnd) {
                // the previous instance has windows, but none on the current virtual
                // desktop. Reuse it but open the file in a new window (it lands on the
                // current desktop) rather than switching desktops (#5630).
                AllowSetForegroundWindow(prevProcId);
                *openInNewWindow = true;
                return otherDesktopWnd;
            }
        }
    }

    // process is alive but its window isn't ready yet (startup race): retry.
    // Opening several files from Explorer in quick succession starts a process
    // for each; the first can take seconds (session restore) to show its
    // window, and giving up early leaves each file in a process of its own.
    // An owner that has been running a while without a window (-print-to,
    // closing down) won't get one, so don't wait for it.
    if (ProcessAgeMs(prevProcId) > kMaxStartingProcessAgeMs) {
        retriesLeft = std::min(retriesLeft, 3);
    }
    if (--retriesLeft < 0) {
        return nullptr;
    }
    SleepInMs(100);
    goto Retry;
}

// orig's WinMain: hand the command line to an already running instance when
// -reuse-instance / -dde / the ReuseInstance setting asks for it. Returns true
// when this process is done and should exit.
static bool ForwardToExistingInstance(Flags& flags, HANDLE* hMutex) {
    bool openInNewWindow = false;
    HWND existingInstanceHwnd = FindExistingSumatraProcessHwnd(hMutex, &openInNewWindow);
    gOtherInstanceRunning = existingInstanceHwnd != nullptr;

    // Explorer's Space preview goes to the running instance, ReuseInstance or not
    if (flags.quickLook && existingInstanceHwnd && !gForTesting) {
        bool ok = false;
        for (Str path : flags.fileNames) {
            if (SendExplorerQuickLookToExisting(existingInstanceHwnd, path)) {
                ok = true;
            }
        }
        if (ok || len(flags.fileNames) == 0) {
            return true;
        }
    }

    HWND existingHwnd = nullptr;
    bool pluginOrStress = flags.hwndPluginParent || len(flags.stressTestPath) > 0;
    if (flags.mcp || flags.printDialog || pluginOrStress || flags.configureRestrictedUse || gForTesting) {
        // the print dialog, a plugin, a stress test and the test runs always use this process
    } else if (flags.reuseDdeInstance || flags.dde) {
        Vec<HWND> hwnds;
        AppShellFindOtherInstanceWindows(0, hwnds);
        existingHwnd = len(hwnds) > 0 ? hwnds[0] : nullptr;
    } else if (gSettings->reuseInstance) {
        existingHwnd = existingInstanceHwnd;
    }

    if (flags.dde) {
        logf("sending flags.dde '%s', hwnd: 0x%p\n", flags.dde, existingHwnd);
        SendMyselfDDE(flags.dde, existingHwnd);
        return true;
    }
    if (!existingHwnd) {
        return false;
    }

    int nFiles = len(flags.fileNames);
    // the running instance keeps its settings: hand it ours first
    bool sentSettings = false;
    if (HasSettingsFlags(flags)) {
        WCHAR* cmdLine = GetCommandLineW();
        COPYDATASTRUCT cds = {kCopyDataSettings, (DWORD)((wcslen(cmdLine) + 1) * sizeof(WCHAR)), cmdLine};
        sentSettings = SendMessageW(existingHwnd, WM_COPYDATA, 0, (LPARAM)&cds) != 0;
    }
    // reusing an instance whose windows are all on other virtual desktops:
    // open the first file in a new window so it lands on the current desktop
    // (#5630). Subsequent files then open into that (now current) window.
    bool reuseInNewWindow = openInNewWindow && (existingHwnd == existingInstanceHwnd);
    // -new-window: each file in its own window. -new-window-tabs: one new
    // window, remaining files as tabs in that window (issue #5044).
    bool userNewWindowEach = OpenEachFileInNewWindow(flags);
    bool userNewWindowTabs = flags.inNewWindowTabs;
    bool canBatchOpen = nFiles > 1 && !flags.reuseDdeInstance && IsSimpleOpenCase(flags, true) && !userNewWindowEach;
    if (canBatchOpen) {
        StrVec paths;
        for (Str path : flags.fileNames) {
            paths.Append(path::NormalizeTemp(path));
        }
        u32 newWindow = (reuseInNewWindow || userNewWindowTabs) ? 2 : 0;
        if (SendOpenFilesToExistingInstance(existingHwnd, paths, newWindow)) {
            return true;
        }
    }
    for (int n = 0; n < nFiles; n++) {
        Str path = flags.fileNames[n];
        bool isFirstWindow = (0 == n);
        bool savedInNewWindow = flags.inNewWindow;
        if (reuseInNewWindow && n == 0) {
            flags.inNewWindow = true;
        } else if (userNewWindowTabs) {
            flags.inNewWindow = (n == 0);
        } else if (userNewWindowEach) {
            flags.inNewWindow = true;
        }
        OpenUsingDDE(existingHwnd, path, flags, isFirstWindow);
        flags.inNewWindow = savedInNewWindow;
    }
    if (0 == nFiles) {
        // https://github.com/sumatrapdfreader/sumatrapdf/issues/2306
        // if -new-window cmd-line flag given, create a new window
        // even if there are no files to open
        if (flags.inNewWindow || flags.inNewWindowTabs) {
            return false;
        }
        // e.g. an editor's setup running SumatraPDF -inverse-search "..."
        // to configure it: applying the options is all that was asked
        if (sentSettings) {
            return true;
        }
        // https://github.com/sumatrapdfreader/sumatrapdf/issues/3386
        // e.g. when shift-click in taskbar, open a new window
        SendMyselfDDE(StrL("[NewWindow]"), existingHwnd);
    }
    return true;
}

#endif

#if OS_WIN

// orig's MaybeMakePluginWindow(). gpui has no parent-window option in WinOpts
// (see "gpui gaps"), but it does hand out the native handle, so the reparenting
// is orig's win32 code on that handle.
// return false if failed in a way that should abort the app
static bool MaybeMakePluginWindow(MainWindow* win, HWND hwndParent) {
    if (!hwndParent) {
        return true;
    }
    HWND hwndFrame = AppShellNativeHwnd(win);
    logf("MakePluginWindow: win: 0x%p, hwndFrame: 0x%p, hwndParent: 0x%p (isWindow: %d), gPluginURL: %s\n", win,
         (void*)hwndFrame, (void*)hwndParent, (int)IsWindow(hwndParent),
         len(gPluginURL) == 0 ? StrL("<null>") : gPluginURL);
    ReportIf(!gPluginMode);

    if (!IsWindow(hwndParent) || !hwndFrame) {
        // we validated hwndParent for validity at startup but I'm seeing cases
        // in crash reports were it's not valid here
        // I assume the window went away so we just abort
        return false;
    }

    // first SetParent as top-level window (may fail but primes the window manager)
    SetParent(hwndFrame, hwndParent);

    // strip styles and set WS_CHILD
    LONG ws = GetWindowLongW(hwndFrame, GWL_STYLE);
    ws &= ~(WS_POPUP | WS_BORDER | WS_CAPTION | WS_THICKFRAME);
    ws |= WS_CHILD;
    SetWindowLongW(hwndFrame, GWL_STYLE, ws);

    // second SetParent after WS_CHILD is set
    SetParent(hwndFrame, hwndParent);
    Rect r = HwndClientRect(hwndParent);
    HwndMoveWindow(hwndFrame, &r);
    ShowWindow(hwndFrame, SW_SHOW);
    UpdateWindow(hwndFrame);

    // from here on, we depend on the plugin's host to resize us
    HwndSetFocus(hwndFrame);
    return true;
}
#endif

// when the process started, so the canvas can say how long the first page
// took to appear (the -dbg-control performance snapshot)
static TimeStamp gAppStartTime;

double AppElapsedMs() {
    return TimeSinceInMs(gAppStartTime);
}

// ng applies -window-pos where the frame is placed (CreateAndShowMainWindow)
void ApplyWindowPosFlag(const Flags&) {}

extern "C" {
int muconvert_main(int argc, char** argv);
int mudraw_main(int argc, char** argv);
int mutrace_main(int argc, char** argv);
int murun_main(int argc, char** argv);
int pdfclean_main(int argc, char** argv);
int pdfextract_main(int argc, char** argv);
int pdfinfo_main(int argc, char** argv);
int pdfposter_main(int argc, char** argv);
int pdfshow_main(int argc, char** argv);
int pdfpages_main(int argc, char** argv);
int pdfcreate_main(int argc, char** argv);
int pdfmerge_main(int argc, char** argv);
int pdfsign_main(int argc, char** argv);
int pdfrecolor_main(int argc, char** argv);
int pdftrim_main(int argc, char** argv);
int pdfbake_main(int argc, char** argv);
int mugrep_main(int argc, char** argv);
int mubar_main(int argc, char** argv);
int pdfaudit_main(int argc, char** argv);
int fz_redirect_io_to_existing_console();
}

// won't collide with a tool's own exit code
constexpr int kNoCliTool = -1234321;

struct CliTool {
    const char* name;
    int (*fn)(int argc, char** argv);
};

// same names as orig's `SumatraPDF <tool>` (src/sumatrapdf-tool.cpp)
static CliTool gCliTools[] = {
    {"run", murun_main},          {"draw", mudraw_main},    {"convert", muconvert_main}, {"audit", pdfaudit_main},
    {"bake", pdfbake_main},       {"clean", pdfclean_main}, {"create", pdfcreate_main},  {"extract", pdfextract_main},
    {"info", pdfinfo_main},       {"merge", pdfmerge_main}, {"pages", pdfpages_main},    {"poster", pdfposter_main},
    {"recolor", pdfrecolor_main}, {"show", pdfshow_main},   {"sign", pdfsign_main},      {"trim", pdftrim_main},
    {"grep", mugrep_main},        {"trace", mutrace_main},  {"barcode", mubar_main},
};

// `SumatraPDF draw file.pdf` is a mupdf tool. Run it before any window exists,
// or the GUI stays up and a caller such as jpeg-xl-pdf times out.
static int MaybeRunCliTool(int argc, char** argv) {
    if (argc < 2) {
        return kNoCliTool;
    }
    Str name(argv[1]);
    // `SumatraPDF cli <command>`: src/shared/Cli.cpp
    if (str::Eq(name, StrL("cli"))) {
#if OS_WIN
        // The CLI runs before the GUI initializes WIC and GDI+ image decoding.
        ScopedOle ole;
        ScopedGdiPlus gdiPlus(true);
#endif
        fz_redirect_io_to_existing_console();
        InstallEmbeddedFontLoader();
        return CliMain(argc - 2, argv + 2);
    }
    int (*fn)(int, char**) = nullptr;
    for (const CliTool& t : gCliTools) {
        if (str::EqI(name, Str(t.name))) {
            fn = t.fn;
            break;
        }
    }
    if (!fn) {
        return kNoCliTool;
    }
    fz_redirect_io_to_existing_console();
    InstallEmbeddedFontLoader();
    return fn(argc - 1, argv + 1);
}

#if IS_DEBUG && !OS_WASM
// -extract-text: print one page as hex and exit. Orig does this before any
// window; leaving it to the GUI never returns. A page has no command line.
static void TestExtractPages(const Flags& ci) {
#if OS_WIN
    RedirectIOToExistingConsole();
#endif
    // as orig: the log goes along, so tests can see e.g. which fonts were
    // loaded or downloaded (tests/font-download.ts)
    gLogToConsole = true;
    for (Str fileName : ci.fileNames) {
        EngineBase* engine = CreateEngineFromFile(fileName, nullptr, true);
        if (!engine) {
            printf("failed to create engine for file '%s'\n", CStrTemp(fileName));
            continue;
        }
        if (ci.pageNumber < 0) {
            int nPages = engine->PageCount();
            for (int i = 1; i <= nPages; i++) {
                ExtractPageTextToStdout(engine, i);
            }
        } else {
            ExtractPageTextToStdout(engine, ci.pageNumber);
        }
        SafeEngineRelease(&engine);
    }
    fflush(stdout);
}
#endif

#if OS_WASM
static bool WasmRenderApiStart();
#endif

#if OS_WIN
static void DeleteStaleWinCachesAsync() {
    DeleteStaleWinCaches(GetSumatraDataDirTemp());
}
#endif

// What startup does once the session is restored: open the command line
// files, apply the view flags and kick off background work.
static void RunStartupActions(MainWindow* win, bool restoredSession) {
    // Command-line order is the tab order. The last file stays current, as orig.
    bool newWindowEach = OpenEachFileInNewWindow(*gFlags);
    MainWindow* docWin = win;
    gApplyCliViewToEbookLayout = true;
    for (Str path : gFlags->fileNames) {
        // same path twice on the command line, or already restored: select it
        TempStr fullPath = path::NormalizeTemp(path);
        if (MainWindow* existing = FindMainWindowByFile(fullPath, true)) {
            docWin = existing;
            continue;
        }
        if (newWindowEach && HasOpenedDocuments(docWin)) {
            MainWindow* next = CreateAndShowMainWindow(nullptr);
            if (next) {
                docWin = next;
            }
        }
        LoadDocument(docWin, fullPath);
        if (gFlags->printDialog) {
            // one dialog per file, one after another: only the classic one is modal
            PrintUI ui = len(gFlags->fileNames) > 1 ? PrintUI::Classic : PrintUI::Auto;
            PrintCurrentFile(docWin, gFlags->exitWhenDone, false, ui);
        }
    }
    gApplyCliViewToEbookLayout = false;
#if OS_WASM
    AddStartupHomeTab(win);
    if (TempStr err = WasmStorageLoadErrorTemp(); len(err) > 0) {
        TempStr msg =
            fmt("%s (%s)", Tr("Stored documents and settings didn't load, changes in this tab won't be saved"), err);
        ShowPlainWarningNotification(win, msg, kNotifNoTimeout);
    }
    PrefetchCommonFonts();
#endif
#if OS_DARWIN
    AppShellOpenDocsReady();
#endif
#if OS_WIN
    LoadDdeOpenOnStartup(win);
    gIsStartup = false;
#endif
    // orig's LoadOnStartup: WindowState = 3 in the settings, then the command
    // line flags, which win over it
    if (!restoredSession && gSettings->windowState == WIN_STATE_FULLSCREEN) {
        EnterFullScreen(win);
    }
    EnterFullScreenFromFlags(*gFlags, win);
    ApplyStartupViewFlags(*gFlags, win);
    if (gFlags->configureRestrictedUse) {
        ShowConfigureRestrictedUseDialog(win);
    }
#if OS_WIN
    if (gFlags->hwndPluginParent && !MaybeMakePluginWindow(win, gFlags->hwndPluginParent)) {
        logf("MaybeMakePluginWindow() failed, quitting\n");
        AppShellQuit();
    }
#endif
    if (len(gFlags->stressTestPath) > 0) {
        // don't save file history and preference changes
        RestrictPolicies(Perm::SavePreferences);
        RebuildMenuBar(win);
        StartStressTest(gFlags, win);
    }
    // call this once it's clear whether Perm::SavePreferences has been granted
    RegisterSettingsForFileChanges();
    RegenerateMissingThumbnails();
    // -forward-search <source file> <line>: jump to the matching place in the
    // PDF and flash the mark there (orig does this in LoadOnStartup)
    if (gFlags->forwardSearchOrigin && gFlags->forwardSearchLine && win->AsFixed() && win->AsFixed()->pdfSync) {
        int page;
        Vec<Rect> rects;
        TempStr srcPath = path::NormalizeTemp(gFlags->forwardSearchOrigin);
        int ret = win->AsFixed()->pdfSync->SourceToDoc(srcPath, gFlags->forwardSearchLine, 0, &page, rects);
        ShowForwardSearchResult(win, srcPath, gFlags->forwardSearchLine, 0, ret, page, rects);
    }
    if (len(gFlags->search) > 0) {
        StartSearchFromCommandLine(win, gFlags->search);
    }
#if !OS_WASM
    // a web app is always the latest version
    StartAsyncUpdateCheck(win, UpdateCheck::Automatic);
#endif
#if OS_WIN
    // home-page bottom bar if we lost default-app status for registered extensions
    if (win->IsCurrentTabAbout()) {
        PostForWindow(win, MaybeShowDefaultAppNotification, "MaybeShowDefaultAppNotification");
    }
#endif
}

int GpuiMain(int argc, char** argv) {
    int toolRes = MaybeRunCliTool(argc, argv);
    if (toolRes != kNoCliTool) {
        return toolRes;
    }
    gAppStartTime = TimeGet();
#if OS_WIN
    // ng: orig's WinMain does this; without it WIC and GDI+ decode nothing, so
    // e.g. reading a cached thumbnail back fails
    ScopedOle ole;
    ScopedGdiPlus gdiPlus(true);
    defer {
        PlatformFontDestroy();
    };
    // the dynamically loaded win32 entry points (dbghelp for the crash handler
    // and the hang detector, the per-monitor DPI calls); orig's WinMain too
    InitDynCalls();
    NoDllHijacking();
#endif
    InitPerfLog();
    uitask::Initialize(uitask::Dispatch::Queue);
    PdfScriptEventsInit();

    gFlags = new Flags();
    ParseCommandLine(*gFlags, argc, argv);
    if (gFlags->mcp && len(gFlags->fileNames) != 1) {
        fprintf(stderr, "--mcp requires exactly one document\n");
        uitask::Destroy();
        return 2;
    }
    if (gFlags->mcp) {
        // A client-launched window must leave the user's saved session alone.
        gDontSaveSettings = true;
    }
    SetSendMeAFileOverrides(gFlags->sendMeAFileUrl, gFlags->sendMeAFileApiKey);
#if OS_WASM
    // a page has no command line; `?file=` names a document in MEMFS
    if (TempStr path = WasmQueryFileTemp(); len(path) > 0) {
        gFlags->fileNames.Append(path);
    }
#endif
    if (gFlags->forTesting) {
        gForTesting = true;
        // tests mustn't open a browser or Finder in front of whoever uses the
        // computer: neither our launches nor gpui's (a link in a tooltip)
        gBlockExternalLaunch = true;
        gp::SetOpenExternalHook([](gp::Str urlOrPath, bool) { return ExternalLaunchBlocked(FromGpui(urlOrPath)); });
        // nor take the keyboard: what they type would go into the test's window
        gp::AppSetActivates(false);
    }
    if (gFlags->perfLogFile) {
        SetPerfLogPath(gFlags->perfLogFile);
    }
    // ng: the log and the crash info go under the application data directory
    // (orig has a build-specific one for them), so -appdata is applied before
    // either is set up, not with the settings
    if (len(gFlags->appdataDir) > 0) {
        SetAppDataDir(gFlags->appdataDir);
        // the test's own stand-in viewer lives here; browsers still stay blocked
        if (gForTesting) {
            SetExternalLaunchAllowDir(GetAppDataDirTemp());
        }
    }
    if (gFlags->startPerfLog) {
        StartPerfLog();
    }
    if (len(gFlags->logFile) > 0) {
        StartLogToFile(gFlags->logFile, true);
    } else if (gFlags->log) {
        // orig's GetLogFilePathTemp(). ng: the application data directory
        // stands in for orig's build-specific one, as for the crash info
        TempStr logPath = GetPathInAppDataDirTemp(StrL("sumatra-log.txt"));
        if (len(logPath) > 0) {
            StartLogToFile(logPath, true);
        }
    }
    if (len(gFlags->updateSelfTo) > 0) {
        UpdateSelfTo(gFlags->updateSelfTo, gFlags->sleepMs);
    }

    InitializePolicies(gFlags->restrictedUse);
    // must follow InitializePolicies(): it asks whether we may use the network
    InstallSumatraCrashHandler(gFlags->forTesting);
    gCrashOnOpen = gFlags->crashOnOpen;
    // the installer / uninstaller modes of the exe: their own window, no
    // settings, no document model (orig runs them from WinMain the same way)
    if (gFlags->uninstall) {
        int exitCode = RunUninstaller(gFlags);
        uitask::Destroy();
        return exitCode;
    }
    if (gFlags->install || gFlags->fastInstall || gFlags->runInstallNow || gFlags->justExtractFiles) {
        int exitCode = RunInstaller(gFlags);
        ScheduleDeleteTempInstaller();
        uitask::Destroy();
        return exitCode;
    }
    if (gFlags->quickLookAgent) {
        // the hidden Explorer Space-bar hook; no UI, no settings
        RunExplorerQuickLookAgentLoop();
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return 0;
    }
    // -appdata <dir>: settings, history and thumbnails live there instead of
    // the per-user location (orig does this in WinMain)
    if (len(gFlags->upgradeFrom) > 0) {
        logf(" flags.upgradeFrom: '%s'\n", gFlags->upgradeFrom);
        StartInstallerAutoUpgrade(gFlags->upgradeFrom);
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return 0;
    }
    if (len(gFlags->deleteFile) > 0) {
        logf(" flags.deleteFile: '%s'\n", gFlags->deleteFile);
#if OS_WIN
        RedirectIOToExistingConsole();
#endif
        DeleteFileAfterDelay(gFlags->deleteFile, gFlags->sleepMs);
        if (gFlags->exitWhenDone) {
#if OS_WIN
            HandleRedirectedConsoleOnShutdown();
#endif
            delete gFlags;
            gFlags = nullptr;
            uitask::Destroy();
            return 0;
        }
    }
    LoadSettings();
#if OS_LINUX
    gp::SetX11Options((float)std::clamp(gSettings->uiScalePercent, 100, 300) / 100.f, false, false);
#endif
#if IS_DEBUG && !OS_WASM
    if (gFlags->testExtractPage) {
        TestExtractPages(*gFlags);
        uitask::Destroy();
        return 0;
    }
#endif
    // on first start LoadSettings() only stores the language it detected
    SetCurrentLang(len(gFlags->lang) > 0 ? gFlags->lang : gSettings->uiLanguage);
    UpdateSettings(*gFlags);
#if OS_WASM
    // ?render-api: no window, the page only renders pages (sumatra_render_*)
    if (WasmRenderApiStart()) {
        return 0;
    }
#endif
    // the console-only dump modes; orig runs them from WinMain the same way
    if (gFlags->dumpExif) {
        gLogToConsole = false;
        DumpExif(*gFlags);
        uitask::Destroy();
        return 0;
    }
    if (gFlags->dumpChm) {
        gLogToConsole = false;
        int exitCode = DumpChm(*gFlags);
        uitask::Destroy();
        return exitCode;
    }
    if (gFlags->showPrintersDialog) {
        // -console / -silent: list to stdout only, no dialog window (#5810)
        ShowPrintersDialog(gFlags->silent || gFlags->showConsole);
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return 0;
    }
#if OS_WIN
    if (gFlags->showConsole) {
        RedirectIOToConsole();
    }
#endif
    if (len(gFlags->pathsToBenchmark) > 0) {
        BenchFileOrDir(gFlags->pathsToBenchmark);
    }
    if (gFlags->exitImmediately) {
        CleanUpSettings();
        trans::Destroy();
        FreeAcceleratorTables();
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return 0;
    }
    // -print-dialog takes precedence: if the user explicitly asked for the
    // print dialog, show it (handled after the file loads, below) instead of
    // printing silently, even when -print-to/-print-to-default is also given
    // (fixes #3975)
    if (len(gFlags->printerName) > 0 && !gFlags->printDialog) {
        // note: this prints all files. exit code is 0 on success, otherwise the
        // category of the first failure (see PrintResult), so an automated
        // caller knows why (#3478)
        PrintResult printRes = PrintResult::Ok;
        for (Str path : gFlags->fileNames) {
            PrintResult r = PrintFile(path, gFlags->printerName, !gFlags->silent, gFlags->printSettings);
            if (r != PrintResult::Ok && printRes == PrintResult::Ok) {
                printRes = r;
            }
        }
        int printExitCode = (int)printRes;
        logf("Finished printing, exitCode: %d\n", printExitCode);
        CleanUpSettings();
        trans::Destroy();
        FreeAcceleratorTables();
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return printExitCode;
    }
#if OS_WIN
    // hand the command line to an already running instance when asked to
    // (-reuse-instance, -dde, or the ReuseInstance setting). The mapping this
    // opens is what makes us the "first" instance; it lives until we exit
    HANDLE hInstanceMutex = nullptr;
    if (ForwardToExistingInstance(*gFlags, &hInstanceMutex)) {
        CleanUpSettings();
        trans::Destroy();
        FreeAcceleratorTables();
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return 0;
    }
#elif !OS_WASM
    if (ForwardToRunningInstance(*gFlags, &gOtherInstanceRunning)) {
        CleanUpSettings();
        trans::Destroy();
        FreeAcceleratorTables();
        delete gFlags;
        gFlags = nullptr;
        uitask::Destroy();
        return 0;
    }
    // what a forwarding process sends runs once the loop starts, after the
    // command line of this one is open
    StartInstanceServer();
#endif

#if OS_WIN
    if (gFlags->hwndPluginParent) {
        // check early to avoid a crash in MakePluginWindow()
        if (!IsWindow(gFlags->hwndPluginParent)) {
            logf("-plugin argument is not a valid window handle (hwnd)\n");
            uitask::Destroy();
            return 1;
        }
        if (!SetupPluginMode(*gFlags)) {
            uitask::Destroy();
            return 1;
        }
    }
#endif

    // LoadSettings() already built the accelerator table (orig's WinMain does
    // not build it either); building it twice trips ReportIf(gAccels)
    DetectExternalViewers();
    if (!gPluginMode && !gFlags->quickLook) {
        StartOcrDiscovery();
    }
    FileWatcherInit();
    RunAsync(MkFunc0Void(DeleteStaleDviCache), StrL("DeleteStaleDviCache"));
    RunAsync(MkFunc0Void(DeleteStaleCajCache), StrL("DeleteStaleCajCache"));
#if OS_WIN
    RunAsync(MkFunc0Void(DeleteStaleWinCachesAsync), StrL("DeleteStaleWinCaches"));
#endif
    gRenderCache = new RenderCache();

    gp::App* app = gp::AppNew();
#if OS_DARWIN
    AppShellHandleOpenDocs(app);
    AppShellHandleFullScreen();
#endif
    gpc::Init(app);
    // the icons' strokes are under a pixel at 100%: unfitted they are faint (#6728)
    gp::SvgSetSnapStrokes(true);
    // the current theme's colors become gpui's before the first element is built
    AppShellSetApp(app);
    SumatraUpdateTheme();

    Size size = NewWindowSize(nullptr);
    // macOS paints a window that isn't on screen yet, so the startup window
    // comes on screen with page 1 drawn in it instead of a blank page. A
    // Windows window gets no WM_PAINT while hidden.
    bool hiddenUntilReady = OS_DARWIN && !gFlags->quickLook;
    MainWindow* win = AppShellCreateWindow(app, size.dx, size.dy, hiddenUntilReady);
    win->pageInfoWanted = GetPageInfoBarMode() != PageInfoBarMode::Notification;
    if (!gFlags->quickLook) {
        PlaceMainWindow(win, nullptr, PlaceWindowWhen::Now);
    }
#if !OS_WIN
    ReRegisterGlobalHotkeys();
#endif
    if (gFlags->quickLook) {
        win->isQuickLook = true;
        ApplyExplorerQuickLookChrome(win);
    }
    SetTocVisibility(win, false);
    ShowMaybeDelayedNotifications(win);

    // keep the session we started with alive (a lazily restored tab still
    // reads its TabState) and let SaveSettings() snapshot the live one
    TakeInitialSessionData();
    InstallSessionStateHook();
    InstallLayoutNotifHooks();
    InstallFontDownloadNotifHook();
#if OS_WIN
    // a DDE / WM_COPYDATA open that arrives while the command line is still
    // being opened is queued instead of racing it
    gIsStartup = true;
#endif
    bool restoredSession = false;
    bool canRestore = !gFlags->mcp && !gFlags->configureRestrictedUse && !gOtherInstanceRunning;
    if (canRestore && (len(gFlags->fileNames) == 0 || SettingsUseTabs())) {
        MainWindow* startWin = nullptr;
        restoredSession = RestoreSession(win, &startWin);
        // the session may have opened more windows; the command line goes into
        // the one on the launch desktop, else the first, as orig does
        if (startWin && IsMainWindowValid(startWin)) {
            win = startWin;
        } else {
            win = len(gWindows) > 0 ? gWindows[0] : win;
        }
    }
    // a DDE [CmdExit] can close every window while the session is restored
    if (len(gWindows) > 0) {
        RunStartupActions(win, restoredSession);
    } else {
        logf("GpuiMain: every window closed while restoring the session\n");
#if OS_WIN
        gIsStartup = false;
#endif
    }
    StartSumatraControl(gFlags->controlPipeName);
#if !OS_WASM
    if (gFlags->mcp) {
        StartWindowMcp(gFlags->fileNames[0]);
    }
#endif

#if OS_WIN
    bool detectInPreview = gIsPreReleaseBuild && gSettings->debugDetectBlockedUI;
    if (gIsDebugBuild || detectInPreview) {
        TempStr logPath = detectInPreview ? GetPathInAppDataDirTemp(StrL("sumatra-log.txt")) : Str{};
        StartUiHangDetector(logPath);
    }
#else
    if (gIsDebugBuild) {
        StartUiHangDetector();
    }
#endif

    int res = AppShellRun(app);
#if !OS_WIN && !OS_WASM
    // a process started while we shut down mustn't forward to us
    StopInstanceServer();
#endif
    StopUiHangDetector();
    StopOcrDiscovery();
    SavePerfLog();
    UnregisterSettingsForFileChanges();
    ShutdownWin11Printing();
    TtsRelease();
    ClearPendingNextPrevNav();
    NativeCursorsDelete();

    // the window is off the screen but its model is still here, and the shell
    // cached its geometry on every frame, so the session snapshot SaveSettings
    // takes below still sees the tabs and the window size
    if (!gDontSaveSettings) {
        ScheduleSaveSettings();
        FlushScheduledSaveSettings();
    }
    // a window leaves the list before it is deleted: the destructor of the
    // next one walks gWindows (ReadAloudForgetTab for each of its tabs)
    while (len(gWindows) > 0) {
        MainWindow* w = gWindows[0];
        VecRemoveAt(gWindows, 0);
        delete w;
    }
    DeleteSyncTempFiles();
    delete gRenderCache;
    gRenderCache = nullptr;
    FileWatcherWaitForShutdown();
    FreeExternalViewers();
    FreeAcceleratorTables();
    CleanUpSettings();
    trans::Destroy();
    delete gFlags;
    gFlags = nullptr;
    uitask::Destroy();
    gp::AppFree(app);
#if OS_WIN
    if (hInstanceMutex) {
        CloseHandle(hInstanceMutex);
    }
#endif
    DestroyPerfLog();
    return res;
}

#if OS_WASM
// Hooks for tests/ad-hoc-wasm-commands.ts, which runs every command in a real
// browser. Inert unless the page was opened with ?test-hooks.

#include <emscripten/emscripten.h>

// NOLINTNEXTLINE
EM_JS(int, WasmJsTestHooksEnabled, (), { return new URLSearchParams(location.search).has("test-hooks") ? 1 : 0; });

// NOLINTNEXTLINE
EM_JS(void, WasmJsTestSetVisibility, (const char* s, int n), { window.__testVisibility = UTF8ToString(s, n); });

static bool TestHooksEnabled() {
    static int enabled = -1;
    if (enabled < 0) {
        enabled = WasmJsTestHooksEnabled();
    }
    return enabled == 1;
}

static Str VisibilityName(CommandVisibility v) {
    if (v == CommandVisibility::Hide) {
        return StrL("hide");
    }
    return v == CommandVisibility::Disable ? StrL("disable") : StrL("show");
}

// id, name, menu and palette visibility of every command, one per line, in
// window.__testVisibility
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_test_visibility() {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!TestHooksEnabled() || !win) {
        return;
    }
    AppCommandCtx ctx = NewAppCommandCtx(win, Point{});
    str::Builder out;
    for (int i = 0; i < gCommandsCount; i++) {
        int id = gCommands[i].id;
        Str menu = VisibilityName(GetCommandVisibility(id, ctx, CommandSurface::Menu));
        Str palette = VisibilityName(GetCommandVisibility(id, ctx, CommandSurface::Palette));
        out.Append(fmt("%d\t%s\t%s\t%s\n", id, GetCommandName(id), menu, palette));
    }
    Str s = ToStr(out);
    WasmJsTestSetVisibility(s.s, len(s));
}

static void TestRunCmd(void* data) {
    int id = (int)(intptr_t)data;
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (win) {
        ExecuteCmd(win, id);
    }
}

// on the main loop, the way a menu click runs it
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_test_run(int id) {
    if (!TestHooksEnabled()) {
        return;
    }
    uitask::Post(MkFunc0(TestRunCmd, (void*)(intptr_t)id), "TestRunCmd");
}

static int gTestPong = 0;
static void TestPing(void*) {
    gTestPong++;
}

// sumatra_test_pong() grows after sumatra_test_ping() once the main loop runs
extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_test_ping() {
    if (!TestHooksEnabled()) {
        return;
    }
    uitask::Post(MkFunc0(TestPing, (void*)nullptr), "TestPing");
}

extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_test_pong() {
    return gTestPong;
}

// -1 while a find or a match count runs, then the number of matches counted
// (-2 when there's no count)
extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_test_find() {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!TestHooksEnabled() || !win) {
        return -2;
    }
    if (win->findThread || win->findCountThread) {
        return -1;
    }
    return win->findCountValid ? len(win->findCountPositions) : -2;
}

extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_test_page() {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!TestHooksEnabled() || !win || !win->ctrl) {
        return 0;
    }
    return win->ctrl->CurrentPageNo();
}

// the zoom in percent, as it's shown
extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_test_zoom() {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!TestHooksEnabled() || !win || !win->ctrl) {
        return 0;
    }
    return (int)(win->ctrl->GetZoomVirtual(true) + 0.5f);
}

// 1 in fullscreen, 2 in presentation, 0 otherwise
extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_test_fullscreen() {
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!TestHooksEnabled() || !win) {
        return 0;
    }
    return win->InPresentation() ? 2 : (win->IsFullScreen() ? 1 : 0);
}

// Rendering without the app, for a page that compares how engines render a
// document (sumatra-web). With ?render-api in the URL main() makes no
// window and returns to the browser with the runtime alive; the page then
// sets Module.sumatraRenderPath to a file in MEMFS and calls
// sumatra_render_open() and sumatra_render_page(). See docs/wasm-host-api.md.

// NOLINTNEXTLINE
EM_JS(int, WasmJsRenderApiEnabled, (), { return new URLSearchParams(location.search).has("render-api") ? 1 : 0; });

// NOLINTNEXTLINE
EM_JS(void, WasmJsRenderApiReady, (), {
    // the settings aren't changed here, nothing to write back to OPFS
    Module.__exited = true;
    Module.sumatraRenderReady = true;
});

// NOLINTNEXTLINE
EM_JS(void, WasmJsRenderPath, (char* out, int outCap), { stringToUTF8(Module.sumatraRenderPath || "", out, outCap); });

static EngineBase* gRenderEngine = nullptr;
static u8* gRenderPixels = nullptr;
static int gRenderDx = 0;
static int gRenderDy = 0;

static bool WasmRenderApiStart() {
    if (!WasmJsRenderApiEnabled()) {
        return false;
    }
    WasmJsRenderApiReady();
    emscripten_exit_with_live_runtime();
    return true;
}

static void FreeRenderPixels() {
    free(gRenderPixels);
    gRenderPixels = nullptr;
    gRenderDx = 0;
    gRenderDy = 0;
}

// opens Module.sumatraRenderPath, closing the previous document. Returns the
// page count, 0 if it didn't open
extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_render_open() {
    FreeRenderPixels();
    SafeEngineRelease(&gRenderEngine);
    char path[1024];
    WasmJsRenderPath(path, (int)dimof(path));
    if (!path[0]) {
        return 0;
    }
    gRenderEngine = CreateEngineFromFile(Str(path), nullptr, false);
    return gRenderEngine ? gRenderEngine->PageCount() : 0;
}

extern "C" EMSCRIPTEN_KEEPALIVE void sumatra_render_close() {
    FreeRenderPixels();
    SafeEngineRelease(&gRenderEngine);
}

// Renders page pageNo (1-based) as large as fits in dx x dy pixels. Returns
// RGBA pixels, 4 bytes each with no row padding, valid until the next call;
// their size is in sumatra_render_dx() and sumatra_render_dy(). Null on failure
extern "C" EMSCRIPTEN_KEEPALIVE u8* sumatra_render_page(int pageNo, int dx, int dy) {
    FreeRenderPixels();
    EngineBase* engine = gRenderEngine;
    if (!engine || pageNo < 1 || pageNo > engine->PageCount() || dx <= 0 || dy <= 0) {
        return nullptr;
    }
    // the size at zoom 1, with the page's own rotation
    RectF box = engine->Transform(engine->PageMediabox(pageNo), pageNo, 1.0f, 0);
    if (box.dx <= 0 || box.dy <= 0) {
        return nullptr;
    }
    float zoom = std::min((float)dx / box.dx, (float)dy / box.dy);
    RenderPageArgs args(pageNo, zoom, 0);
    Pixmap* px = engine->RenderPage(args);
    int bpp = px ? PixmapBytesPerPixel(px->format) : 0;
    if (!px || !px->data || bpp == 0) {
        FreePixmap(px);
        return nullptr;
    }
    int w = px->width;
    int h = px->height;
    u8* out = (u8*)malloc((size_t)w * (size_t)h * 4);
    if (!out) {
        FreePixmap(px);
        return nullptr;
    }
    bool bgr = px->format != PixmapFormat::RGBA8;
    for (int y = 0; y < h; y++) {
        const u8* s = px->data + (size_t)y * (size_t)px->stride;
        u8* d = out + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; x++, s += bpp, d += 4) {
            d[0] = bgr ? s[2] : s[0];
            d[1] = s[1];
            d[2] = bgr ? s[0] : s[2];
            d[3] = (bpp == 4 && px->hasAlpha) ? s[3] : 255;
        }
    }
    FreePixmap(px);
    gRenderPixels = out;
    gRenderDx = w;
    gRenderDy = h;
    return out;
}

extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_render_dx() {
    return gRenderDx;
}

extern "C" EMSCRIPTEN_KEEPALIVE int sumatra_render_dy() {
    return gRenderDy;
}
#endif
