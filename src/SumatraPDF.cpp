/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include <locale.h>
#include <io.h>
#include <fcntl.h>
#include "base/Pixmap.h"
#include "base/WinDynCalls.h"
#include "base/DirScan.h"
#include <dwmapi.h>
#include "gui/Dpi.h"
#include "base/File.h"
#include "base/SettingsUtil.h"
#include "base/FileWatcher.h"
#include "base/GuessFileType.h"
#include "base/SquareTreeParser.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "base/Http.h"
#include "base/Crypto.h"
#include "base/AutoWin.h"
#include "base/GdiPlusUtil.h"
#include "base/Archive.h"
#include "base/Timer.h"
#include "base/LzmaSimpleArchive.h"
#include "base/CmdLineArgs.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/BrowserView.h"
#include "gui/win/WinGui.h"
#include "gui/win/WebView.h"
#include "gui/win/BrowserDocView.h"

#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"
#include "gui/win/TabsCtrl.h"

#include "SimpleBrowserWindow.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocProperties.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "EutlTrust.h"
#include "SignatureUICommon.h"
#include "SignatureUI.h"
#include "LayersUI.h"
#include "PageInfoBar.h"
#include "PdfDarkMode.h"
#include "Annotation.h"
#include "FormFields.h"
#include "PdfTools.h"
#include "shared/PdfToolsCommon.h"
#include "MergePdf.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "MarkdownToc.h"
#include "EmbeddedResources.h"
#include "PalmDbReader.h"
#include "EbookBase.h"
#include "EbookDoc.h"
#include "MobiDoc.h"
#include "DisplayModel.h"
#include "FileHistory.h"
#include "PdfSync.h"
#include "RenderCache.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "Notifications.h"
#include "MainWindow.h"
#include "AnnotPlacement.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "UpdateCheck.h"
#include "UpdateCheckCommon.h"
#include "ImageReplace.h"
#include "resource.h"
#include "Commands.h"
#include "Flags.h"
#include "AppSettings.h"
#include "AppTools.h"
#include "Canvas.h"
#include "RefHover.h"
#include "base/CrashHandler.h"
#include "ExternalViewers.h"
#include "Favorites.h"
#include "FileThumbnails.h"
#include "Menu.h"
#include "ImageReader.h"
#include "PngOptimizer.h"
#include "Print.h"
#include "SearchAndDDE.h"
#include "Selection.h"
#include "LinkFollow.h"
#include "SelectTextKeyboard.h"
#include "Cli.h"
#include "KeyboardHelp.h"
#include "SelectionToolbar.h"
#include "AnnotEditToolbar.h"
#include "AnnotTextPopup.h"
#include "AnnotFilterToolbar.h"
#include "ScreenshotCapture.h"
#include "Screenshot.h"
#include "GlobalHotkeys.h"
#include "ImageSaveCropResize.h"
#include "StressTesting.h"
#include "HomePage.h"
#include "ServerFiles.h"
#include "DocumentProperties.h"
#include "TabGroupsManage.h"
#include "PageThumbnails.h"
#include "SidebarPanel.h"
#include "TableOfContents.h"
#include "TableOfContentsCommon.h"
#include "Tabs.h"
#include "StripGroups.h"
#include "HexView.h"
#include "Toolbar.h"
#include "SvgIcons.h"
#include "FindBar.h"
#include "FindWindow.h"
#include "Translations.h"
#include "uia/Provider.h"
#include "SumatraConfig.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "SelectionTranslate.h"
#include "SelectionHandlers.h"
#include "GoogleLens.h"
#include "CommandPalette.h"
#include "SumatraDialogs.h"
#include "TrimDialog.h"
#include "IssueReport.h"
#include "BrightnessContrastDialog.h"
#include "NavFilesInFolder.h"
#include "Installer.h"
#include "InstallerUtil.h"
#include "RegistryPreview.h"
#include "RegistrySearchFilter.h"
#include "Theme.h"
#include "DarkMode.h"
#include "ReadAloud.h"
#include "ReadingAutoScroll.h"
#include "ReadingBar.h"
#include "MeasurementToolbar.h"
#include "ContentEditCommon.h"
#include "ExplorerQuickLook.h"
#include "PagePosition.h"
#include "base/DbgHelpDyn.h"
#include "gui/PlatformText.h"
#include "Accelerators.h"
#include "AppUnitTests.h"
#include "ChmDump.h"
#include "ExifDump.h"
#include "HangDetector.h"
#include "PrintWin11.h"
#include "SumatraControl.h"
#include "Tests.h"
#include "Version.h"
#include "CachedObjects.h"
#include "SumatraPDF.h"
#include "PdfScriptEvents.h"
#include "PerfLog.h"
#include "CanvasCommon.h"
#include "SumatraPDFCommon.h"
#include "MouseMode.h"
#include "VirtualDesktop.h"
#include "SumatraCrashCommon.h"
#include "OpenFileFilters.h"
#include "OpenFromUrlCommon.h"
#include "AppHelpersCommon.h"
#include "SessionStateCommon.h"
#include "ToolPipe.h"
#include "SumatraLog.h"

using Gdiplus::Graphics;
using Gdiplus::Pen;
using Gdiplus::SolidBrush;

constexpr const WCHAR* kCanvasClassName = L"SUMATRA_PDF_CANVAS";

constexpr const WCHAR* kSumatraWindowTitleW = L"SumatraPDF";

// used to show it in debug, but is not very useful,
// so always disable

bool gMyWindowWasEmbedded = false;

static bool NeedsWindowEmbeddingHacks() {
    return gMyWindowWasEmbedded || gPluginMode;
}

bool SettingsUseTabs() {
    return gSettings->useTabs && !gMyWindowWasEmbedded;
}

// -tool-pipe <name>: sumatrapdf-tool.exe drives us (ToolPipe.h). Our command
// line is the args it sends; stdout / stderr go back to it. A fresh instance:
// no single-instance reuse, no session restore, no settings save.
static bool gDrivenByTool = false;

static bool SettingsRestoreSession() {
    return gSettings->restoreSession && !gMyWindowWasEmbedded && !gForTesting && !gDrivenByTool;
}

// Page Up/Down decide "did it move" from the content axis when the stack follows rotation.
static int PageScrollPos(MainWindow* win) {
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (dm && dm->ScrollFollowsRotation()) {
        return dm->ContentScrollPos();
    }
    return GetScrollPos(win->hwndCanvas, SB_VERT);
}

bool SettingsRememberOpenedFiles() {
    return gSettings->rememberOpenedFiles && !gMyWindowWasEmbedded;
}

HBITMAP gBitmapReloadingCue;
RenderCache* gRenderCache;
HCURSOR gCursorDrag;

// set after mouse shortcuts involving the Alt key (so that the menu bar isn't activated)
bool gSupressNextAltMenuTrigger = false;

static bool gCrashOnOpen = false;
bool gRedrawLog = false;

static TimeStamp gStartupTime;
static double gTimeBeforeWinMainMs;

static void InitStartupTiming() {
    gStartupTime = TimeGet();
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        u64 start = FileTimeToU64(created);
        u64 sample = FileTimeToU64(now);
        if (sample >= start) {
            gTimeBeforeWinMainMs = (double)(sample - start) * 1000.0 / (double)kFileTimeTicksPerSec;
        }
    }
}

// Milliseconds since process creation. Checkpoint intervals use the monotonic clock.
static void LogStartupTime(Str message) {
    logf("pt: %.3f %s\n", gTimeBeforeWinMainMs + TimeSinceInMs(gStartupTime), message);
}

void LogFirstPageBitmap() {
    LogStartupTime(StrL("first-page-bitmap-drawn"));
}

// Test/debug code can inspect every part of the completed layout through win.
Func1<MainWindow*> gAfterLayout;
Func0 gOnSessionRestored;
static AtomicInt gSessionRestoreFinished = 0;

void NotifySessionRestoreFinished() {
    if (AtomicIntGet(&gSessionRestoreFinished)) {
        return;
    }
    AtomicIntSet(&gSessionRestoreFinished, 1);
    gOnSessionRestored.Call();
}

bool IsSessionRestoreFinished() {
    return AtomicIntGet(&gSessionRestoreFinished) != 0;
}

// returns false when the relayout was skipped (nothing layout-affecting changed)
static bool RelayoutFrame(MainWindow* win, bool updateToolbars = true, int sidebarDx = -1);
static void UpdateOverlayScrollbarPositions(MainWindow* win);

static Str HwndName(HWND hwnd) {
    WCHAR cls[64]{};
    GetClassNameW(hwnd, cls, dimof(cls));
    if (wstr::Eq(cls, kFrameClassName)) {
        return StrL("frame");
    }
    if (wstr::Eq(cls, kCanvasClassName)) {
        return StrL("canvas");
    }
    // TODO: could identify more windows (rebar, toc, etc.)
    return StrL("other");
}

static void LogRedraw(Str what, HWND hwnd, const RECT* rc = nullptr) {
    if (!gRedrawLog) {
        return;
    }
    if (rc) {
        logf("redraw: %s hwnd=0x%p (%s) rc=(%d,%d,%d,%d)\n", what, hwnd, HwndName(hwnd), rc->left, rc->top, rc->right,
             rc->bottom);
    } else {
        logf("redraw: %s hwnd=0x%p (%s)\n", what, hwnd, HwndName(hwnd));
    }
}

static int gNextPrevDirScanGen = 0;

enum class CanvasClear {
    Yes,
    No
};
static void CloseDocumentInCurrentTab(MainWindow* win, bool keepUIEnabled, bool deleteModel,
                                      CanvasClear clear = CanvasClear::Yes);
static void SetFrameTitleForTab(WindowTab* tab, bool needRefresh);

static void OnSidebarSplitterMove(VirtSplitter::MoveEvent* /*ev*/);
static void OnPanelsSplitterMove(VirtSplitter::MoveEvent* /*ev*/);
static void OnMiddleSplitterMove(VirtSplitter::MoveEvent* /*ev*/);

// the per-document settings to hand to a load running off the UI thread
static FileEBookUI* CopyFileEBookUIForPath(Str filePath) {
    return CopyFileEBookUI(GetFileEBookUI(filePath));
}

LoadArgs::LoadArgs(Str origPath, MainWindow* win) {
    this->fileArgs = ParseFileArgs(origPath);
    Str cleanPath = origPath;
    if (fileArgs) {
        cleanPath = fileArgs->cleanPath;
        logf("LoadArgs: origPath='%s', cleanPath='%s'\n", origPath, cleanPath);
    }
    TempStr path = path::NormalizeTemp(cleanPath);
    if (!str::EqI(path, cleanPath)) {
        logf("LoadArgs: cleanPath='%s', path='%s'\n", cleanPath, path);
    }
    this->fileName = str::Dup(path);
    this->win = win;
}

LoadArgs::~LoadArgs() {
    if (deferLoadingUi) {
        MainWindow* owner = FindMainWindowByTab(targetTab);
        if (owner && targetTab->pendingFolderLoad == this) {
            targetTab->ClearPendingFolderLoad();
            if (IsCurrentTab(owner, targetTab)) {
                HwndInvalidate(owner->hwndCanvas);
            }
        }
    }
    NotifyFinished(LoadResult::Canceled);
    if (ownsTabState) {
        DeleteTabState(tabState);
    }
    // async load may leave an engine if the finish path never ran (e.g. tab
    // destroyed with pendingLoadArgs); never leave a leaked EngineBase
    SafeEngineRelease(&engine);
    delete fileArgs;
    str::Free(fileName);
    str::Free(displayName);
}

void LoadArgs::NotifyFinished(LoadResult result) {
    auto fn = onFinished;
    onFinished = {};
    fn.Call(result);
}

Str LoadArgs::FilePath() const {
    return fileName;
}

void LoadArgs::SetFilePath(Str path) {
    str::ReplaceWithCopy(&fileName, path);
}

Str LoadArgs::DisplayName() const {
    return displayName;
}

void LoadArgs::SetDisplayName(Str name) {
    str::ReplaceWithCopy(&displayName, name);
}

// The async copy owns the completion callback from here on.
LoadArgs* LoadArgs::CloneForAsync() {
    LoadArgs* res = new LoadArgs(fileName, win);
    res->SetDisplayName(displayName);
    if (tabState) {
        res->tabState = CloneTabState(tabState);
        res->ownsTabState = true;
    }
    res->targetTab = this->targetTab;
    res->forceReuse = this->forceReuse;
    res->forceNewWindow = this->forceNewWindow;
    res->showWin = this->showWin;
    res->noPlaceWindow = this->noPlaceWindow;
    res->isNewWindow = this->isNewWindow;
    res->placeWindow = this->placeWindow;
    res->lazyLoad = this->lazyLoad;
    res->activateExistingInWindow = this->activateExistingInWindow;
    res->noSavePrefs = this->noSavePrefs;
    res->onFinished = onFinished;
    onFinished = {};
    res->deferLoadingUi = deferLoadingUi;
    res->hwndPwdParent = this->hwndPwdParent;
    res->engine = this->engine;
    res->initialDisplayMode = this->initialDisplayMode;
    res->initialZoom = this->initialZoom;
    res->ebookLayoutAspect = this->ebookLayoutAspect;
    res->skipHistory = this->skipHistory;
    res->deferTabUpdate = this->deferTabUpdate;
    return res;
}

// lets the shell open a URI for any supported scheme in
// the appropriate application (web browser, mail client, etc.)
bool SumatraLaunchBrowser(Str url) {
    if (gPluginMode) {
        // pass the URI back to the browser
        ReportIf(len(gWindows) == 0);
        if (len(gWindows) == 0) {
            return false;
        }
        HWND plugin = gWindows[0]->hwndFrame;
        HWND parent = GetAncestor(plugin, GA_PARENT);
        int urlLen = len(url);
        if (!parent || len(url) == 0 || (urlLen > 4096)) {
            return false;
        }
        TempStr urlZ = str::DupTemp(url);
        COPYDATASTRUCT cds = {0x4C5255 /* URL */, (DWORD)urlZ.len + 1, urlZ.s};
        return SendMessageW(parent, WM_COPYDATA, (WPARAM)plugin, (LPARAM)&cds);
    }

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
        return false;
    }

    return LaunchFileShell(url, {}, StrL("open"));
}

void PdfScriptMsgBox(MainWindow* win, Str msg, Str caption, bool askYesNo, const Func1<bool>& onAnswer) {
    uint flags = askYesNo ? MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 : MB_OK | MB_ICONINFORMATION;
    int res = MessageBoxW(win->hwndFrame, ToWStrTemp(msg).s, ToWStrTemp(caption).s, flags | MB_SETFOREGROUND);
    onAnswer.Call(res == IDYES || res == IDOK);
}

void PdfScriptRunCommand(MainWindow* win, int cmdId) {
    HwndPostCommand(win->hwndFrame, cmdId);
}

void SwitchToDisplayMode(MainWindow* win, DisplayMode displayMode, bool keepContinuous) {
    if (!win->IsDocLoaded()) {
        return;
    }

    win->ctrl->SetDisplayMode(displayMode, keepContinuous);
    UpdateToolbarState(win);
}

WindowTab* FindTabByController(DocController* ctrl) {
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (tab->ctrl == ctrl) {
                return tab;
            }
        }
    }
    return nullptr;
}

static WindowTab* FindTabByEngineForCache(EngineBase* engine) {
    if (!engine) {
        return nullptr;
    }
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (tab->GetEngine() == engine) {
                return tab;
            }
        }
    }
    return nullptr;
}

static WindowTab* CurrentTabForCache() {
    HWND fg = GetForegroundWindow();
    for (MainWindow* win : gWindows) {
        if (win->hwndFrame == fg) {
            return win->CurrentTab();
        }
    }
    if (len(gWindows) > 0) {
        return gWindows[0]->CurrentTab();
    }
    return nullptr;
}

static WindowTab* FindTabByFileInWindow(Str normPath, MainWindow* win) {
    for (WindowTab* tab : win->Tabs()) {
        if (len(tab->filePath) > 0 && path::IsSame(tab->filePath, normPath)) {
            return tab;
        }
    }
    return nullptr;
}

// tab showing path in limitWin, or in any main window if limitWin is null
WindowTab* FindTabByFilePath(Str path, MainWindow* limitWin) {
    if (len(path) == 0) {
        return nullptr;
    }
    TempStr normPath = path::NormalizeTemp(path);
    if (limitWin) {
        return FindTabByFileInWindow(normPath, limitWin);
    }
    for (MainWindow* win : gWindows) {
        if (WindowTab* tab = FindTabByFileInWindow(normPath, win)) {
            return tab;
        }
    }
    return nullptr;
}

// Runs a command in win, as if picked from its menu.
void ExecuteCmd(MainWindow* win, int cmdId) {
    HwndSendCommand(win->hwndFrame, cmdId);
}

// Find the first window showing a given PDF file
// note: background tabs are only searched if focusTab is true
// when limitWin is set, only that window's tabs are considered
MainWindow* FindMainWindowByFile(Str file, bool focusTab, MainWindow* limitWin) {
    WindowTab* tab = nullptr;
    if (len(file) == 0) {
        return nullptr;
    }
    if (!limitWin && gMostRecentlyOpenedDoc != nullptr) {
        auto lastPath = gMostRecentlyOpenedDoc->GetFilePath();
        if (path::IsSame(lastPath, file)) {
            tab = FindTabByController(gMostRecentlyOpenedDoc);
        }
    }
    if (!tab) {
        tab = FindTabByFilePath(file, limitWin);
    }
    if (!tab) {
        return nullptr;
    }
    if (focusTab) {
        SelectTabInWindow(tab);
    }
    return tab->win;
}

// The window showing file that we can bring to the front without switching the
// user's virtual desktop, selecting its tab. Picks the same window as
// FindMainWindowByFile() whenever that one is on the current desktop; only when
// it isn't do we look for another window here that also shows the file, and
// under OpenOnOtherDesktop = move we pull the found window onto this desktop.
MainWindow* FindMainWindowToActivate(Str file, MainWindow* limitWin) {
    MainWindow* win = FindMainWindowByFile(file, false, limitWin);
    if (win && !CanFocusWithoutDesktopSwitch(win->hwndFrame)) {
        MainWindow* here = nullptr;
        for (int i = 0; !limitWin && i < len(gWindows); i++) {
            MainWindow* w = gWindows[i];
            if (FindTabByFilePath(file, w) && CanFocusWithoutDesktopSwitch(w->hwndFrame)) {
                here = w;
                break;
            }
        }
        if (here) {
            win = here;
        } else if (!BringToCurrentDesktop(win->hwndFrame)) {
            win = nullptr;
        }
    }
    if (win) {
        SelectTabInWindow(FindTabByFilePath(file, win));
    }
    return win;
}

// Paths currently being loaded. Tabs are only created in LoadDocumentFinish, so
// without this set a second open for the same path (common when Explorer multi-
// opens password PDFs: cmdline load + reuseInstance DDE/COPYDATA during the
// password dialog message pump) would create a duplicate tab. UI thread only.
static StrVec gFilesLoading;

static int IndexOfLoadingFile(Str path) {
    if (len(path) == 0) {
        return -1;
    }
    int n = len(gFilesLoading);
    // Fast path: entries are stored normalized, but the caller often already has
    // the same string (or only differs by case). Avoid NormalizeTemp / IsSame —
    // both can hit the network on UNC paths and stall the UI.
    for (int i = 0; i < n; i++) {
        if (str::EqI(gFilesLoading[i], path)) {
            return i;
        }
    }
    TempStr norm = path::NormalizeTemp(path);
    if (len(norm) == 0 || str::EqI(norm, path)) {
        return -1; // already compared as-is
    }
    for (int i = 0; i < n; i++) {
        if (str::EqI(gFilesLoading[i], norm)) {
            return i;
        }
    }
    return -1;
}

// True if a tab already shows this file, or a load for it is already in progress
// (tab is only created when load finishes, so mid-password / async loads need this).
// A tab on another virtual desktop doesn't count: callers use this to skip the
// open, and the open should instead resolve on the current desktop (as a second
// copy, or by moving the window here, per OpenOnOtherDesktop). A load in
// progress always counts - it has no window yet, and starting a second one is
// what #4576 was about.
bool IsDocumentOpenOrLoading(Str file) {
    if (len(file) == 0) {
        return false;
    }
    for (auto& w : gWindows) {
        if (FindTabByFilePath(file, w) && CanFocusWithoutDesktopSwitch(w->hwndFrame)) {
            return true;
        }
    }
    return IndexOfLoadingFile(file) >= 0;
}

// Mark/unmark a path as currently loading. Call from the UI thread only.
void BeginDocumentLoad(Str file) {
    if (len(file) == 0) {
        return;
    }
    if (IndexOfLoadingFile(file) >= 0) {
        return;
    }
    gFilesLoading.Append(path::NormalizeTemp(file));
}

void EndDocumentLoad(Str file) {
    int idx = IndexOfLoadingFile(file);
    if (idx >= 0) {
        gFilesLoading.RemoveAt(idx);
    }
}

static bool gShowPassword = false;

class HwndPasswordUI : public PasswordUI {
    HWND hwnd;
    int pwdIdx;
    bool triedCliPwd = false;

  public:
    explicit HwndPasswordUI(HWND hwnd) : hwnd(hwnd), pwdIdx(0) {}

    Str GetPassword(Str path, u8* fileDigest, u8 decryptionKeyOut[32], bool* saveKey) override;
    bool ConfirmCaj2pdfDownload() override;
};

constexpr int kBtnIdDownloadCaj2pdf = 100;

// runs on the load thread, like the password dialog
bool HwndPasswordUI::ConfirmCaj2pdfDownload() {
    if (gSettings->noCaj2pdfConverterDownload || IsStressTesting() || !hwnd || !IsWindow(hwnd)) {
        return false;
    }

    TASKDIALOG_BUTTON buttons[2];
    buttons[0].nButtonID = kBtnIdDownloadCaj2pdf;
    buttons[0].pszButtonText = CWStrTemp(Tr("&Download caj2pdf"));
    buttons[1].nButtonID = IDCANCEL;
    buttons[1].pszButtonText = CWStrTemp(Tr("&Cancel"));

    DWORD flags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    if (trans::IsCurrLangRtl()) {
        flags |= TDF_RTL_LAYOUT;
    }
    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.hwndParent = hwnd;
    cfg.dwFlags = (TASKDIALOG_FLAGS)flags;
    cfg.pszWindowTitle = CWStrTemp(Tr("Download caj2pdf"));
    cfg.pszMainInstruction = CWStrTemp(Tr("Opening CAJ files needs the caj2pdf converter"));
    cfg.pszMainIcon = TD_INFORMATION_ICON;
    cfg.cButtons = dimof(buttons);
    cfg.pButtons = buttons;
    cfg.nDefaultButton = kBtnIdDownloadCaj2pdf;
    cfg.pszVerificationText = CWStrTemp(Tr("Do&n't ask again"));

    int pressed = 0;
    BOOL dontAsk = FALSE;
    HRESULT hr = TaskDialogIndirect(&cfg, &pressed, nullptr, &dontAsk);
    if (hr == S_OK && pressed == kBtnIdDownloadCaj2pdf) {
        return true;
    }
    if (hr == S_OK && dontAsk) {
        gSettings->noCaj2pdfConverterDownload = true;
        uitask::Post(MkFunc0Void(ScheduleSaveSettings), "SaveNoCaj2pdfDownload");
    }
    return false;
}

/* Get password for a given path, can be nullptr if user cancelled the
   dialog box or if the encryption key has been filled in instead.
   Caller needs to free() the result. */
Str HwndPasswordUI::GetPassword(Str path, u8* fileDigest, u8 decryptionKeyOut[32], bool* saveKey) {
    FileState* fileFromHistory = FileHistoryFindByPath(path);
    if (fileFromHistory && fileFromHistory->decryptionKey && fileDigest && decryptionKeyOut) {
        TempStr fingerprint = str::MemToHexTemp(Str((const char*)fileDigest, 16));
        Str decryptionKey = fileFromHistory->decryptionKey;
        *saveKey = str::TrimPrefix(decryptionKey, fingerprint);
        if (*saveKey && str::HexToMem(decryptionKey, Str((char*)decryptionKeyOut, 32))) {
            return {};
        }
    }

    *saveKey = false;

    if (!triedCliPwd && gCli && gCli->password) {
        triedCliPwd = true;
        return str::Dup(gCli->password);
    }

    // try the list of default passwords before asking the user
    if (pwdIdx < len(*gSettings->defaultPasswords)) {
        Str pwd = (*gSettings->defaultPasswords)[pwdIdx++];
        return str::Dup(pwd);
    }

    if (IsStressTesting()) {
        return {};
    }

    // can't show a dialog (e.g. thumbnail generation thread)
    if (!hwnd) {
        return {};
    }

    // extract the filename from the URL in plugin mode instead
    // of using the more confusing temporary filename
    if (gPluginMode) {
        TempStr urlName = url::GetFileNameTemp(gPluginURL);
        if (urlName) {
            path = urlName;
        }
    }
    path = path::GetBaseNameTemp(Str(path));

    // the window was closed while the document loaded: its load is discarded, don't ask
    if (!IsWindow(hwnd)) {
        logf("HwndPasswordUI::GetPassword: window closed, not asking for '%s'\n", path);
        return {};
    }
    // make sure that the password dialog is visible
    HwndToForeground(hwnd);

    // remembering the password requires saving per-document state
    bool canRememberPwd = SettingsRememberOpenedFiles() && gSettings->rememberStatePerDocument;
    bool* rememberPwd = canRememberPwd ? saveKey : nullptr;
    return ShowGetPasswordDialog(hwnd, path, rememberPwd, &gShowPassword);
}

// a PDF a dialog reads pages from (Merge PDF); asks for its password like opening it in a tab
EngineBase* CreatePdfEngineForDialog(Str path, HWND hwnd) {
    HwndPasswordUI pwdUI(hwnd);
    return CreateEngineMupdfFromFile(path, FileType::PDF, DpiGet(), &pwdUI);
}

// update global windowState for next default launch when either
// no pdf is opened or a document without window dimension information
void RememberDefaultWindowPosition(MainWindow* win) {
    // ignore spurious WM_SIZE and WM_MOVE messages happening during initialization
    if (!HwndIsVisible(win->hwndFrame)) {
        return;
    }
    if (win->isQuickLook) {
        return;
    }

    // While a document is still loading, the frame may be briefly shown at the
    // restored (non-maximized) WindowPos size before SW_MAXIMIZE/fullscreen is
    // applied. Do not persist that transient size over a maximized/fullscreen
    // WindowState preference (fixes #5529). Only apply this while a tab is
    // actually loading — a home/empty window must still record the user's
    // normal (non-maximized) size when they resize or close it.
    if (!win->IsDocLoaded() && WindowHasDocumentLoading(win)) {
        int intended = gSettings->windowState;
        if (intended == WIN_STATE_MAXIMIZED && !IsZoomed(win->hwndFrame)) {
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
    } else if (IsZoomed(win->hwndFrame)) {
        gSettings->windowState = WIN_STATE_MAXIMIZED;
    } else if (!IsIconic(win->hwndFrame)) {
        gSettings->windowState = WIN_STATE_NORMAL;
    }

    // win->sidebarDx is the layout's source of truth; the toc box rect is
    // stale when the sidebar is hidden or only favorites are showing
    gSettings->sidebarDx = win->sidebarDx > 0 ? win->sidebarDx : HwndWindowRect(win->sidebarTop->hwnd).dx;

    if (IsIconic(win->hwndFrame) || win->InPresentation()) {
        return;
    }

    if (WIN_STATE_NORMAL == gSettings->windowState) {
        gSettings->windowPos = HwndWindowRect(win->hwndFrame);
    } else if (WIN_STATE_MAXIMIZED == gSettings->windowState) {
        // use GetWindowPlacement to get the non-maximized position
        // so we know which monitor the window is on (for #5277)
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (GetWindowPlacement(win->hwndFrame, &wp)) {
            gSettings->windowPos = ToRect(wp.rcNormalPosition);
        }
    }
}

static void EnsureFrameVisibility(Rect& rect) {
    Rect work = GetWorkAreaRect(rect, nullptr);
    int dpi = DpiGetForPoint(rect.x + rect.dx / 2, rect.y + rect.dy / 2);
    int resizeDy = DpiGetSystemMetrics(SM_CYFRAME, dpi) + DpiGetSystemMetrics(SM_CXPADDEDBORDER, dpi);
    int beforeTop = work.y - rect.y;
    int afterBottom = rect.y + rect.dy - work.y - work.dy;
    bool spansWorkHeight = beforeTop >= 0 && beforeTop <= resizeDy && afterBottom >= 0 && afterBottom <= resizeDy;

    // A vertically snapped frame can extend past the work area by its invisible resize margins.
    int top = rect.y;
    int height = rect.dy;
    EnsureAreaVisibility(rect);
    if (spansWorkHeight) {
        rect.y = top;
        rect.dy = height;
    }
}

static void UpdateDisplayStateWindowRect(MainWindow* win, FileState* fs, bool updateGlobal = true) {
    if (updateGlobal) {
        RememberDefaultWindowPosition(win);
    }

    fs->windowState = gSettings->windowState;
    fs->windowPos = gSettings->windowPos;
    fs->sidebarDx = gSettings->sidebarDx;
}

static void UpdateSidebarDisplayState(WindowTab* tab, FileState* fs) {
    ReportIf(!tab);
    MainWindow* win = tab->win;
    fs->showToc = tab->showToc;
    str::ReplaceWithCopy(&fs->sidebarView, SidebarViewToStr(tab->sidebarView));
    if (win->tocLoaded && IsCurrentTab(win, tab)) {
        TocTree* tocTree = tab->currToc;
        if (tocTree) {
            UpdateTocExpansionState(tab->tocState, win->tocTreeView, tocTree);
        }
    }
    *fs->tocState = tab->tocState;
}

void UpdateTabFileDisplayStateForTab(WindowTab* tab) {
    if (!tab || !tab->ctrl || tab->skipHistory) {
        return;
    }
    MainWindow* win = tab->win;
    // TODO: this is called multiple times for each tab
    RememberDefaultWindowPosition(win);
    Str fp = tab->filePath;
    FileState* fs = FileHistoryFindByPath(fp);
    if (!fs) {
        return;
    }
    tab->ctrl->GetDisplayState(fs);
    UpdateDisplayStateWindowRect(win, fs, false);
    UpdateSidebarDisplayState(tab, fs);
}

uint MbRtlReadingMaybe() {
    if (IsUIRtl()) {
        return MB_RTLREADING;
    }
    return 0;
}

void MessageBoxWarning(HWND hwnd, Str msg, Str title) {
    uint type = MB_OK | MB_ICONEXCLAMATION | MbRtlReadingMaybe();
    if (len(title) == 0) {
        title = Tr("Warning");
    }
    MsgBox(hwnd, msg, title, type);
}

static BOOL CALLBACK SetRtlCallback(HWND hwnd, LPARAM lParam) {
    HwndSetRtl(hwnd, (bool)lParam);
    return TRUE;
}

// updates the layout for a window to either left-to-right or right-to-left
// depending on the currently used language (see IsUIRtl)
static void UpdateWindowRtlLayout(MainWindow* win) {
    bool wasRTL = HwndIsRtl(win->hwndFrame);
    bool isRTL = IsUIRtl();
    if (wasRTL == isRTL) {
        return;
    }

    // https://www.microsoft.com/middleeast/msdn/mirror.aspx
    HwndSetRtl(win->hwndFrame, isRTL);
    EnumChildWindows(win->hwndFrame, SetRtlCallback, (LPARAM)isRTL);

    // https://github.com/sumatrapdfreader/sumatrapdf/issues/5326
    // Rtl reverses mouse positions on x-axis which messes up
    // identification of elements on page
    // I could 1. UnmirrorRtl() or 2. make canvas always non-rtl
    // for now chose 2
    HwndSetRtl(win->hwndCanvas, false);
    // tabs use LTR hwnd coords for painting/hit-testing; RTL tab order follows parent
    if (win->tabsCtrl) {
        HwndSetRtl(win->tabsCtrl->hwnd, false);
    }
    // Setting WS_EX_LAYOUTRTL on the canvas (EnumChildWindows above) can
    // recreate the double-buffer from an RTL DC. Rebuild it now that the
    // canvas is LTR again, or the page stays mirrored after leaving RTL.
    if (win->buffer) {
        delete win->buffer;
        win->buffer = nullptr;
        win->canvasRc = {};
        win->UpdateCanvasSize();
    }

    bool topVisible = win->uiState.sidebarTopVisible;
    bool bottomVisible = gSettings->showFavorites;
    if (topVisible || bottomVisible) {
        SetSidebarVisibility(win, false, false);
    }

    if (win->tabsCtrl) win->tabsCtrl->LayoutTabs();

    SetWindowPos(win->hwndFrame, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE);
    RelayoutCaption(win);

    RelayoutNotifications(win->hwndCanvas);

    // TODO: also update the canvas scrollbars (?)

    // ensure that the ToC sidebar is on the correct side and that its
    // title and close button are also correctly laid out
    if (topVisible || bottomVisible) {
        SetSidebarVisibility(win, topVisible, bottomVisible);
        if (topVisible) {
            SendMessageW(win->sidebarTop->hwnd, WM_SIZE, 0, 0);
        }
        if (win->uiState.sidebarMiddleVisible) {
            SendMessageW(win->sidebarMiddle->hwnd, WM_SIZE, 0, 0);
        }
        if (bottomVisible) {
            SendMessageW(win->sidebarBottom->hwnd, WM_SIZE, 0, 0);
        }
    }
    ReCreateToolbar(win);
    // RTL is not part of the layout snapshot; force a full relayout and repaint
    win->uiState.layout = {};
    ScheduleUiUpdate(win);
    uint redrawFlags = RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW;
    RedrawWindow(win->hwndFrame, nullptr, nullptr, redrawFlags);
}

static bool IsMenubarVisible() {
    if (SettingsUseTabs()) {
        return gSettings->showMenubarWithTabs;
    }
    return gSettings->showMenubar;
}

static bool MenuBarButtonsNeedRebuild(HMENU oldMenu, HMENU newMenu) {
    int oldCount = oldMenu ? GetMenuItemCount(oldMenu) : 0;
    int newCount = newMenu ? GetMenuItemCount(newMenu) : 0;
    if (oldCount != newCount) {
        return true;
    }
    MENUITEMINFOW oldMii{};
    oldMii.cbSize = sizeof(MENUITEMINFOW);
    oldMii.fMask = MIIM_SUBMENU | MIIM_STRING;
    MENUITEMINFOW newMii = oldMii;
    for (int i = 0; i < newCount; i++) {
        oldMii.dwTypeData = nullptr;
        oldMii.cch = 0;
        newMii.dwTypeData = nullptr;
        newMii.cch = 0;
        GetMenuItemInfoW(oldMenu, i, TRUE, &oldMii);
        GetMenuItemInfoW(newMenu, i, TRUE, &newMii);
        if (!!oldMii.hSubMenu != !!newMii.hSubMenu || oldMii.cch != newMii.cch) {
            return true;
        }
        if (oldMii.cch == 0) {
            continue;
        }

        oldMii.cch++;
        newMii.cch++;
        WCHAR* oldName = AllocArrayTemp<WCHAR>((int)oldMii.cch);
        WCHAR* newName = AllocArrayTemp<WCHAR>((int)newMii.cch);
        oldMii.dwTypeData = oldName;
        newMii.dwTypeData = newName;
        GetMenuItemInfoW(oldMenu, i, TRUE, &oldMii);
        GetMenuItemInfoW(newMenu, i, TRUE, &newMii);
        if (!wstr::Eq(WStr(oldName), WStr(newName))) {
            return true;
        }
    }
    return false;
}

// After the menu changes (e.g. home page -> document), repaint the menu bar so
// stale caption/rebar pixels are not left behind (issue #5763).
static void RedrawMenuBarForWindow(MainWindow* win) {
    if (!win || win->IsFullScreenOrPresentation() || !IsMenubarVisible()) {
        return;
    }
    if (win->tabsInTitlebar) {
        if (!IsShowingMenuBarRebar(win)) {
            return;
        }
        RelayoutCaption(win);
        RECT r = ToRECT(win->captionRect);
        HwndInvalidateRect(win->hwndFrame, win->captionRect, true);
        RedrawWindow(win->hwndFrame, &r, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
        if (win->hwndMenuReBar) {
            RedrawWindow(win->hwndMenuReBar, nullptr, nullptr,
                         RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        }
        if (win->tabsCtrl && win->tabsCtrl->IsVisible()) {
            RedrawWindow(win->tabsCtrl->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW);
        }
    } else if (GetMenu(win->hwndFrame)) {
        DrawMenuBar(win->hwndFrame);
    }
}

void RebuildMenuBarForWindow(MainWindow* win) {
    HMENU oldMenu = win->menu;
    win->menu = BuildMenu(win);
    bool redrawMenuBar = false;
    if (!win->IsFullScreenOrPresentation() && IsMenubarVisible()) {
        if (win->tabsInTitlebar) {
            // use rebar menu bar instead of native menu when tabs are in titlebar
            if (IsShowingMenuBarRebar(win)) {
                if (MenuBarButtonsNeedRebuild(oldMenu, win->menu)) {
                    RebuildMenuBarButtons(win);
                    redrawMenuBar = true;
                }
            }
        } else {
            SetMenu(win->hwndFrame, win->menu);
            redrawMenuBar = true;
        }
    }
    DestroyMenu(oldMenu);
    if (redrawMenuBar) {
        RedrawMenuBarForWindow(win);
    }
}

struct ControllerCallbackHandler : DocControllerCallback {
    MainWindow* win{nullptr};

  public:
    explicit ControllerCallbackHandler(MainWindow* win) : win(win) {}
    ~ControllerCallbackHandler() override = default;

    void Repaint() override { ScheduleRepaint(win, 0); }
    void PageNoChanged(DocController* ctrl, int pageNo) override;
    void ZoomChanged(DocController* ctrl, float zoomVirtual) override;
    void UpdateScrollbars(DisplayModel* dm, Size canvas) override;
    void RequestRendering(DisplayModel* dm, int pageNo) override;
    void RequestPredictiveRendering(DisplayModel* dm, int originPageNo, const int* pages, int nPages) override;
    void CleanUp(DisplayModel* dm) override;
    void GotoLink(IPageDestination* dest) override { win->linkHandler->GotoLink(dest); }
    void FocusFrame(bool always) override;
    void SaveDownload(Str url, Str /*data*/) override;
    void FindResultReceived(int gen, int current, int total) override {
        BrowserFindResultReceived(win, gen, current, total);
    }
    void FindAllResultReceived(Str payload) override { BrowserFindAllResultReceived(win, payload); }
    void TocChanged(DocController* ctrl) override;
    void PagesRenumbered(DisplayModel* dm) override;
    void TrimScanProgress(DisplayModel* dm, int done, int total) override {
        // a scan that ended (or was cancelled) removes the notification whichever
        // tab is showing; progress only shows for the tab that is
        bool ended = total <= 0 || done >= total;
        if (ended || win->AsFixed() == dm) {
            ShowTrimScanProgress(win, done, total);
        }
    }
};

void ControllerCallbackHandler::TocChanged(DocController* ctrl) {
    WindowTab* tab = FindTabByController(ctrl);
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    if (!IsCurrentTab(win, tab)) {
        tab->currToc = nullptr;
        return;
    }
    if (win->tocLoaded) {
        ReloadTocTree(tab);
    } else if (tab->showToc) {
        SetTocVisibility(win, true);
    }
    ToolbarUpdateStateForWindow(win, false);
}

// a chapter shifted dm's flat page numbering; refresh everything keyed by
// the old pageNo, remapping both selection kinds instead of clearing them.
void ControllerCallbackHandler::PagesRenumbered(DisplayModel* dm) {
    if (win->AsFixed() != dm) {
        return;
    }
    RemapSelOnRenumber(win, dm);
    RemapTextSelection(dm);
    if (win->findThread || win->findCountThread) {
        AbortFinding(win, true);
    }
    UpdateToolbarPageText(win, dm->PageCount());
    UpdateTabPageText(win->CurrentTab());
    SidebarPagesChanged(win);
    UpdateTocSelection(win, dm->CurrentPageNo());
    win->RedrawAll();
}

DocControllerCallback* CreateControllerCallbackHandler(MainWindow* win) {
    return new ControllerCallbackHandler(win);
}

EngineBase* CreateEngineForThumbnail(Str path) {
    HwndPasswordUI pwdUI(nullptr);
    return CreateEngineFromFile(path, &pwdUI, true);
}

/* Send the request to render a given page to a rendering thread */
void ControllerCallbackHandler::RequestRendering(DisplayModel* dm, int pageNo) {
    ReportIf(!dm);
    if (!dm) {
        return;
    }
    // don't render any plain images on the rendering thread,
    // they'll be rendered directly in DrawDocument during
    // WM_PAINT on the UI thread
    if (dm->ShouldCacheRendering(pageNo)) {
        gRenderCache->RequestRendering(dm, pageNo);
    }
    ScheduleAutoOcr(win, dm);
}

void ControllerCallbackHandler::RequestPredictiveRendering(DisplayModel* dm, int originPageNo, const int* pages,
                                                           int nPages) {
    ReportIf(!dm);
    if (!dm) {
        return;
    }
    gRenderCache->RequestPredictiveRendering(dm, originPageNo, pages, nPages);
}

void ControllerCallbackHandler::CleanUp(DisplayModel* dm) {
    gRenderCache->CancelRenderingBlocking(dm);
    gRenderCache->FreeForDisplayModel(dm);
}

// ~DisplayModel waits for in-flight renders (CleanUp -> CancelRenderingBlocking)
// because a render thread keeps using the model and its engine until the current
// page is done, and mupdf only checks the abort cookie between display-list ops
// -- one image decode isn't interruptible. Doing that wait on the UI thread froze
// the app for the length of the decode on every tab close.
//
// So hand the model to a scratch thread that does the waiting, and delete it back
// on the UI thread once no render is using it: the delete itself keeps running on
// the UI thread (it touches gRenderCache and the engine), only the waiting moves
// off it. The one thing that can't survive the delay is the model's callback
// handler -- see DeleteControllerFinish().
static AtomicInt gPendingControllerDeletes;

static void DeleteControllerFinish(DocController* ctrl) {
    DisplayModel* dm = ctrl->AsFixed();
    if (dm) {
        // ctrl->cb is the MainWindow's ControllerCallbackHandler and the window
        // can be closed while we're waiting, so don't let ~DisplayModel call
        // into it (cf. DeleteOrphanedController). Do CleanUp()'s work here
        // instead: the renders are already done, this just drops the cache.
        gRenderCache->FreeForDisplayModel(dm);
        ctrl->cb = nullptr;
    }
    delete ctrl;
    AtomicIntDec(&gPendingControllerDeletes);
}

static void WaitForRendersThenDelete(DocController* ctrl) {
    // blocking wait, but we're not the UI thread
    gRenderCache->CancelRenderingBlocking(ctrl->AsFixed());
    auto fn = MkFunc0<DocController>(DeleteControllerFinish, ctrl);
    uitask::Post(fn, "DeleteControllerFinish");
}

void DeleteControllerAsync(DocController* ctrl) {
    if (!ctrl) {
        return;
    }
    DisplayModel* dm = ctrl->AsFixed();
    if (!dm) {
        // only DisplayModel is rendered by the render threads
        delete ctrl;
        return;
    }
    // no new requests for this model from here on
    dm->Retire();
    gRenderCache->AbortRendering(dm);
    if (!gRenderCache->IsRenderingFor(dm)) {
        // nothing to wait for, the common case
        delete ctrl;
        return;
    }
    AtomicIntInc(&gPendingControllerDeletes);
    auto fn = MkFunc0<DocController>(WaitForRendersThenDelete, ctrl);
    if (!StartThread(fn, StrL("DeleteController"))) {
        // couldn't spawn: fall back to deleting (and waiting) right here
        AtomicIntDec(&gPendingControllerDeletes);
        delete ctrl;
    }
}

// Called during shutdown, before the render cache goes away: the scratch threads
// use gRenderCache and their deletes are queued as ui tasks.
static void WaitForPendingControllerDeletes() {
    while (AtomicIntGet(&gPendingControllerDeletes) > 0) {
        uitask::DrainQueue();
        Sleep(10);
    }
    uitask::DrainQueue();
}

void ControllerCallbackHandler::FocusFrame(bool always) {
    if (always || !FindMainWindowByHwnd(GetFocus())) {
        HwndSetFocus(win->hwndFrame);
    }
}

void ControllerCallbackHandler::SaveDownload(Str url, Str data) {
    TempStr path = url::GetFileNameTemp(url);
    SaveDataToFile(win->hwndFrame, path, data);
}

// True if the standard scrollbar actually occupies non-client space. ShowScrollBar
// while the window is hidden can set WS_VSCROLL / WS_HSCROLL without WM_NCCALCSIZE,
// so the style bit is on but the client is not shrunk and no bar is painted
// (session restore, issue #6028).
static bool WinScrollBarHasClientGap(HWND hwnd, int bar) {
    Rect wr = HwndWindowRect(hwnd);
    Rect cr = HwndClientRect(hwnd);
    int gap = (bar == SB_VERT) ? (wr.dx - cr.dx) : (wr.dy - cr.dy);
    return gap >= 4;
}

// ShowScrollBar is a no-op when the style bit already matches. Calling it
// anyway sends WINDOWPOS/WM_SIZE, which re-enters UpdateCanvasSize and
// UpdateScrollbars (hang: ScrollbarInSinglePage + zoom, issue #5969).
// If the bit is already on but the bar was never laid out (hidden restore),
// hide then show so WM_NCCALCSIZE runs. ShowScrollBar(TRUE) alone does not
// layout when the bit is already set.
void ShowWinScrollBar(HWND hwnd, int bar, BOOL show) {
    DWORD bit = (bar == SB_HORZ) ? WS_HSCROLL : WS_VSCROLL;
    DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE);
    bool isShown = (style & bit) != 0;
    bool want = show != FALSE;
    if (isShown == want) {
        if (!want || !HwndIsVisible(hwnd) || WinScrollBarHasClientGap(hwnd, bar)) {
            return;
        }
        ShowScrollBar(hwnd, bar, FALSE);
    }
    ShowScrollBar(hwnd, bar, show);
    if (want) {
        RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
    }
}

// SetScrollInfo with redraw repaints the bar (and starts comctl32's thumb fade)
// on every call, even for the same values; scrolling calls this on every step.
// Skip it when nothing changed, and when only the position did, redraw only if
// the thumb moved: the position is in document pixels, the thumb in track pixels.
static void SetCanvasScrollInfo(HWND hwnd, int bar, SCROLLINFO* si, BOOL redraw) {
    SCROLLINFO cur{};
    cur.cbSize = sizeof(cur);
    cur.fMask = SIF_ALL;
    bool haveCur = GetScrollInfo(hwnd, bar, &cur) != FALSE;
    bool sameRange = haveCur && cur.nMin == si->nMin && cur.nMax == si->nMax && cur.nPage == si->nPage;
    // SIF_DISABLENOSCROLL also sets the enabled state of a bar that can't scroll
    bool canScroll = (int)si->nPage <= si->nMax - si->nMin;
    if (sameRange && (canScroll || !(si->fMask & SIF_DISABLENOSCROLL)) && cur.nPos == si->nPos) {
        return;
    }
    if (!redraw || !sameRange) {
        SetScrollInfo(hwnd, bar, si, redraw);
        return;
    }
    LONG objId = bar == SB_VERT ? OBJID_VSCROLL : OBJID_HSCROLL;
    SCROLLBARINFO before{};
    before.cbSize = sizeof(before);
    bool haveBefore = GetScrollBarInfo(hwnd, objId, &before) != FALSE;
    SetScrollInfo(hwnd, bar, si, FALSE);
    SCROLLBARINFO after{};
    after.cbSize = sizeof(after);
    bool thumbMoved = !haveBefore || !GetScrollBarInfo(hwnd, objId, &after) || before.xyThumbTop != after.xyThumbTop ||
                      before.xyThumbBottom != after.xyThumbBottom;
    if (thumbMoved) {
        SetScrollInfo(hwnd, bar, si, TRUE);
    }
}

// About / empty window has no document: no native or overlay bars (issue #6062).
static void HideCanvasScrollbars(MainWindow* win) {
    if (!win) {
        return;
    }
    OverlayScrollbarShow(win->overlayScrollV, false);
    OverlayScrollbarShow(win->overlayScrollH, false);
    HWND hwnd = win->hwndCanvas;
    if (!hwnd) {
        return;
    }
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    SetScrollInfo(hwnd, SB_VERT, &si, FALSE);
    SetScrollInfo(hwnd, SB_HORZ, &si, FALSE);
    ShowScrollBar(hwnd, SB_BOTH, FALSE);
    DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE);
    if (style & (WS_VSCROLL | WS_HSCROLL)) {
        SetWindowLongW(hwnd, GWL_STYLE, (LONG)(style & ~(WS_VSCROLL | WS_HSCROLL)));
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
    // Losing the bars grows the client area over the strips they occupied, and
    // none of the calls above sends a WM_SIZE. canvasRc and the double buffer
    // would still describe the smaller area, so the next paint stops a
    // scrollbar's width short and the old bars stay on screen (issue #6062).
    win->UpdateCanvasSize();
    // Home laid out for the narrower canvas would leave that strip black and
    // not show its own bar again, as WM_SIZE would have (issue #6462)
    if (win->IsCurrentTabAbout()) {
        HomePageRelayout(win);
    }
    HwndInvalidate(hwnd);
}

int ScrollbarModeFromPrefs() {
    // embedded hosts get native scrollbars; override here, not in gSettings,
    // so the user's choice isn't written back to the settings file
    if (gMyWindowWasEmbedded) {
        return kScrollbarWindows;
    }
    int idx = SeqStrIndexIS(gScrollbarModeNames, gSettings->scrollbars);
    if (idx < 0) {
        idx = kScrollbarWindows;
    }
    return idx;
}

OverlayScrollbar::Mode ScrollbarsOverlayMode() {
    if (ScrollbarModeFromPrefs() == kScrollbarOverlay) {
        return OverlayScrollbar::Mode::Thick;
    }
    return OverlayScrollbar::Mode::Smart;
}

// Reverse the content-row HBox so the sidebar is on the right. RTL frames
// already mirror via WS_EX_LAYOUTRTL, so don't also reverse the HBox.
static bool SidebarOnRightLayout() {
    return gSettings && gSettings->sidebarOnRight && !IsUIRtl();
}

void ControllerCallbackHandler::UpdateScrollbars(DisplayModel* dm, Size canvas) {
    // background tab (Home, another document) must not drive this window's bars
    if (win->AsFixed() != dm) {
        return;
    }

    // called on every viewport change, so this is where scrolling is noticed;
    // the recompute itself is debounced
    KeyboardLinkFollowingViewportChanged(win);

    // ShowScrollBar can send WM_SIZE synchronously. Apply the new client size
    // once the bars are configured, not in the middle of this call (issue #5969).
    static int depth = 0;
    if (depth >= 3) {
        return;
    }
    depth++;
    win->suppressCanvasSizeUpdate = true;
    Rect rcBefore = HwndClientRect(win->hwndCanvas);
    defer {
        win->suppressCanvasSizeUpdate = false;
        depth--;
        if (win->hwndCanvas && !(HwndClientRect(win->hwndCanvas) == rcBefore)) {
            win->UpdateCanvasSize();
        }
    };

    bool hideScrollbar = ScrollbarsAreHidden();
    bool useOverlay = ScrollbarsUseOverlay();
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;

    Size viewPort = dm->GetViewPort().Size();

    if (viewPort.dx >= canvas.dx) {
        MakeFullScrollbar(si);
    } else {
        si.nPos = dm->GetViewPort().x;
        si.nMin = 0;
        si.nMax = canvas.dx - 1;
        si.nPage = viewPort.dx;
    }

    bool showHScroll = (viewPort.dx < canvas.dx) && !hideScrollbar;
    if (useOverlay) {
        SetCanvasScrollInfo(win->hwndCanvas, SB_HORZ, &si, FALSE);
        // SetScrollInfo's last arg is redraw, not visibility, and a non-empty
        // range re-shows the window scrollbar -- hide it explicitly so overlay
        // mode doesn't show both the window scrollbar and the overlay one
        ShowWinScrollBar(win->hwndCanvas, SB_HORZ, FALSE);
        if (!win->overlayScrollH) {
            win->overlayScrollH =
                OverlayScrollbarCreate(win->hwndCanvas, OverlayScrollbar::Type::Horz, ScrollbarsOverlayMode());
        }
        if (showHScroll) {
            OverlayScrollbarShow(win->overlayScrollH, true);
            OverlayScrollbarSetInfo(win->overlayScrollH, &si, TRUE);
        } else {
            OverlayScrollbarShow(win->overlayScrollH, false);
        }
    } else {
        // Set range/page before showing so first paint has a thumb (issue #5850)
        if (showHScroll) {
            si.fMask = SIF_ALL | SIF_DISABLENOSCROLL;
        }
        SetCanvasScrollInfo(win->hwndCanvas, SB_HORZ, &si, TRUE);
        ShowWinScrollBar(win->hwndCanvas, SB_HORZ, showHScroll);
        si.fMask = SIF_ALL;
    }

    bool isSinglePageMode = gSettings->scrollbarInSinglePage && (dm->GetDisplayMode() == DisplayMode::SinglePage);
    bool showVScroll = true;
    if (isSinglePageMode) {
        int pageCount = dm->PageCount();
        int currentPage = dm->CurrentPageNo();
        si.nPos = currentPage - 1; // 0-based position
        si.nMin = 0;
        si.nMax = pageCount - 1; // 0-based max
        si.nPage = 1;            // One page visible at a time
    } else {
        if (viewPort.dy >= canvas.dy) {
            MakeFullScrollbar(si);
        } else {
            si.nPos = dm->GetViewPort().y;
            si.nMin = 0;
            si.nMax = canvas.dy - 1;
            si.nPage = viewPort.dy;

            if (kZoomFitPage != dm->GetZoomVirtual()) {
                // keep the top/bottom 5% of the previous page visible after paging down/up
                si.nPage = (uint)(si.nPage * 0.95);
                si.nMax -= viewPort.dy - (int)si.nPage;
            }
        }
        showVScroll = (viewPort.dy < canvas.dy);
    }
    bool showScrollbar = !hideScrollbar;
    BOOL showWinScrollbar = showScrollbar && !useOverlay;

    if (useOverlay || hideScrollbar) {
        SetCanvasScrollInfo(win->hwndCanvas, SB_VERT, &si, FALSE);
        // hide the window scrollbar explicitly (see SB_HORZ note above)
        ShowWinScrollBar(win->hwndCanvas, SB_VERT, FALSE);
    } else {
        // SetScrollInfo first so the NC area is not a blank strip on first show
        // (ShowScrollBar alone can paint an empty white track — issue #5850).
        DWORD styleBefore = (DWORD)GetWindowLongW(win->hwndCanvas, GWL_STYLE);
        bool wantV = showWinScrollbar && showVScroll;
        // Without SIF_DISABLENOSCROLL, SetScrollInfo hides a bar whose range
        // does not need scrolling (1-page SinglePage + ScrollbarInSinglePage).
        // ShowScrollBar then shows it again, WM_SIZE loops (issue #5969).
        if (wantV) {
            si.fMask = SIF_ALL | SIF_DISABLENOSCROLL;
        }
        SetCanvasScrollInfo(win->hwndCanvas, SB_VERT, &si, TRUE);
        ShowWinScrollBar(win->hwndCanvas, SB_VERT, wantV);
        // Dark scrollbar theme is applied at canvas create / theme change —
        // not on every UpdateScrollbars. SetWindowTheme mid-update re-enters
        // uxtheme/comctl32 and can AV (crash 8c1831c15000001).
        // Only force a frame repaint when the bar newly appears; SetScrollInfo
        // already redraws the thumb on position changes. This is a no-op while
        // the frame is hidden (including the WM_SETREDRAW FALSE window inside
        // RelayoutFrame, which clears WS_VISIBLE) — RelayoutFrame repeats it
        // with RDW_FRAME once redrawing is back on (issue #5850).
        if (wantV) {
            DWORD styleAfter = (DWORD)GetWindowLongW(win->hwndCanvas, GWL_STYLE);
            bool newlyShown = !(styleBefore & WS_VSCROLL) && (styleAfter & WS_VSCROLL);
            if (newlyShown) {
                RedrawWindow(win->hwndCanvas, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
            }
        }
    }

    if (useOverlay) {
        if (!win->overlayScrollV) {
            win->overlayScrollV =
                OverlayScrollbarCreate(win->hwndCanvas, OverlayScrollbar::Type::Vert, ScrollbarsOverlayMode());
        }
        if (showVScroll && showScrollbar) {
            OverlayScrollbarShow(win->overlayScrollV, true);
            OverlayScrollbarSetInfo(win->overlayScrollV, &si, TRUE);
        } else {
            OverlayScrollbarShow(win->overlayScrollV, false);
        }
    }
}

// Light separator between page-info values: space + U+00B7 MIDDLE DOT + space.

// Show or refresh the page-info tip when the user wants it and a document is loaded.
// CloseDocumentInCurrentTab / About / Favorites remove the notification; this restores it.
void ShowPageInfoIfWanted(MainWindow* win) {
    if (win && GetPageInfoBarMode() != PageInfoBarMode::Notification) {
        PageInfoBarChanged(win);
        return;
    }
    if (!win || !win->pageInfoWanted || !win->IsDocLoaded() || !win->ctrl) {
        return;
    }
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (wnd) {
        UpdatePageInfoHelper(win, wnd, -1);
        return;
    }
    NotificationCreateArgs args;
    args.win = win;
    args.timeoutMs = 0;
    args.msg = StrL("");
    args.groupId = kNotifPageInfo;
    // the message carries page labels and image entry names from the document
    args.plainText = true;
    wnd = ShowNotification(args);
    UpdatePageInfoHelper(win, wnd, -1);
}

void ControllerCallbackHandler::ZoomChanged(DocController* ctrl, float /*zoomVirtual*/) {
    // discard change requests from documents
    // loaded asynchronously in a background tab
    if (win->ctrl != ctrl) {
        return;
    }
    UpdateToolbarZoomText(win);
    PageInfoBarUpdate(win);
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (!wnd) {
        return;
    }
    UpdatePageInfoHelper(win, wnd, win->currPageNo);
}

// The current page edit box is updated with the current page number
void ControllerCallbackHandler::PageNoChanged(DocController* ctrl, int pageNo) {
    // discard page number change requests from documents
    // loaded asynchronously in a background tab
    if (win->ctrl != ctrl) {
        return;
    }

    ReportIf(!win->ctrl || win->ctrl->PageCount() <= 0);
    if (!win->ctrl || win->ctrl->PageCount() == 0) {
        return;
    }

    // GoToPage often fires PageNoChanged for the same page (e.g. GoToNextPage
    // fully revealing the current page while the previous is still visible).
    // Toolbar enable/state and the page-total label only need a real page change;
    // refreshing them otherwise over-invalidates the toolbar (comics/scroll).
    bool pageChanged = pageNo != win->currPageNo;

    if (pageChanged && kInvalidPageNo != pageNo) {
        // HwndSetText is a no-op when the text is unchanged
        if (ShowChapterUi(win->ctrl)) {
            Location cur = win->ctrl->CurrentLocation();
            if (win->chapterEdit) {
                win->chapterEdit->SetText(fmt("%d", cur.chapter));
            }
            if (win->pageEdit) {
                win->pageEdit->SetText(fmt("%d", cur.page));
            }
        } else if (win->pageEdit) {
            TempStr label = win->ctrl->GetPageLabelTemp(pageNo);
            win->pageEdit->SetText(label);
        }
        ToolbarUpdateStateForWindow(win, false);
        if (win->ctrl->HasPageLabels() || ShowChapterUi(win->ctrl)) {
            // page-in-chapter total changes with every chapter
            UpdateToolbarPageText(win, win->ctrl->PageCount(), true);
        }
        UpdateTabPageText(win->CurrentTab());
        AnnotFilterPageChanged(win);
    }

    // Markdown multi-file: each .md is a "page". Keep tab path/title/tooltip and
    // ctrl path in sync so Show in folder / Copy path / Properties match the
    // file currently displayed (not only the one first opened).
    MarkdownModel* md = ctrl->AsMarkdown();
    if (md && kInvalidPageNo != pageNo && md->ValidPageNo(pageNo)) {
        WindowTab* tab = win->CurrentTab();
        Str pagePath = md->GetFilePath();
        if (tab && pagePath && !path::IsSame(tab->filePath, pagePath)) {
            tab->SetFilePath(pagePath);
            // Prefer filePath for titles so FullPathInTitle applies.
            tab->SetDisplayName({});
            TabsOnChangedDoc(win);
            SetFrameTitleForTab(tab, false);
            HwndSetText(win->hwndFrame, tab->frameTitle);
        }
    }

    PageInfoBarUpdate(win);
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (!pageChanged) {
        if (wnd) {
            UpdatePageInfoHelper(win, wnd, pageNo);
        }
        return;
    }

    UpdateTocSelection(win, pageNo);
    win->currPageNo = pageNo;

    if (!wnd) {
        return;
    }
    UpdatePageInfoHelper(win, wnd, pageNo);
}

// Debug check: ctrl->GetFilePath() should match path; logs and ReportIf on mismatch.
static NO_INLINE void VerifyController(DocController* ctrl, Str path) {
    if (!ctrl) {
        return;
    }
    Str ctrlFilePath = ctrl->GetFilePath();
    if (str::Eq(ctrlFilePath, path)) {
        return;
    }
    Str s1 = ctrlFilePath ? ctrlFilePath : StrL("<null>");
    Str s2 = path ? path : StrL("<null>");
    logf("VerifyController: ctrl->FilePath: '%s', filePath: '%s'\n", s1, s2);
    ReportIf(true);
}

static DocController* CreateControllerForMarkdown(Str path, MainWindow* win) {
    FileType kind = GuessFileType(path, true);
    if (!MarkdownModel::IsSupportedFileType(kind)) {
        return nullptr;
    }
    MarkdownModel* mdModel = MarkdownModel::Create(path, win->cbHandler);
    if (!mdModel) {
        return nullptr;
    }
    DocController* ctrl = nullptr;
    if (!mdModel->SetParentWindow(win, win->hwndCanvas)) {
        log(StrL("CreateControllerForMarkdown: WebView2 unavailable, falling back to MuPDF markdown view\n"));
        delete mdModel;
        return nullptr;
    }
    mdModel->RemoveParentWindow();
    ctrl = mdModel;
    ReportIf(!ctrl || !ctrl->AsMarkdown() || ctrl->AsFixed());
    VerifyController(ctrl, path);
    return ctrl;
}

static DocController* CreateControllerForChm(Str path, PasswordUI* pwdUI, MainWindow* win) {
    FileType kind = GuessFileType(path, true);

    bool isChm = ChmModel::IsSupportedFileType(kind);
    if (!isChm) {
        return nullptr;
    }
    ChmModel* chmModel = ChmModel::Create(path, win->cbHandler);
    if (!chmModel) {
        return nullptr;
    }
    // make sure that MSHTML can't be used as a potential exploit
    // vector through another browser and our plugin (which doesn't
    // advertise itself for Chm documents but could be tricked into
    // loading one nonetheless); note: this crash should never happen,
    // since gSettings->chmUI.useFixedPageUI is set in SetupPluginMode
    ReportIf(gPluginMode);
    // if the interactive backend (WebView2 / IE CLSID_WebBrowser) isn't
    // available, fall back on ChmEngine's fixed-page rendering
    DocController* ctrl = nullptr;
    if (!chmModel->SetParentWindow(win, win->hwndCanvas)) {
        log(
            StrL("CreateControllerForChm: interactive CHM backend unavailable, falling back to ChmEngine fixed-page "
                 "view\n"));
        delete chmModel;
        EngineBase* engine = CreateEngineFromFile(path, pwdUI, true);
        if (!engine) {
            log(StrL("CreateControllerForChm: ChmEngine fallback also failed, can't display CHM\n"));
            return nullptr;
        }
        ReportIf(engine->kind != kindEngineChm);
        ctrl = DisplayModel::Create(engine, win->cbHandler);
        if (!ctrl) {
            return nullptr;
        }
        ReportIf(!ctrl->AsFixed() || ctrl->AsChm());
    } else {
        // another ChmModel might still be active
        chmModel->RemoveParentWindow();
        ctrl = chmModel;
        ReportIf(!ctrl->AsChm() || ctrl->AsFixed());
    }
    ReportIf(!ctrl);
    VerifyController(ctrl, path);
    return ctrl;
}

// this allows us to target the right file when processing
// a sequence of DDE commands. Without this commands target
// the tab by path and if there's more than one with the same
// path, we pick the first one
// https://github.com/sumatrapdfreader/sumatrapdf/issues/3903
DocController* gMostRecentlyOpenedDoc = nullptr;

static void ForgetMostRecentlyOpenedDoc(DocController* ctrl) {
    if (gMostRecentlyOpenedDoc == ctrl) {
        gMostRecentlyOpenedDoc = nullptr;
    }
}

// the controller can be deleted on paths that don't know about this global
static void SetMostRecentlyOpenedDoc(DocController* ctrl) {
    gOnDocControllerDestroyed = MkFunc1Void(ForgetMostRecentlyOpenedDoc);
    gMostRecentlyOpenedDoc = ctrl;
}

DocController* CreateControllerForEngineOrFile(EngineBase* engine, Str path, PasswordUI* pwdUI, MainWindow* win) {
    auto timeStart = TimeGet();
    bool chmInFixedUI = gSettings->chmUI.useFixedPageUI;
    if (!engine) {
        FileType kind = GuessFileTypeFromName(path);
        if (ShouldUseBrowserView(kind)) {
            auto* mdCtrl = CreateControllerForMarkdown(path, win);
            if (mdCtrl) {
                SetMostRecentlyOpenedDoc(mdCtrl);
                return mdCtrl;
            }
        }
    }
    // TODO: sniff file content only once
    if (!engine) {
        engine = CreateEngineFromFile(path, pwdUI, chmInFixedUI);
    }
    if (!engine) {
        // as a last resort, try to open as chm file
        auto* ctrl = CreateControllerForChm(path, pwdUI, win);
        SetMostRecentlyOpenedDoc(ctrl);
        return ctrl;
    }
    int nPages = engine ? engine->pageCount : 0;
    auto dur = TimeSinceInMs(timeStart);
    logf("CreateControllerForEngineOrFile: '%s', %d pages, took %2.f ms\n", path, nPages, dur);
    DocController* ctrl = DisplayModel::Create(engine, win->cbHandler);
    if (!ctrl) {
        return nullptr;
    }
    ReportIf(!ctrl->AsFixed() || ctrl->AsChm());
    VerifyController(ctrl, path);
    SetMostRecentlyOpenedDoc(ctrl);
    return ctrl;
}

// Open in-memory bytes in a new tab. nameHint is the attachment file name
// (used to pick an engine and as the tab title). Returns false if we cannot
// open this type.
bool OpenDocumentFromMemory(MainWindow* win, Str data, Str nameHint) {
    if (!win || len(data) == 0) {
        return false;
    }
    EngineBase* engine = CreateEngineFromData(data, nameHint, nullptr);
    if (!engine) {
        return false;
    }
    DocController* ctrl = CreateControllerForEngineOrFile(engine, {}, nullptr, win);
    if (!ctrl) {
        return false;
    }
    TempStr display = path::GetBaseNameTemp(nameHint);
    if (len(display) == 0) {
        display = StrL("attachment");
    }
    // empty FilePath: this is not a file on disk (no watcher, no history)
    LoadArgs args(display, win);
    args.SetFilePath({});
    args.SetDisplayName(display);
    args.ctrl = ctrl;
    args.skipHistory = true;
    LoadDocumentFinish(&args);
    return true;
}

static void SetFrameTitleForTab(WindowTab* tab, bool needRefresh) {
    Str titlePath = tab->displayName ? Str(tab->displayName) : tab->filePath;
    // the Home tab has no file; name it like its tab (issue #6367)
    if (tab->IsAboutTab()) {
        titlePath = StrL("Home");
    }
    if (tab->IsHexTab()) {
        titlePath = tab->GetTabTitle();
    }
    TempStr embeddedFileName = ParseEmbeddedPdfName(titlePath).fileName;
    if (embeddedFileName) {
        titlePath = embeddedFileName;
    }
    if (!gSettings->fullPathInTitle) {
        titlePath = path::GetBaseNameTemp(titlePath);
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

    TempStr s;
    if (!IsUIRtl()) {
        s = fmt("%s %s- %s", titlePath, docTitle, Str(kSumatraWindowTitle));
    } else {
        // explicitly revert the title, so that filenames aren't garbled
        s = fmt("%s %s- %s", Str(kSumatraWindowTitle), docTitle, titlePath);
    }
    if (needRefresh && tab->ctrl) {
        // TODO: this isn't visible when tabs are used
        // base the prefix on the freshly-built title 's', not tab->frameTitle:
        // the latter may already carry the prefix from a previous refresh, so
        // reusing it stacks "[..] [..] [..] file.pdf" on repeated changes (#5690)
        s = fmt(Tr("[Changes detected; refreshing] %s").s, s);
    }
    str::ReplaceWithCopy(&tab->frameTitle, s);
}

static void UpdateUiForCurrentTab(MainWindow* win) {
    // hide the scrollbars before any other relayouting (for assertion in MainWindow::GetViewPortSize)
    if (!win->AsFixed()) {
        if (!ScrollbarsAreHidden() && !ScrollbarsUseOverlay()) {
            ShowScrollBar(win->hwndCanvas, SB_BOTH, FALSE);
        }
        OverlayScrollbarShow(win->overlayScrollV, false);
        OverlayScrollbarShow(win->overlayScrollH, false);
    }

    // menu for chm and ebook docs is different, so we have to re-create it
    RebuildMenuBarForWindow(win);
    // the toolbar isn't supported for ebook docs (yet)
    ShowOrHideToolbar(win);
    // TODO: unify?
    ToolbarUpdateStateForWindow(win, true);
    UpdateToolbarState(win);

    int pageCount = win->ctrl ? win->ctrl->PageCount() : 0;
    UpdateToolbarPageText(win, pageCount);
    UpdateToolbarFindText(win);

    // Keep / restore page-info tip after reload or tab switch (issue #4454)
    ShowPageInfoIfWanted(win);

    UpdateFindbox(win);

    if (win->CurrentTab()->IsAboutTab() || win->CurrentTab()->IsHexTab()) {
        SetFrameTitleForTab(win->CurrentTab(), false);
    }
    HwndSetText(win->hwndFrame, win->CurrentTab()->frameTitle);

    bool onlyNumbers = !win->ctrl || !win->ctrl->HasPageLabels();
    bool hasChapters = ShowChapterUi(win->ctrl);
    if (win->pageEdit) {
        EditSetNumbersOnly(win->pageEdit, onlyNumbers);
        // a tab without a document (home page, failed load) has no page to go
        // to: disable the page box and drop the previous tab's page number.
        // With a document, sync the number here: PageNoChanged skips the
        // update when win->currPageNo already matches (e.g. home tab cleared
        // the box, then back to the same document and page)
        bool hasDoc = win->ctrl != nullptr;
        win->pageEdit->SetIsEnabled(hasDoc);
        if (hasChapters) {
            win->pageEdit->SetText(fmt("%d", win->ctrl->CurrentLocation().page));
        } else if (hasDoc) {
            win->pageEdit->SetText(win->ctrl->GetPageLabelTemp(win->ctrl->CurrentPageNo()));
        } else {
            win->pageEdit->SetText({});
        }
    }
    if (win->chapterEdit) {
        win->chapterEdit->SetIsEnabled(hasChapters);
        if (hasChapters) {
            win->chapterEdit->SetText(fmt("%d", win->ctrl->CurrentLocation().chapter));
        } else {
            win->chapterEdit->SetText({});
        }
    }
}

static float EbookLayoutAspectForView(MainWindow* win, Str path, DisplayMode displayMode, float zoom);

static void ApplyPageAspectView(EngineBase* engine, DisplayMode* modeOut, float* zoomOut) {
    if (!engine || engine->PageCount() < 1) {
        return;
    }
    GetPageAspectView(engine->PageMediabox(1), modeOut, zoomOut);
}

// Document is represented as DocController. Replace current DocController (if any) with ctrl
// LoadDocument Relayouts before RelayoutFrame has given the canvas its final
// size (hidden frame, HDWP 0x0 WM_SIZE). Relayout then leaves pendingRelayout.
// Call after the canvas HWND has settled so fit zoom can be computed.
static void FinishPendingDocumentRelayout(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    if (dm->pendingRelayout) {
        win->canvasRc = {};
        win->UpdateCanvasSize();
    }
    if (dm->pendingRelayout) {
        return;
    }
    if (dm->hasPendingScroll) {
        dm->hasPendingScroll = false;
        dm->SetScrollState(dm->pendingScroll);
    }
    if (dm->pauseRendering) {
        dm->pauseRendering = false;
        dm->RenderVisibleParts();
        dm->RepaintDisplay();
    }
    if (dm->GetEngine()) {
        dm->GetEngine()->StartBackgroundChapterLayout();
    }
}

// in current tab.
// meaning of the internal values of LoadArgs:
// isNewWindow : if true then 'win' refers to a newly created window that needs
//   to be resized and placed
static void SetTabLoadError(WindowTab* tab, Str path);

static void MaybeShowTemporaryFileNotification(MainWindow* win, WindowTab* tab);

// ShowThumbnailsIfNoToc: a document without bookmarks opens with page
// thumbnails in the sidebar's top panel instead of no sidebar (#6407).
// Bookmarks still being generated from headings count as bookmarks
// the "Errors in document" notification is up (kNotifDocErrors is per file)
bool IsDocErrorsNotifShown(MainWindow* win) {
    return GetNotificationForGroup(win, kNotifDocErrors) != nullptr;
}

static bool OpensWithThumbnails(MainWindow* win, WindowTab* tab) {
    if (!gSettings->showThumbnailsIfNoToc || !tab || win->InPresentation()) {
        return false;
    }
    // a top panel the user switched to favorites or thumbnails keeps that
    if (tab->sidebarView != SidebarView::Bookmarks || !CanShowThumbnails(tab)) {
        return false;
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm || dm->PageCount() < 2 || EngineMupdfHeadingTocPending(dm->GetEngine())) {
        return false;
    }
    return !win->ctrl->HasToc();
}

// Color the tab as remembered for its document (FileState::tabCol).
static void ApplySavedTabColor(WindowTab* tab, FileState* fs) {
    if (!fs) {
        return;
    }
    ParsedColor* tabColParsed = GetPrefsColor(fs->tabCol);
    if (!tabColParsed->parsedOk) {
        return;
    }
    tab->tabColor = tabColParsed->col;
    // AddTabToWindow() copied tab->tabColor into the TabInfo before the
    // document loaded, when it was still unset, so push it again now -
    // the tab control paints from the TabInfo (issue #5884)
    SetTabInfoColor(tab);
}

// placeWindow : if true then the Window will be moved/sized according
//   to the 'state' information even if the window was already placed
//   before (isNewWindow=false)
static void ReplaceDocumentInCurrentTab(LoadArgs* args, DocController* ctrl, FileState* fs) {
    MainWindow* win = args->win;
    ReportIf(!win);
    if (!win) {
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        ReportIf(true);
        return;
    }
    if (ctrl) {
        // a previous failed load may have left a reason behind
        str::Free(tab->loadErrorReason);
        tab->loadErrorReason = {};
    } else {
        // no controller means the load failed (e.g. a reload of a file that has
        // since been deleted or overwritten); record why for the error screen
        SetTabLoadError(tab, args->FilePath());
    }

    // Never load settings from a preexisting state if the user doesn't wish to
    // (unless we're just refreshing the document, i.e. only if state && !state->useDefaultState)
    if (!fs && gSettings->rememberStatePerDocument) {
        Str fn = args->FilePath();
        fs = FileHistoryFindByPath(fn);
        if (fs) {
            if (fs->windowPos.IsEmpty()) {
                fs->windowPos = gSettings->windowPos;
            }
            EnsureFrameVisibility(fs->windowPos);
        }
    }
    if (fs && fs->useDefaultState) {
        fs = nullptr;
    }

    DisplayMode displayMode = gSettings->defaultDisplayModeEnum;
    float zoomVirtual = gSettings->defaultZoomFloat;
    ScrollState ss(1, -1, -1);
    int rotation = 0;
    Str path = args->FilePath();
    DisplayModel* dmForToc = ctrl ? ctrl->AsFixed() : nullptr;
    bool showToc = showTocByDefault(path, dmForToc ? dmForToc->GetEngine() : nullptr);
    bool showAsFullScreen = WIN_STATE_FULLSCREEN == gSettings->windowState;
    int showType = SW_NORMAL;
    if (gSettings->windowState == WIN_STATE_MAXIMIZED) {
        showType = SW_MAXIMIZE;
    }

    tab->sidebarView = SidebarView::Bookmarks;
    if (fs) {
        // resolved to a real Location once win->ctrl exists, below
        ss.page = ParseStoredPagePos(fs->pageNo).pageNo;
        displayMode = DisplayModeFromString(fs->displayMode, DisplayMode::Automatic);
        showAsFullScreen = WIN_STATE_FULLSCREEN == fs->windowState;
        // fullscreen enters from the normal window (see ShowMainWindow)
        if (fs->windowState == WIN_STATE_NORMAL || showAsFullScreen) {
            showType = SW_NORMAL;
        } else if (fs->windowState == WIN_STATE_MAXIMIZED) {
            showType = SW_MAXIMIZE;
        } else if (fs->windowState == WIN_STATE_MINIMIZED) {
            showType = SW_MINIMIZE;
        }
        showToc = fs->showToc || gSettings->alwaysShowSidebar;
        tab->sidebarView = SidebarViewFromStr(fs->sidebarView, SidebarView::Bookmarks);
        if (win->ctrl && win->InPresentation()) {
            showToc = tab->showTocPresentation;
        }
        ParsedColor* bgParsed = GetPrefsColor(fs->bgCol);
        if (bgParsed->parsedOk) {
            tab->bgColor = bgParsed->col;
            tab->bgColorCheckered = (bgParsed->col == kColorUnset);
        }
        ApplySavedTabColor(tab, fs);
    }
    if (gCli && !gCli->windowPos.IsEmpty()) {
        // -window-pos asked for a rectangle, which a maximized, minimized or
        // fullscreen window would ignore
        showAsFullScreen = false;
        showType = SW_NORMAL;
    }

    AbortFinding(args->win, true);

    DocController* prevCtrl = win->ctrl;
    delete tab->ocrBatchReport;
    tab->ocrBatchReport = nullptr;
    VecReset(tab->autoOcrAttempted);
    tab->ctrl = ctrl;
    win->ctrl = tab->ctrl;
    PdfScriptEventsDocShown(win);
    // a Discard answered for the previous document doesn't cover this one
    tab->askedToSaveAnnotations = false;
    // the new document paints its theme background until its first page renders
    tab->everPaintedPage = false;

    // Reload/replace swaps the document; clear any tip for the previous page.
    win->DeleteToolTip();

    // Drop find-match coords / match-count cache for the previous engine (reload
    // or replace). Find UI text is kept; count restarts against the new engine
    // if find is still open. Must run after win->ctrl points at the new document.
    InvalidateFindForDocumentChange(win);

    EngineBase* engine = tab->GetEngine();
    if (engine) {
        engine->hideAnnotations = tab->hideAnnotations;
        float imageZoom = gSettings->imageUI.defaultZoomFloat;
        if (engine->kind == kindEngineImage && imageZoom != 0) {
            zoomVirtual = imageZoom;
        }
        // first open: EbookUI / ComicBookUI DefaultDisplayMode override the
        // global default when set (issue #2588). Remembered FileState wins.
        if (!fs) {
            displayMode = DisplayModeForNewDocument(path, engine);
            zoomVirtual = ZoomForNewDocument(path, engine, zoomVirtual);
            if (ShouldUsePageAspect(path)) {
                ApplyPageAspectView(engine, &displayMode, &zoomVirtual);
            }
        }
        // First open without per-file remembered state: honor PDF Catalog
        // /OpenAction when it is a safe internal GoTo (issue #1631). Does not
        // override history, -page / -named-dest (applied later), or reloads.
        if (!fs && ss.page == 1) {
            int openPage = engine->GetOpenActionPageNo();
            if (openPage >= 1) {
                ss.page = openPage;
            }
        }
    }

    // ToC items might hold a reference to an Engine, so make sure to
    // delete them before destroying the whole DisplayModel
    // (same for linkOnLastButtonDown)
    ClearTocBox(win);
    ClearSidebarThumbnails(win);
    ClearMouseState(win);

    if (win->ctrl) {
        DisplayModel* dm = win->AsFixed();
        if (dm) {
            int dpi = gSettings->customScreenDPI;
            // <= 0 means "not set" (users have been seen setting it to -1)
            if (dpi <= 0) {
                dpi = DpiGetForHwnd(win->hwndFrame);
            }
            // WindowMargin / PageSpacing follow the window's dpi, not the
            // (physical-size) CustomScreenDPI used for zoom
            dm->SetUiDpi(win->frameDpi > 0 ? win->frameDpi : DpiGetForHwnd(win->hwndFrame));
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
                dm->SetFacingStepOne(fs->facingStepOne);
                dm->SetMirror(fs->mirror);
                dm->SetPageAdjust(fs->brightness, fs->contrast);
                EngineMupdfSetLayerStates(dm->GetEngine(), fs->layerStates);
            }
            // migrate in place only. SaveSettings() here would rebuild
            // gInitialSessionData and free the TabState a lazily restored
            // tab still borrows (read later by SetTabState in
            // LoadDocumentFinish). The next regular save persists this.
            FileState* favFs = fs ? fs : FileHistoryFindByPath(win->ctrl->GetFilePath());
            if (favFs && MigrateFileStatePagePos(win->ctrl, favFs)) {
                UpdateFavoritesTreeForAllWindows();
            }
            if (fs) {
                StoredPagePos pos = ParseStoredPagePos(fs->pageNo);
                ss.page = PageNoFromStoredPagePos(win->ctrl, fs->pageNo);
                if (pos.bookmark) {
                    ss.loc = win->ctrl->LocationFromPageNo(ss.page);
                }
            }
            // one chapter before the first paint: the one the file was closed
            // on, or chapter 1. the rest are counted after the view is up
            EngineBase* chapterEngine = dm->GetEngine();
            if (chapterEngine && chapterEngine->HasChapters()) {
                int chapter = 1;
                if (fs) {
                    Location hint = BookmarkLocationHint(ParseStoredPagePos(fs->pageNo).bookmark);
                    if (hint.IsValid()) {
                        chapter = hint.chapter;
                    }
                }
                if (chapter > chapterEngine->ChapterCount()) {
                    chapter = 1;
                }
                if (!chapterEngine->IsChapterLaidOut(chapter)) {
                    chapterEngine->ChapterPageCount(chapter);
                }
            }
            dm->SetInitialViewSettings(displayMode, ss.page, win->GetViewPortSize(), dpi);
            // SetInitialViewSettings() has just taken the direction from the
            // engine. A document that states its own (PDF ViewerPreferences
            // /Direction, or an EPUB with page-progression-direction) keeps
            // it: a remembered `false` is indistinguishable from "never
            // chosen", so it must not overrule the document. Only a
            // remembered `true` is restored on top. Anything that says
            // nothing falls back to the manga-mode default.
            bool declared = dm->GetEngine()->preferredLayout.r2lDeclared;
            if (fs && (fs->displayR2L || !declared)) {
                dm->SetDisplayR2L(fs->displayR2L);
            } else if (!fs && !declared) {
                dm->SetDisplayR2L(gSettings->comicBookUI.cbxMangaMode);
            }
            if (prevCtrl && prevCtrl->AsFixed() && str::Eq(win->ctrl->GetFilePath(), prevCtrl->GetFilePath())) {
                gRenderCache->KeepForDisplayModel(prevCtrl->AsFixed(), dm);
                dm->CopyNavHistory(*prevCtrl->AsFixed());
            }
            // tell UI Automation about content change
            if (win->uiaProvider) {
                win->uiaProvider->OnDocumentUnload();
                win->uiaProvider->OnDocumentLoad(dm);
            }
        } else if (IsBrowserDocController(win->ctrl)) {
            win->AsBrowser()->SetParentWindow(win, win->hwndCanvas);
            FillCanvasThemeBackground(win->hwndCanvas);
            win->ctrl->SetDisplayMode(displayMode);
            // Markdown treats each .md in the directory as a "page". When the
            // user opens a specific file (File/Open, drag&drop, home thumbnail),
            // always start on that file — FileState page/scroll would jump to
            // whichever .md was last viewed in the folder. CHM still restores.
            if (win->AsMarkdown()) {
                int page = win->ctrl->CurrentPageNo();
                if (page < 1 || page > win->ctrl->PageCount()) {
                    page = 1;
                }
                ss.page = page;
                // same file (reload, session restore): keep its scroll position
                bool hasScroll = fs && (fs->scrollPos.x > 0 || fs->scrollPos.y > 0);
                if (hasScroll && path::IsSame(fs->filePath, win->ctrl->GetFilePath())) {
                    RectF r(fs->scrollPos.x, fs->scrollPos.y, 0, 0);
                    win->AsMarkdown()->ScrollTo(page, r, kInvalidZoom);
                } else {
                    win->ctrl->GoToPage(page, false);
                }
            } else {
                ss.page = limitValue(ss.page, 1, win->ctrl->PageCount());
                if (fs) {
                    RectF r(fs->scrollPos.x, fs->scrollPos.y, 0, 0);
                    win->AsChm()->ScrollTo(ss.page, r, kInvalidZoom);
                } else {
                    win->ctrl->GoToPage(ss.page, false);
                }
            }
        } else {
            ReportIf(true);
        }
    } else {
        fs = nullptr;
    }

    if (fs) {
        ReportIf(!win->IsDocLoaded());
        zoomVirtual = ZoomFromString(fs->zoom, kZoomFitPage);
        if (win->ctrl->ValidPageNo(ss.page)) {
            if (kZoomFitContent != zoomVirtual && kZoomFitVisible != zoomVirtual) {
                ss.x = fs->scrollPos.x;
                ss.y = fs->scrollPos.y;
            }
            // else let win->AsFixed()->Relayout() scroll to fit the page (again)
        } else if (win->ctrl->PageCount() > 0) {
            ss.page = limitValue(ss.page, 1, win->ctrl->PageCount());
        }
        // else let win->ctrl->GoToPage(ss.page, false) verify the page number
        rotation = fs->rotation;
        tab->tocState = *fs->tocState;
    }

    // DisplayModel needs a valid zoomVirtual before any relayout caused by
    // showing/hiding UI elements. Relayout before tearing down prevCtrl so a
    // WM_PAINT pumped during the teardown never calls SetViewPortSize with an
    // invalid zoom. If the canvas is still tiny, Relayout sets pendingRelayout
    // and we finish after RelayoutFrame / UpdateCanvasSize.
    // Pause rendering until the remembered page is restored so Relayout,
    // ShowWindow, and sidebar setup don't request page 1 first (issue #4973).
    DisplayModel* dm = win->AsFixed();
    if (dm) {
        dm->pauseRendering = true;
        dm->Relayout(zoomVirtual, rotation);
    } else if (win && win->ctrl && win->IsDocLoaded()) {
        win->ctrl->SetZoomVirtual(zoomVirtual, nullptr);
    }

    // A folder-navigation load replaces the document without closing the tab
    // first. Stop watching the old path before LoadDocumentFinish subscribes
    // the tab to the new one.
    if (prevCtrl && ctrl && !path::IsSame(prevCtrl->GetFilePath(), ctrl->GetFilePath())) {
        FileWatcherUnsubscribe(tab->watcher);
        tab->watcher = nullptr;
    }
    delete prevCtrl;

    SetFrameTitleForTab(tab, false);
    UpdateUiForCurrentTab(win);

    if (CanAccessDisk() && tab->GetEngineType() == kindEngineMupdf) {
        ReportIf(!win->AsFixed() || win->AsFixed()->pdfSync);
        path = args->FilePath();
        // note: we used to set gSettings->enableTeXEnhancements to true on
        // success to expose SyncTeX in the UI but that made an explicit
        // EnableTeXEnhancements = false impossible as it was persisted on exit;
        // the setting is now only changed by the user or -inverse-search et al.
        // (issue #1289)
        Synchronizer::Create(path, win->AsFixed()->GetEngine(), &win->AsFixed()->pdfSync);
    }

    bool shouldPlace = args->isNewWindow || args->placeWindow && fs;
    if (args->noPlaceWindow) {
        shouldPlace = false;
    }
    bool firstShow = shouldPlace && args->showWin && !HwndIsVisible(win->hwndFrame);
    if (shouldPlace) {
        bool fixedWindowPos = gCli && !gCli->windowPos.IsEmpty();
        if (!fixedWindowPos && args->isNewWindow && fs && !fs->windowPos.IsEmpty() && showType == SW_NORMAL) {
            // Make sure it fits the monitor and its title bar is on screen
            Rect rect = fs->windowPos;
            EnsureFrameVisibility(rect);
            // This shouldn't happen until !win.IsAboutWindow(), so that we don't
            // accidentally update gGlobalState with this window's dimensions
            HwndMoveWindow(win->hwndFrame, &rect);
        }
        if (args->showWin) {
            ShowWindow(win->hwndFrame, showType);
        }

        // Fire deferred SWP_FRAMECHANGED for custom caption so the
        // non-client area is recalculated and the client rect is correct.
        // ShowMainWindow normally does this, but this code path bypasses it.
        if (args->showWin && args->isNewWindow && win->tabsInTitlebar) {
            uint swpFlags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE;
            SetWindowPos(win->hwndFrame, nullptr, 0, 0, 0, 0, swpFlags);
        }

        if (win) {
            UpdateWindow(win->hwndFrame);
        }
        if (args->isNewWindow && win) {
            HwndEnsureOnScreen(win->hwndFrame);
        }
    }

    // if the window isn't shown and win.canvasRc is still empty, zoom
    // has not been determined yet
    // cf. https://code.google.com/archive/p/sumatrapdf/issues/2541
    // ReportIf(win->IsDocLoaded() && args->showWin && win->canvasRc.IsEmpty() && !win->AsChm());

    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (OpensWithThumbnails(win, tab)) {
        tab->sidebarView = SidebarView::Thumbnails;
        showToc = true;
    }
    SetTocVisibility(win, showToc);
    MaybeShowTemporaryFileNotification(win, tab);
    CheckTabSignatures(tab);
    if (dm) {
        if (dm->pendingRelayout) {
            // canvas not yet sized; RelayoutFrame / ShowWindow WM_SIZE will
            // settle it. Keep pauseRendering until then so we don't paint page 1.
            if (args->showWin || ss.page != 1) {
                dm->pendingScroll = ss;
                dm->hasPendingScroll = true;
            }
            PostForWindow(win, FinishPendingDocumentRelayout, "FinishPendingDocumentRelayout");
        } else {
            dm->pauseRendering = false;
            // restore scroll state after the canvas size has been restored
            if (args->showWin || ss.page != 1) {
                dm->SetScrollState(ss);
            }
            // after the remembered page is on screen. the pending-relayout
            // path starts the same count from FinishPendingDocumentRelayout
            if (dm->GetEngine()) {
                dm->GetEngine()->StartBackgroundChapterLayout();
            }
        }
    }

    tab->canvasRc = win->canvasRc;
    TabsOnChangedDoc(win);

    if (!win->IsDocLoaded()) {
        win->RedrawAll(true);
        return;
    }

    // Use `tab` (the document just loaded into this tab), not win->CurrentTab():
    // multi-file open/session restore can finish loads out of order so another
    // tab may already be selected by the time we get here.
    TempStr unsupported = win->ctrl->GetPropertyTemp(DocProp::UnsupportedFeatures);
    if (unsupported) {
        Str s = Tr("%s not supported");
        TempStr msg = fmt(s.s, unsupported);
        NotificationCreateArgs nargs;
        nargs.win = win;
        nargs.warning = true;
        nargs.timeoutMs = 16 * 1000; // auto-dismiss after 16 seconds
        nargs.groupId = kNotifPersistentWarning;
        nargs.msg = msg;
        nargs.plainText = true; // `unsupported` is a document property
        nargs.tab = tab;        // only show while this tab is active
        nargs.corner = NotifCorner::BottomRight;
        nargs.xMargin = 2;
        nargs.yMargin = 2;
        ShowNotification(nargs);
    }

    // if the document had parsing errors (the same condition that adds "Show
    // Errors" to the context menu), surface it with a notification whose
    // "Errors" link opens the Show Errors dialog (matching the unsupported-
    // features notification: bottom-right, small margins, 16s timeout)
    // ShowDocumentErrors = false keeps quiet; Show Errors is still in the menu (#6558)
    DisplayModel* dmErr = win->AsFixed();
    EngineBase* engineErr = dmErr ? dmErr->GetEngine() : nullptr;
    if (engineErr && engineErr->HasErrors() && gSettings->showDocumentErrors) {
        TempStr msg = fmt("[%s](CmdShowErrors) %s", Tr("Errors"), Tr("in document"));
        NotificationCreateArgs nargs;
        nargs.win = win;
        nargs.warning = true;
        nargs.timeoutMs = 16 * 1000; // auto-dismiss after 16 seconds
        nargs.groupId = kNotifDocErrors;
        nargs.msg = msg;
        // Bind to the tab that just loaded (not whatever is current after a
        // later multi-file finish steals the UI).
        nargs.tab = tab;
        nargs.corner = NotifCorner::BottomRight;
        nargs.xMargin = 2;
        nargs.yMargin = 2;
        ShowNotification(nargs);
    }

    // EBookUI.FontName names a font we can't load, so the ebook silently
    // rendered in the default font. Say so, otherwise the setting looks like
    // it does nothing (issue #4600)
    Str missingFont = EngineEbookFontUnavailable(engineErr);
    if (missingFont) {
        Str s = Tr("Font \"%s\" not found, using the default font");
        TempStr msg = fmt(s.s, missingFont);
        NotificationCreateArgs nargs;
        nargs.win = win;
        nargs.warning = true;
        nargs.timeoutMs = 16 * 1000; // auto-dismiss after 16 seconds
        nargs.groupId = kNotifPersistentWarning;
        nargs.msg = msg;
        nargs.plainText = true; // the font name comes from the settings file
        nargs.tab = tab;
        nargs.corner = NotifCorner::BottomRight;
        nargs.xMargin = 2;
        nargs.yMargin = 2;
        ShowNotification(nargs);
    }

    // Multi-file open / session restore: each finished load can leave tab-tied
    // notifs from earlier loads visible on the canvas. Re-sync visibility to
    // the active tab so "Show Errors" is not shown on the wrong document.
    ShowNotificationsForActiveTab(win->hwndCanvas, win->CurrentTab());

    // This should only happen after everything else is ready
    if ((args->isNewWindow || args->placeWindow) && args->showWin && showAsFullScreen) {
        EnterFullScreen(win);
    } else if (firstShow) {
        // nothing of the window has painted yet: frame, toolbar, tabs and canvas
        win->RedrawAllIncludingNonClient();
    } else {
        win->RedrawAll(false);
    }
    if (!args->isNewWindow && win->InPresentation() && win->ctrl) {
        win->ctrl->SetInPresentation(true);
    } else if (!args->isNewWindow && win->IsFullScreen() && win->AsFixed()) {
        // the new document starts from the saved, non-fullscreen layout
        win->AsFixed()->ApplyFullscreenDisplayMode(true);
    }
    StartPendingSearch(win);
}

static void StartReloadDocumentAsync(MainWindow* win, WindowTab* tab, bool canAskForPassword);

// Capture the current view state and swap in the freshly loaded controller
// (null ctrl = load failed). Runs on the UI thread while the old document is
// still in place, so nothing flickers and the view state is up to date.
static void FinishReloadDocument(MainWindow* win, WindowTab* tab, DocController* ctrl, bool autoRefresh) {
    auto timeStart = TimeGet();
    Str path = tab->filePath;

    // Save display state before destroying the old controller
    FileState* fs = NewFileState(path);
    tab->ctrl->GetDisplayState(fs);
    UpdateDisplayStateWindowRect(win, fs);
    UpdateSidebarDisplayState(tab, fs);

    // We don't allow PDF-repair if it is an autorefresh because
    // a refresh event can occur before the file is finished being written,
    // in which case the repair could fail. Instead, if the file is broken,
    // we postpone the reload until the next autorefresh event
    if (!ctrl && autoRefresh) {
        SetFrameTitleForTab(tab, true);
        HwndSetText(win->hwndFrame, tab->frameTitle);
        DeleteFileState(fs);
        return;
    }
    // Set the windows state based on the actual window's placement
    int wstate = WIN_STATE_NORMAL;
    if (win->IsFullScreen()) {
        wstate = WIN_STATE_FULLSCREEN;
    } else {
        if (IsZoomed(win->hwndFrame)) {
            wstate = WIN_STATE_MAXIMIZED;
        } else if (IsIconic(win->hwndFrame)) {
            wstate = WIN_STATE_MINIMIZED;
        }
    }
    fs->windowState = wstate;
    fs->useDefaultState = false;

    LoadArgs args(tab->filePath, win);
    args.showWin = true;
    args.placeWindow = false;
    // the old engine is deleted below. A background reload leaves the document
    // usable while it loads, so a form-field edit can have started since
    // ReloadDocumentImpl committed the previous one
    CommitFormFieldEdit(false);
    // Canvas and compact toolbar keep non-owning Annotation* from the engine.
    // Clear those pointers before a replacement controller is opened (or a
    // manual reload is about to replace the document with an error page).
    CloseAnnotationUiForTab(tab);
    tab->selectedAnnotation = nullptr;
    EndPdfEditOperation(win);
    win->annotationBeingDragged = nullptr;
    win->annotationBeingResized = false;
    win->annotationUnderCursor = nullptr;
    ReplaceDocumentInCurrentTab(&args, ctrl, fs);

    RefreshEditAnnotationsAfterEngineChange(tab);
    CommandPaletteOnDocumentReloaded(win);

    if (!ctrl) {
        DeleteFileState(fs);
        return;
    }

    tab->reloadOnFocus = false;

    if (gSettings->showStartPage) {
        // refresh the thumbnail for this file
        FileState* state = FileHistoryFindByPath(fs->filePath);
        if (state) {
            CreateThumbnailForFile(win, state);
        }
    }

    if (tab->AsFixed()) {
        // save a newly remembered password into file history so that
        // we don't ask again at the next refresh
        Str decryptionKey = tab->AsFixed()->GetEngine()->decryptionKey;
        if (decryptionKey) {
            FileState* fs2 = FileHistoryFindByPath(fs->filePath);
            if (fs2 && !str::Eq(fs2->decryptionKey, decryptionKey)) {
                str::ReplaceWithCopy(&fs2->decryptionKey, decryptionKey);
            }
        }
    }

    logf("FinishReloadDocument: %s swapped in %.1f ms\n", path, TimeSinceInMs(timeStart));
    DeleteFileState(fs);
}

// inBackground: create the engine on a background thread (see AutoReloadDocument)
static void ReloadDocumentImpl(MainWindow* win, bool autoRefresh, bool canAskForPassword, bool inBackground) {
    WindowTab* tab = win->CurrentTab();

    if (!tab) {
        return;
    }
    // TODO: maybe should ensure it never is called for IsAboutTab() ?
    // This only happens if gLazyLoading is true
    if (tab->IsNonDocumentTab()) {
        return;
    }

    // tear down any in-place form-field edit before the engine is deleted below,
    // so the overlay's widget pointer can't dangle into freed memory
    CommitFormFieldEdit(false);

    // Do not clear ignoreNextAutoReload here: SaveAnnotationsToExistingFile sets it
    // so the file-watcher auto-reload from that write is skipped. Clearing it on every
    // ReloadDocument caused a second full open right after the intentional post-save
    // reload (race with render/RefHover on a just-rewritten PDF).

    if (!tab->IsDocLoaded()) {
        if (!autoRefresh) {
            if (len(tab->filePath) == 0) {
                logf("ReloadDocument: tab->filePath is empty, can't reload\n");
                return;
            }
            LoadArgs args(tab->filePath, win);
            args.forceReuse = true;
            args.noSavePrefs = true;
            args.tabState = tab->tabState;
            LoadDocument(&args);
        }
        return;
    }

    // A reload nobody asked for must not pop a password dialog. If the file was
    // replaced by a different, encrypted document - Outlook rewriting an
    // attachment's temp path is the reported case - every window watching that
    // path would put a modal dialog on screen out of nowhere (#3493). With a
    // null hwnd, HwndPasswordUI still tries the remembered decryption key and
    // DefaultPasswords, then gives up quietly: the tab keeps the document it
    // has, and the user is asked if they reload it themselves.
    HwndPasswordUI pwdUI(canAskForPassword ? win->hwndFrame : nullptr);
    Str path = tab->filePath;
    if (len(path) == 0) {
        logf("ReloadDocument: tab->filePath is empty, auto refresh: %d\n", (int)autoRefresh);
        return;
    }
    logf("ReloadDocument: %s, auto refresh: %d\n", path, (int)autoRefresh);

    // Reading the file can hang on a cloud placeholder being hydrated or a
    // network drive; an auto-reload the user didn't ask for must not freeze
    // the UI, so create the engine on a background thread and swap when done.
    // CHM and browser-view documents can only load on the UI thread.
    FileType kind = GuessFileTypeFromName(path);
    bool uiThreadOnly =
        ShouldUseBrowserView(kind) || (!gSettings->chmUI.useFixedPageUI && ChmModel::IsSupportedFileType(kind));
    if (inBackground && !uiThreadOnly) {
        if (!tab->autoReloadInFlight) {
            StartReloadDocumentAsync(win, tab, canAskForPassword);
        }
        return;
    }

    auto timeStart = TimeGet();
    float aspect = EbookLayoutAspectForView(win, path, tab->ctrl->GetDisplayMode(), tab->ctrl->GetZoomVirtual());
    float previousAspect = EngineMupdfSetEbookLayoutAspect(aspect);
    defer {
        EngineMupdfSetEbookLayoutAspect(previousAspect);
    };
    // reopening reads the file again: slow on a network / cloud drive
    DocController* ctrl = CreateControllerForEngineOrFile(nullptr, path, &pwdUI, win);
    logf("ReloadDocument: %s reloaded in %.1f ms\n", path, TimeSinceInMs(timeStart));
    FinishReloadDocument(win, tab, ctrl, autoRefresh);
}

// Synchronous: callers like DDE [Open(..., forceRefresh)] followed by
// [ForwardSearch] or the post-save reload act on the new document right after.
void ReloadDocument(MainWindow* win, bool autoRefresh, bool canAskForPassword) {
    ReloadDocumentImpl(win, autoRefresh, canAskForPassword, false);
}

// A reload of a file that changed on disk (file watcher timer, tab focus):
// nothing acts on the document right after, so the old one stays visible and
// usable while the new one loads in the background.
void AutoReloadDocument(MainWindow* win, bool canAskForPassword) {
    ReloadDocumentImpl(win, true, canAskForPassword, true);
}

constexpr int kSplitterDy = 4;

// show / collapse a node of the frame's content row; a collapsed one takes no
// space and, for the virtual controls, isn't painted or hit-tested either
static void SetVis(ILayout* l, bool visible) {
    l->SetVisibility(visible ? Visibility::Visible : Visibility::Collapse);
}

// A splitter is a virtual control in the frame's tree: the frame paints it and
// hands it the mouse. `isLive` false means the panes only move on release
static VirtSplitter* NewFrameSplitter(SplitterType type, bool isLive) {
    auto* s = new VirtSplitter();
    s->type = type;
    s->isLive = isLive;
    s->SetIsVisible(false); // shown by the relayout when the pane is up
    return s;
}

// (re)tells the frame's root which splitters exist; they are created as their
// panes are (the AI chat one last)
void FrameSyncSplitters(MainWindow* win) {
    if (!win->frameRoot) {
        win->frameRoot = new VirtRoot(win->hwndFrame);
        win->frameRoot->SetBounds(HwndClientRect(win->hwndFrame));
    }
    Vec<VirtCtrl*> tops;
    if (win->captionLayout) {
        CollectVirtCtrls(win->captionLayout, tops);
    }
    VirtSplitter* all[] = {win->sidebarSplitter, win->sidebarPanelsSplitter, win->sidebarMiddleSplitter,
                           win->aiChatSplitter};
    for (VirtSplitter* s : all) {
        if (s) {
            VecAppend(tops, s);
        }
    }
    win->frameRoot->SetTops(tops);
}

//--- tabs-in-titlebar caption

static Kind kindCaptionBtn = "captionBtn";

struct VirtCaptionButton : VirtCtrl {
    MainWindow* win = nullptr;
    int id = 0;
    Size idealSize;

    VirtCaptionButton(MainWindow* w, int idIn);
    Size GetIdealSize() override;
    void SetBounds(Rect) override;
};

VirtCaptionButton::VirtCaptionButton(MainWindow* w, int idIn) {
    win = w;
    id = idIn;
    kind = kindCaptionBtn;
    flags |= vwfNoHitTest;
}

Size VirtCaptionButton::GetIdealSize() {
    return idealSize;
}

void VirtCaptionButton::SetBounds(Rect r) {
    VirtCtrl::SetBounds(r);
    if (!win) {
        return;
    }
    win->captionBtn[id].rect = r;
    win->captionBtn[id].id = id;
    win->captionBtn[id].visible = GetVisibility() == Visibility::Visible;
}

constexpr int kTabsButtonGapX = 32;

static void CreateCaptionLayout(MainWindow* win) {
    for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
        win->capBtn[i] = new VirtCaptionButton(win, i);
        win->captionBtn[i].id = i;
    }
    win->capMenuSlot = new HwndSlot();
    win->capMenuSlot->mapRtlX = true;
    win->capTabsRow1 = new HwndSlot();
    win->capTabsRow1->mapRtlX = true;
    win->capTabsRow2 = new HwndSlot();
    win->capTabsRow2->mapRtlX = true;
    win->capGap = new Spacer(0, 0);
    win->capDrag1 = new Spacer(0, 0);
    win->capRow2Lead = new Spacer(0, 0);
    win->capRow2Trail = new Spacer(0, 0);

    // single row: sys | menu | tabs | gap | min | max/restore | close
    // two row:     sys | menu hwnd | drag | min | max/restore | close
    win->captionRow1 = new HBox();
    win->captionRow1->alignCross = CrossAxisAlign::CrossEnd;
    win->captionRow1->AddChild(win->capBtn[CB_SYSTEM_MENU]);
    win->captionRow1->AddChild(win->capBtn[CB_MENU]);
    win->captionRow1->AddChild(win->capMenuSlot);
    win->captionRow1->AddChild(win->capTabsRow1, 1);
    win->captionRow1->AddChild(win->capDrag1, 1);
    win->captionRow1->AddChild(win->capGap);
    win->captionRow1->AddChild(win->capBtn[CB_MINIMIZE]);
    win->captionRow1->AddChild(win->capBtn[CB_MAXIMIZE]);
    win->captionRow1->AddChild(win->capBtn[CB_RESTORE]);
    win->captionRow1->AddChild(win->capBtn[CB_CLOSE]);

    // two-row tabs sit under the menu, stopping short of the window buttons
    win->captionRow2 = new HBox();
    win->captionRow2->alignCross = CrossAxisAlign::Stretch;
    win->captionRow2->AddChild(win->capRow2Lead);
    win->captionRow2->AddChild(win->capTabsRow2, 1);
    win->captionRow2->AddChild(win->capRow2Trail);

    win->captionLayout = new VBox();
    win->captionLayout->alignCross = CrossAxisAlign::Stretch;
    win->captionLayout->AddChild(win->captionRow1);
    win->captionLayout->AddChild(win->captionRow2);
}

// The frame's chrome + content: a VBox of caption / tabs / menu / toolbar
// over the content row [ToC / Favorites column] | splitter | (canvas stacked
// with the full-window Favorites tab) | splitter | AI chat. Each HWND is an
// HwndSlot; RelayoutFrame sets winPos so SetBounds batches the moves.
// The AI chat parts stay in the row even while that panel doesn't exist —
// they are simply collapsed.
static void CreateFrameLayout(MainWindow* win) {
    win->sidebarTopSlot = new HwndSlot();
    win->sidebarMiddleSlot = new HwndSlot();
    win->sidebarBottomSlot = new HwndSlot();
    win->favoritesTabSlot = new HwndSlot();
    win->canvasSlot = new HwndSlot();
    win->aiChatSlot = new HwndSlot();
    win->tabsSlot = new HwndSlot();
    win->tabsSlot->mapRtlX = true;
    win->menuSlot = new HwndSlot();
    win->menuSlot->mapRtlX = true;
    win->toolbarTopSlot = new HwndSlot();
    win->sigBarSlot = new HwndSlot();
    win->toolbarBottomSlot = new HwndSlot();
    win->pageInfoBarSlot = new HwndSlot();
    CreateCaptionLayout(win);

    // the webview is expensive to resize, so this one only moves the panes
    // when the drag ends
    win->aiChatSplitter = NewFrameSplitter(SplitterType::Vert, false);
    win->aiChatSplitter->thickness = kSplitterDx;

    auto* sidebar = new VBox();
    sidebar->alignCross = CrossAxisAlign::Stretch;
    sidebar->AddChild(win->sidebarTopSlot);
    sidebar->AddChild(win->sidebarPanelsSplitter);
    sidebar->AddChild(win->sidebarMiddleSlot);
    sidebar->AddChild(win->sidebarMiddleSplitter);
    sidebar->AddChild(win->sidebarBottomSlot, 1);

    // canvas and the Favorites tab share this box; only one HWND is shown
    auto* content = new Overlay();
    content->AddChild(win->canvasSlot);
    content->AddChild(win->favoritesTabSlot);

    auto* row = new HBox();
    row->alignCross = CrossAxisAlign::Stretch;
    row->AddChild(sidebar);
    row->AddChild(win->sidebarSplitter);
    row->AddChild(content, 1);
    row->AddChild(win->aiChatSplitter);
    row->AddChild(win->aiChatSlot);
    win->frameLayout = row;

    auto* chrome = new VBox();
    chrome->alignCross = CrossAxisAlign::Stretch;
    chrome->AddChild(win->captionLayout);
    chrome->AddChild(win->tabsSlot);
    chrome->AddChild(win->menuSlot);
    chrome->AddChild(win->toolbarTopSlot);
    chrome->AddChild(win->sigBarSlot);
    chrome->AddChild(win->frameLayout, 1);
    chrome->AddChild(win->toolbarBottomSlot);
    chrome->AddChild(win->pageInfoBarSlot);
    win->chromeLayout = chrome;
    FrameSyncSplitters(win);
}

static void CreateSidebar(MainWindow* win) {
    win->sidebarSplitter = NewFrameSplitter(SplitterType::Vert, true);
    win->sidebarSplitter->thickness = kSplitterDx;
    win->sidebarSplitter->onMove = MkFunc1Void(OnSidebarSplitterMove);
    FrameSyncSplitters(win);

    win->sidebarTop = CreateSidebarPanel(win, SidebarPanelKind::Top);
    win->sidebarMiddle = CreateSidebarPanel(win, SidebarPanelKind::Middle);
    win->sidebarBottom = CreateSidebarPanel(win, SidebarPanelKind::Bottom);
    win->favoritesTabPanel = CreateSidebarPanel(win, SidebarPanelKind::FavoritesTab);
    CreateToc(win);

    win->sidebarPanelsSplitter = NewFrameSplitter(SplitterType::Horiz, true);
    win->sidebarPanelsSplitter->thickness = kSplitterDy;
    win->sidebarPanelsSplitter->onMove = MkFunc1Void(OnPanelsSplitterMove);
    win->sidebarMiddleSplitter = NewFrameSplitter(SplitterType::Horiz, true);
    win->sidebarMiddleSplitter->thickness = kSplitterDy;
    win->sidebarMiddleSplitter->onMove = MkFunc1Void(OnMiddleSplitterMove);
    FrameSyncSplitters(win);

    CreateFrameLayout(win);

    CreateFavorites(win);
    AttachSidebarViews(win);

    CreateAIChatPanel(win);

    if (win->uiState.sidebarTopVisible) {
        HwndRepaintNow(win->sidebarTop->hwnd);
    }

    if (win->uiState.sidebarBottomVisible) {
        HwndRepaintNow(win->sidebarBottom->hwnd);
    }
}

static void UpdateToolbarSidebarText(MainWindow* win) {
    UpdateToolbarPageText(win, -1);
    UpdateToolbarFindText(win);
    UpdateToolbarButtonsToolTipsForWindow(win);

    UpdateSidebarPanelsText(win);
}

static Color DwmFrameBorderColorForCurrentTheme() {
    // Windows 11 themes: the system's own thin window border (gray, or the
    // accent when "Show accent color on title bars and window borders" is on)
    if (IsCurrentThemeDefault() || ThemeIsWin11()) {
        return (Color)DWMWA_COLOR_DEFAULT;
    }
    return ThemeControlBackgroundColor();
}

// Win11 DWM attributes; ignored (HRESULT failure) on older Windows.
static void SetWindowBorderColor(HWND hwnd, Color color) {
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &color, sizeof(color));
}

static void SetWindowRoundedCorners(HWND hwnd, bool rounded) {
    auto cornerPref = rounded ? DWMWCP_ROUND : DWMWCP_DONOTROUND;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
    Color borderColor = rounded ? DWMWA_COLOR_DEFAULT : DWMWA_COLOR_NONE;
    SetWindowBorderColor(hwnd, borderColor);
}

static void UpdateWindowFrameBorderColor(MainWindow* win) {
    if (!win || !win->hwndFrame) {
        return;
    }
    // Maximized / fullscreen can't edge-resize; hide the DWM border so it does
    // not show as a bright 1px seam against the taskbar (issue #5851).
    if (IsZoomed(win->hwndFrame) || win->IsFullScreenOrPresentation()) {
        SetWindowBorderColor(win->hwndFrame, (Color)DWMWA_COLOR_NONE);
        return;
    }
    SetWindowBorderColor(win->hwndFrame, DwmFrameBorderColorForCurrentTheme());
}

static void OnDpiChanged(MainWindow* win, RECT* suggested, int explicitDpi = 0, bool force = false);
static bool HasBottomAutoHideTaskbar(HMONITOR monitor, const RECT& bounds);

// Windows 11 themes: the caption / tab bar row shows the Mica backdrop. The DWM
// frame is extended over that row and its background, painted in the theme's
// control color, is turned transparent (HdcBitmapKeyToTransparent)
static bool FrameShowsMica(MainWindow* win) {
    return win && win->micaDy > 0;
}

static void UpdateFrameMica(MainWindow* win) {
    if (!win || !win->hwndFrame) {
        return;
    }
    bool mica = ThemeIsWin11() && DarkModeMicaAvailable() && !win->IsFullScreenOrPresentation();
    int dy = mica ? win->captionDyForMica : 0;
    // a window that never had the Mica keeps its frame as it is (the classic
    // themes are left alone)
    bool hadMica = win->micaDy > 0;
    if (dy != win->micaDy && (dy > 0 || hadMica)) {
        win->micaDy = dy;
        // DWM draws its own min / max / close buttons over an extended frame
        // when the window has WS_CAPTION, next to ours. Without it they're gone;
        // WS_THICKFRAME / WS_SYSMENU keep resizing, snapping and the system menu.
        // Full screen owns the style (it strips WS_CAPTION): only the style it
        // restores on leaving gets the caption back
        if (win->IsFullScreenOrPresentation()) {
            if (dy == 0) {
                win->nonFullScreenWindowStyle |= WS_CAPTION;
            }
        } else {
            LONG_PTR style = GetWindowLongPtrW(win->hwndFrame, GWL_STYLE);
            LONG_PTR newStyle = dy > 0 ? (style & ~(LONG_PTR)WS_CAPTION) | WS_SYSMENU : style | WS_CAPTION;
            if (newStyle != style) {
                SetWindowLongPtrW(win->hwndFrame, GWL_STYLE, newStyle);
                // when stripping WS_CAPTION on an already-maximized window, clamp to rcWork
                bool clamped = false;
                if (dy > 0 && IsZoomed(win->hwndFrame)) {
                    HMONITOR mon = MonitorFromWindow(win->hwndFrame, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (mon && GetMonitorInfoW(mon, &mi)) {
                        RECT work = mi.rcWork;
                        if (work.bottom == mi.rcMonitor.bottom && HasBottomAutoHideTaskbar(mon, mi.rcMonitor)) {
                            --work.bottom;
                        }
                        SetWindowPos(win->hwndFrame, nullptr, work.left, work.top, work.right - work.left,
                                     work.bottom - work.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
                        clamped = true;
                    }
                }
                if (!clamped) {
                    uint flags = SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE;
                    SetWindowPos(win->hwndFrame, nullptr, 0, 0, 0, 0, flags);
                }
            }
        }
        MARGINS margins{0, 0, dy, 0};
        DwmExtendFrameIntoClientArea(win->hwndFrame, &margins);
        constexpr DWORD kDwmwaSystemBackdropType = 38;
        constexpr int kDwmSbtAuto = 0;
        constexpr int kDwmSbtMainWindow = 2;
        int backdrop = dy > 0 ? kDwmSbtMainWindow : kDwmSbtAuto;
        DwmSetWindowAttribute(win->hwndFrame, kDwmwaSystemBackdropType, &backdrop, sizeof(backdrop));
    }
    if (win->tabsCtrl) {
        Color key = dy > 0 ? ThemeControlBackgroundColor() : kColorUnset;
        // Windows 11 tabs: rounded on top, the selected one on the toolbar's layer
        int frameDpi = DpiGetForHwnd(win->hwndFrame);
        int radius = ThemeIsWin11() ? DpiScaleByDpi(frameDpi, 8) : 0;
        Color edge = ThemeIsWin11() ? Win11DividerColor(ThemeControlBackgroundColor()) : kColorUnset;
        TabsCtrl* tabs = win->tabsCtrl;
        if (key != tabs->backdropKey || radius != tabs->tabCornerRadius || edge != tabs->edgeColor) {
            tabs->backdropKey = key;
            tabs->tabCornerRadius = radius;
            tabs->edgeColor = edge;
            HwndInvalidate(win->tabsCtrl->hwnd);
        }
    }
}

// -1 before any window has been created/themed; 0 = classic, 1 = Windows 11
static int gAppliedLookIsWin11 = -1;

static MainWindow* CreateMainWindow() {
    // -window-pos wins over both the remembered position and the default, and
    // skips the per-window shift below: a test asked for an exact rectangle
    bool fixedPos = gCli && !gCli->windowPos.IsEmpty();
    Rect windowPos = fixedPos ? gCli->windowPos : gSettings->windowPos;
    if (!windowPos.IsEmpty()) {
        EnsureFrameVisibility(windowPos);
    } else {
        windowPos = GetDefaultWindowPos();
    }
    // DPI of the monitor the window will sit on, before CreateWindow. A new
    // hwnd's GetDpiForWindow() is the process / primary DPI, which is wrong
    // when launching on a secondary screen (discussion #4831).
    int posDpi = DpiGetForPoint(windowPos.x + (windowPos.dx / 2), windowPos.y + (windowPos.dy / 2));
    if (posDpi <= 0) {
        posDpi = 96;
    }
    DpiSet(posDpi, posDpi);
    // we don't want the windows to overlap so shift each window by a bit
    if (!fixedPos) {
        int nShift = len(gWindows);
        windowPos.x += nShift * DpiScale(15);
    }

    WStr clsName = WStr(kFrameClassName);
    WStr title = WStr(kSumatraWindowTitleW);
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    int x = windowPos.x;
    int y = windowPos.y;
    int dx = windowPos.dx;
    int dy = windowPos.dy;
    HINSTANCE h = GetModuleHandle(nullptr);
    HWND hwndFrame =
        CreateWindowExW(WS_EX_APPWINDOW, clsName.s, title.s, style, x, y, dx, dy, nullptr, nullptr, h, nullptr);
    if (!hwndFrame) {
        LogCreateWindowFailed(StrL("CreateMainWindow frame"), GetLastError(), h, clsName.s, style, WS_EX_APPWINDOW,
                              nullptr);
        return nullptr;
    }
    // WM_NCCALCSIZE returning 0 disables DWM rounded corners; re-enable them.
    SetWindowRoundedCorners(hwndFrame, true);

    ReportIf(nullptr != FindMainWindowByHwnd(hwndFrame));
    if (gAppliedLookIsWin11 < 0) {
        gAppliedLookIsWin11 = ThemeIsWin11() ? 1 : 0;
    }
    MainWindow* win = new MainWindow(hwndFrame);
    // choosing where the page info bar goes is asking for it
    win->pageInfoWanted = GetPageInfoBarMode() != PageInfoBarMode::Notification;
    win->frameDpi = RoundUp(posDpi, 4);
    DpiSet(win->frameDpi, win->frameDpi);
    UpdateWindowFrameBorderColor(win);

    // don't add a WS_EX_STATICEDGE so that the scrollbars touch the
    // screen's edge when maximized (cf. Fitts' law) and there are
    // no additional adjustments needed when (un)maximizing
    clsName = kCanvasClassName;
    // WS_CLIPSIBLINGS so the canvas doesn't paint over the floating overlay
    // toolbar (a higher-Z sibling) in overlay mode
    style = WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS;
    if (!ScrollbarsAreHidden() && !ScrollbarsUseOverlay()) {
        style |= WS_HSCROLL | WS_VSCROLL;
    }
    /* position and size determined in OnSize */
    Rect rcFrame = HwndClientRect(hwndFrame);
    win->hwndCanvas =
        CreateWindowExW(0, clsName.s, nullptr, style, 0, 0, rcFrame.dx, rcFrame.dy, hwndFrame, nullptr, h, nullptr);
    if (!win->hwndCanvas) {
        LogCreateWindowFailed(StrL("CreateMainWindow canvas"), GetLastError(), h, clsName.s, style, 0, hwndFrame);
        delete win;
        return nullptr;
    }
    HomePageCreate(win);

    // hide scrollbars to avoid showing/hiding on empty window
    if (!ScrollbarsAreHidden() && !ScrollbarsUseOverlay()) {
        ShowScrollBar(win->hwndCanvas, SB_BOTH, FALSE);
    }

    ReportIf(win->menu);
    win->menu = BuildMenu(win);
    // menu bar is shown later, after SetTabsInTitlebar decides the mode:
    // if tabsInTitlebar, we use a rebar menu bar; otherwise native SetMenu
    win->brControlBgColor = CreateSolidBrush(ThemeControlBackgroundColor());

    // Note: don't send WM_SETREDRAW to hwndFrame here. The frame is hidden
    // (shown later by ShowMainWindow / LoadDocument) so nothing paints anyway,
    // and DefWindowProc's WM_SETREDRAW TRUE handling *shows* the window, which
    // would flash a normal-size standard-caption window before the custom
    // caption / maximized / fullscreen state is applied (the old fix for the
    // dark-theme startup flash, #5421, predates creating the frame hidden).
    ShowWindow(win->hwndCanvas, SW_SHOW);
    // frame is still hidden; a sync paint here draws the empty/home canvas
    // that session restore is about to replace

    Tooltip::CreateArgs args;
    args.parent = win->hwndCanvas;
    args.font = GetAppFont();
    args.isRtl = IsUIRtl();

    win->infotip = new Tooltip();
    win->infotip->Create(args);

    CreateTabbar(win);
    CreateToolbar(win);
    // create the floating find bar hidden; it owns win->findEdit
    win->findBar = CreateFindBar(win);
    CreateSidebar(win);
    UpdateFindbox(win);
    if (CanAccessDisk() && !gPluginMode) {
        RegisterCanvasDropTarget(win->hwndCanvas);
    }

    if (len(gWindows) == 0) {
        InitScreenshotHost();
        InitImageEditHost();
        if (!NeedsWindowEmbeddingHacks()) {
            RegisterGlobalHotkeys(win->hwndFrame);
        }
    }
    VecAppend(gWindows, win);
    ShowMaybeDelayedNotifications(win->hwndCanvas);
    // needed for RTL languages
    UpdateWindowRtlLayout(win);
    UpdateToolbarSidebarText(win);

    {
        GESTURECONFIG gc = {0, GC_ALLGESTURES, 0};
        SetGestureConfig(win->hwndCanvas, 0, 1, &gc, sizeof(GESTURECONFIG));
    }

    // Set tabsInTitlebar state without SWP_FRAMECHANGED; the frame change
    // is deferred to ShowMainWindow so the shell sees a normal frame during
    // the first ShowWindow and creates the taskbar button.
    {
        bool inTitleBar = SettingsUseTabs() || !gSettings->showCaption;
        win->tabsInTitlebar = inTitleBar;
        win->tabsCtrl->inTitleBar = inTitleBar;
        if (inTitleBar) {
            RelayoutCaption(win);
        }
    }

    // now show the menu bar in the appropriate style
    if (IsMenubarVisible() && !NeedsWindowEmbeddingHacks()) {
        if (win->tabsInTitlebar) {
            CreateMenuBarRebar(win);
        } else {
            SetMenu(win->hwndFrame, win->menu);
        }
    }

    // TODO: this is hackish. in general we should divorce
    // layout re-calculations from MainWindow and creation of windows
    win->UpdateCanvasSize();
    // session restore will select a document tab and never paint home first
    bool restoring = gIsStartup && SettingsRestoreSession() && gInitialSessionData && len(*gInitialSessionData) > 0;
    if (!restoring) {
        HomePageRelayout(win);
    }
    DarkModeApplyToNewFrame(win);

    // show menu bar rebar now that layout is done
    ShowMenuBarRebar(win);

    return win;
}

void ShowMainWindow(MainWindow* win, int windowState) {
    bool firstShow = !HwndIsVisible(win->hwndFrame);
    // fullscreen enters from the normal window: exiting fullscreen returns to
    // the state it was entered from, which a saved session doesn't record
    if (WIN_STATE_MAXIMIZED == windowState) {
        ShowWindow(win->hwndFrame, SW_MAXIMIZE);
    } else {
        ShowWindow(win->hwndFrame, SW_SHOW);
    }

    // a hidden frame's GetDpiForWindow() can still be the primary-monitor
    // DPI; after ShowWindow the monitor of the window rect is reliable
    {
        int dpi = RoundUp(DpiGetForHwnd(win->hwndFrame), 4);
        if (dpi > 0 && dpi != win->frameDpi) {
            OnDpiChanged(win, nullptr, dpi, true);
        }
    }

    // Fire the deferred SWP_FRAMECHANGED for custom caption (tabsInTitlebar).
    // Must happen after ShowWindow so the shell sees a visible window and
    // creates the taskbar button before we remove the standard frame.
    if (win->tabsInTitlebar) {
        uint flags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE;
        SetWindowPos(win->hwndFrame, nullptr, 0, 0, 0, 0, flags);
    }

    // go fullscreen before the first paint so the user doesn't see the
    // intermediate maximized window (EnterFullScreen requires a visible
    // window, so it can't happen before ShowWindow above)
    if (WIN_STATE_FULLSCREEN == windowState) {
        EnterFullScreen(win);
    }

    // Hidden startup windows can miss the final titlebar/menu-bar geometry
    // until they become visible. Force one relayout before the first paint.
    RelayoutFrame(win);
    RefreshTocTreeIfNeeded(win);
    UpdateWindow(win->hwndFrame);
    UpdateToolbarFindText(win);
    HwndEnsureOnScreen(win->hwndFrame);

    // the `true ||` is deliberate (always foreground); silence /analyze C6286/C6240
#pragma warning(suppress : 6286 6240)
    if (len(gWindows) == 1 && (true || IsDebuggerPresent())) {
        HwndToForeground(win->hwndFrame);
    }

    if (firstShow) {
        // paint the whole window and its children now, not piecemeal as the
        // queued paints come in (a maximized start showed the restored-size
        // pixels in the upper left until then)
        win->RedrawAllIncludingNonClient();
    } else if (win->tabsInTitlebar && !win->IsFullScreen()) {
        RECT r = ToRECT(win->captionRect);
        HwndInvalidateRect(win->hwndFrame, win->captionRect, true);
        RedrawWindow(win->hwndFrame, &r, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW | RDW_FRAME);
        if (win->hwndMenuReBar && HwndIsVisible(win->hwndMenuReBar)) {
            RedrawWindow(win->hwndMenuReBar, nullptr, nullptr,
                         RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        }
        if (win->tabsCtrl && win->tabsCtrl->IsVisible()) {
            RedrawWindow(win->tabsCtrl->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW);
        }
    }
    static bool loggedFirstWindow = false;
    if (!loggedFirstWindow) {
        loggedFirstWindow = true;
        LogStartupTime(StrL("first-window-shown"));
    }
}

// On the home page: if we registered as Open With for extensions that no longer
// open with us, show a bottom bar with per-extension fix links.
static void MaybeShowDefaultAppNotification(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->hwndCanvas) {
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

MainWindow* CreateAndShowMainWindow(SessionData* data, bool showWin) {
    int windowState = gSettings->windowState;
    MainWindow* win = CreateMainWindow();
    if (!win) {
        return nullptr;
    }
    // CreateMainWindow can inadvertently change windowState (e.g. via layout); restore it
    gSettings->windowState = windowState;

    if (data) {
        windowState = data->windowState;
        // the saved monitor may be gone or smaller; an empty position keeps the default
        if (!data->windowPos.IsEmpty()) {
            Rect rect = data->windowPos;
            EnsureFrameVisibility(rect);
            HwndMoveWindow(win->hwndFrame, &rect);
        }
        // TODO: also restore data->sidebarDx
    }

    // always set up toolbar and sidebar, even if we defer showing
    ShowOrHideToolbar(win);
    SetTocVisibility(win, false);
    ToolbarUpdateStateForWindow(win, true);

    if (showWin) {
        ShowMainWindow(win, windowState);
    }
    return win;
}

void DeleteMainWindow(MainWindow* win) {
    int winIdx = VecRemove(gWindows, win);

    int nWindowsLeft = len(gWindows);
    logf("DeleteMainWindow: win: 0x%p, hwndFrame: 0x%p, hwndCanvas: 0x%p, winIdx : %d, nWindowsLeft: %d\n", win,
         win->hwndFrame, win->hwndCanvas, winIdx, nWindowsLeft);
    if (winIdx < 0) {
        logf("  not deleting because not in gWindows, probably already deleted\n");
        return;
    }

    DeletePropertiesWindow(win->hwndFrame);
    DestroyToolbar(win);
    CloseMeasurement(win);
    DeleteContentEdit(win);
    RevokeCanvasDropTarget(win->hwndCanvas);

    ReportIf(win->findThread && WaitForSingleObject(win->findThread, 0) == WAIT_TIMEOUT);
    ReportIf(win->printThread && WaitForSingleObject(win->printThread, 0) == WAIT_TIMEOUT);

    // UIA disconnect/release is in ~MainWindow

    delete win;
}

void UpdateAfterThemeChange() {
    logf("UpdateAfterThemeChange: theme='%s'\n", gSettings->theme);
    // the icon pixmaps are rendered in the theme's colors and the cache is keyed
    // by them, so the home page has to re-fetch them: without a relayout it keeps
    // painting the pixmaps of the previous theme
    HomePageInvalidateLayoutCache();
    // between a Windows 11 theme and another the sizes change too (fonts, the
    // toolbar's, the sidebar's and the trees' metrics): the windows are rebuilt
    // as for a new DPI. Between two classic themes nothing more than before
    int curLook = ThemeIsWin11() ? 1 : 0;
    bool lookChanged = (gAppliedLookIsWin11 >= 0) && (curLook != gAppliedLookIsWin11);
    gAppliedLookIsWin11 = curLook;
    if (lookChanged) {
        ResetCachedUiFonts();
    }
    for (auto* win : gWindows) {
        if (lookChanged) {
            int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGetForHwnd(win->hwndFrame);
            OnDpiChanged(win, nullptr, dpi, true);
        }
        DeleteObject(win->brControlBgColor);
        win->brControlBgColor = CreateSolidBrush(ThemeControlBackgroundColor());

        UpdateControlsColors(win);
        RebuildMenuBarForWindow(win);
        UpdateToolbarAfterThemeChange(win);
        RecreateFindBar(win);
        RefreshSelectionToolbarIcons(win);
        RefreshAnnotEditToolbar(win);
        RefreshAnnotationHoverOverlay(win);
        UpdateAIChatTheme(win);
        DarkModeApplyToFrameAfterThemeChange(win);
        UpdateFrameMica(win);
        UpdateWindowFrameBorderColor(win);
        if (lookChanged) {
            UpdateFixedPageScrollbarsVisibility();
        }
        // TODO: this only rerenders canvas, not frame, even with
        // includingNonClientArea == true.
        MainWindowRerender(win, true);
        uint flags = RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN;
        RedrawWindow(win->hwndFrame, nullptr, nullptr, flags);
    }
    // refresh any open modeless WindowBase popups/bars/dialogs (FindWindow,
    // KeyboardHelp, ReadAloud, ReadingAutoScroll, AnnotFilter, Properties, etc.)
    // FindBar overrides UpdateTheme() as a no-op since RecreateFindBar() rebuilds it.
    EnumThreadWindows(
        GetCurrentThreadId(),
        [](HWND h, LPARAM) -> BOOL {
            if (WindowBase* w = WindowBaseFromHwnd(h)) {
                w->UpdateTheme();
            }
            return TRUE;
        },
        0);
    CommandPaletteUpdateTheme();
    UpdateDocumentColors();
    if (!lookChanged && ScrollbarsUseOverlay()) {
        for (MainWindow* win : gWindows) {
            if (win->overlayScrollV) {
                OverlayScrollbarUpdatePos(win->overlayScrollV);
            }
            if (win->overlayScrollH) {
                OverlayScrollbarUpdatePos(win->overlayScrollH);
            }
        }
    }
}

void ReloadSettingsUpdateWindows() {
    // the palette's and favorites dialog's rows point into the old gSettings
    CommandPaletteOnSettingsReloaded();
    AddFavoriteOnSettingsReloaded();
    for (MainWindow* win : gWindows) {
        // does nothing if the mode didn't change
        ShowOrHideToolbar(win);
        UpdateFavoritesTree(win);
        UpdateControlsColors(win);
        if (DisplayModel* dm = win->AsFixed()) {
            int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGetForHwnd(win->hwndFrame);
            dm->SetUiDpi(dpi);
        }
        ScheduleUiUpdate(win, kUiForceRelayout | kUiToolbarDirty);
    }
}

void ReloadTab(MainWindow* win, WindowTab* tab) {
    tab->reloadOnFocus = true;
    if (IsCurrentTab(win, tab)) {
        // delay the reload slightly, in case we get another request immediately after this one
        SetTimer(win->hwndCanvas, kAutoReloadTimerID, kAutoReloadDelayInMs, nullptr);
    }
}

// return true if adjustd path
static bool AdjustPathForMaybeMovedFile(LoadArgs* args) {
    // decided before touching the file: the check blocks on a sleeping drive
    bool failEarly = args->win && !args->forceReuse && !args->engine;
    if (!failEarly) {
        return false;
    }
    Str path = args->FilePath();
    if (DocumentPathExists(path)) {
        return false;
    }
    if (!FileHistoryFindByPath(path)) {
        return true;
    }
    // try to find non-existent files with history data
    // on a different removable drive before failing
    Str adjPath = str::DupTemp(path);
    if (AdjustVariableDriveLetter(adjPath)) {
        RenameFileInHistory(path, adjPath);
        args->SetFilePath(adjPath);
    }
    return false;
}

static void LoadDocumentMarkNotExist(MainWindow* win, Str path, bool noSavePrefs, bool showWin) {
    // don't show a deliberately hidden window (session restore at startup:
    // ShowMainWindow shows it later with the remembered maximized/fullscreen
    // state; showing here would flash a normal-size window first)
    if (showWin) {
        // Use ShowMainWindow so SW_SHOW does not drop a pending maximize (#5529)
        ShowMainWindow(win, gSettings->windowState);
    }

    // display the notification ASAP (serializing settings can introduce a notable delay)
    win->RedrawAll(true);

    FileHistoryDemote(path);
    // TODO: handle this better. see https://github.com/sumatrapdfreader/sumatrapdf/issues/1674
    if (!noSavePrefs) {
        ScheduleSaveSettings();
    }
    // update the Frequently Read list
    if (1 == len(gWindows) && gWindows[0]->IsCurrentTabAbout()) {
        gWindows[0]->RedrawAll(true);
    }
}

// files that failed to open, so that a broken file doesn't block next/prev
// file in folder. Not persisted: a file that fails now might open in the next
// session (it could be locked by another program right now).
// The nodes come from the perm arena: the list is small, lives for the whole
// session and is never freed
static StrNode* gFilesFailedToOpen = nullptr;

static void MarkFileFailedToOpen(Str path) {
    if (len(path) == 0 || FindStrNode(gFilesFailedToOpen, path)) {
        return;
    }
    StrNode* node = AllocStrNode(GetPermArena(), path);
    if (node) {
        ListInsertFront(&gFilesFailedToOpen, node);
    }
}

// a file that loads again is no longer broken (e.g. the program holding a lock
// on it exited), so stop skipping it when navigating the folder
static void MarkFileOpenedOk(Str path) {
    if (len(path) == 0) {
        return;
    }
    StrNode* node = FindStrNode(gFilesFailedToOpen, path);
    if (node) {
        // only unlinked; the node's bytes stay in the perm arena
        ListRemove(&gFilesFailedToOpen, node);
    }
}

// Why a document failed to load. "Error loading foo.pdf" on its own leaves the
// user guessing, and the three cases they can actually do something about -
// the file is gone, they may not read it, another program has it locked - are
// cheap to tell apart by trying to open it the way the engines do. Anything
// that opens but doesn't load is a format we don't handle or a damaged file.
static TempStr FileLoadErrorReasonTemp(Str path) {
    if (!file::Exists(path)) {
        return str::DupTemp(Tr("The file does not exist"));
    }
    WCHAR* pathW = CWStrTemp(path);
    DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    HANDLE h = CreateFileW(pathW, GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        // the file is fine as far as we know: it's the converter that failed
        TempStr cajReason = CajErrorReasonTemp(path);
        if (len(cajReason) > 0) {
            return cajReason;
        }
        return str::DupTemp(Tr("The file format is not supported or the file is damaged"));
    }
    DWORD err = GetLastError();
    switch (err) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
            return str::DupTemp(Tr("The file does not exist"));
        case ERROR_ACCESS_DENIED:
            return str::DupTemp(Tr("Access denied"));
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            return str::DupTemp(Tr("The file is in use by another program"));
    }
    return GetLastErrorStrTemp(err);
}

// remember why, so the canvas can show it next to "Error loading <file>"
static void SetTabLoadError(WindowTab* tab, Str path) {
    // also remember the file itself: next/prev in folder skips files that
    // failed, so it doesn't stop on the same broken file over and over (#5917).
    // Loads that never got a tab are marked in LoadDocument()
    MarkFileFailedToOpen(path);
    if (!tab) {
        return;
    }
    tab->loadState = WindowTab::LoadState::Error;
    str::Free(tab->loadErrorReason);
    tab->loadErrorReason = str::Dup(FileLoadErrorReasonTemp(path));
    logf("SetTabLoadError: '%s': %s\n", path, tab->loadErrorReason);
    // the tab title paints in red while in error state
    UpdateTabIsError(tab);
}

static void ShowFileNotFound(MainWindow* win, Str path, bool noSavePrefs, bool showWin) {
    NotificationCreateArgs nargs;
    nargs.win = win;
    nargs.warning = true;
    nargs.msg = fmt(Tr("File %s not found").s, path);
    nargs.plainText = true; // `path` is not ours, don't parse it as tip markup
    ShowNotification(nargs);
    LoadDocumentMarkNotExist(win, path, noSavePrefs, showWin);
}

// A failed load that had no tab of its own used to leave only a notification.
// Without a tab there is no document context, so the file could not be handed to
// an external viewer or shown in its folder, and opening several bad files at
// once replaced one notification with the next (issue #3595). Give the failure a
// tab instead: the canvas paints the error screen for a tab that has a path and
// no controller, and the file keeps a place in the UI to act on.
static void ShowLoadErrorInTab(MainWindow* win, LoadArgs* args, Str path) {
    WindowTab* tab = args->targetTab;
    if (!tab && args->forceReuse) {
        // reload / replace of the current document: the error belongs in its tab
        tab = win->CurrentTab();
        if (tab && tab->IsAboutTab()) {
            tab = nullptr;
        }
    }
    if (!tab && !args->forceNewWindow) {
        tab = HomeTabToReuse(win);
    }
    bool isNewTab = false;
    if (!tab && win->tabsCtrl && !gPluginMode) {
        // AddTabToWindow changes the selected index without sending the tab
        // selection callbacks, so save the outgoing tab before that happens.
        SaveCurrentWindowTab(win);
        tab = new WindowTab(win);
        tab->SetFilePath(path);
        tab->SetDisplayName(args->DisplayName());
        // Must be set before LoadModelIntoTab(), which would otherwise try to
        // load the unsupported file all over again.
        SetTabLoadError(tab, path);
        AddTabToWindow(win, tab);
        // Programmatic tab selection above sends no selection notification.
        // Synchronize the shared document UI explicitly so the previous tab's
        // TOC and controller cannot remain attached to this error tab.
        LoadModelIntoTab(tab);
        isNewTab = true;
    }
    if (!tab) {
        // nowhere to put it (plugin mode has no tabs)
        ShowErrorLoadingNotification(win, path, args->noSavePrefs, args->showWin);
        return;
    }
    if (!isNewTab) {
        SetTabLoadError(tab, path);
    }
    if (IsCurrentTab(win, tab)) {
        // a failed load into a background tab must not clobber win->ctrl,
        // which mirrors the current tab's (possibly loaded) document
        win->ctrl = nullptr;
        // the title bar names the file that failed, like it did before the tab
        // went away
        SetFrameTitleForTab(tab, false);
        HwndSetText(win->hwndFrame, tab->frameTitle);
        HwndInvalidate(win->hwndCanvas);
    }
    LoadDocumentMarkNotExist(win, path, args->noSavePrefs, args->showWin);
}

void ShowErrorLoadingNotification(MainWindow* win, Str path, bool noSavePrefs, bool showWin) {
    // Same translation as Canvas OnPaintError ("Error loading %s").
    NotificationCreateArgs nargs;
    nargs.win = win;
    nargs.msg = fmt("%s: %s", fmt(Tr("Error loading %s").s, path), FileLoadErrorReasonTemp(path));
    // `path` is attacker-controlled, so the message must not be parsed as tip
    // markup: a "[x](CmdExec ...)" in it would become a clickable command link
    nargs.plainText = true;
    nargs.warning = true;
    nargs.timeoutMs = 1000 * 5;
    ShowNotification(nargs);
    LoadDocumentMarkNotExist(win, path, noSavePrefs, showWin);
}

// delete a loaded-but-not-yet-attached controller when its target window went
// away mid-load. If the window was already destroyed, its cbHandler is gone
// too, so null cb to keep ~DisplayModel from calling into freed memory
// (nothing was rendered for the orphan, so skipping cb->CleanUp() is fine).
static void DeleteOrphanedController(MainWindow* win, DocController*& ctrl) {
    if (!ctrl) {
        return;
    }
    if (!IsMainWindowValid(win)) {
        ctrl->cb = nullptr;
    }
    delete ctrl;
    ctrl = nullptr;
}

static bool IsLoadTargetValid(LoadArgs* args);

static bool PrepareFolderReplacement(LoadArgs* args) {
    MainWindow* win = args->win;
    WindowTab* tab = args->targetTab;
    bool canReplace = tab->pendingFolderLoad == args && MaybeSaveAnnotations(tab);
    if (!IsLoadTargetValid(args) || tab->pendingFolderLoad != args) {
        return false;
    }
    tab->ClearPendingFolderLoad();
    if (!canReplace || !IsCurrentTab(win, tab)) {
        HwndInvalidate(win->hwndCanvas);
        return false;
    }
    UpdateTabFileDisplayStateForTab(tab);
    DeleteOldSelectionInfo(win, true);
    // Keep the current pixels until the new page's render can replace them.
    CloseDocumentInCurrentTab(win, true, true, CanvasClear::No);
    if (!IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab)) {
        return false;
    }
    tab->skipHistory = args->skipHistory;
    return true;
}

MainWindow* LoadDocumentFinish(LoadArgs* args) {
    MainWindow* win = args->win;
    Str fullPath = args->FilePath();
    WindowTab* targetTab = args->targetTab;

    if (args->deferLoadingUi && !PrepareFolderReplacement(args)) {
        DeleteOrphanedController(win, args->ctrl);
        return nullptr;
    }

    // it loaded, so it's no longer one of the files next/prev skips
    MarkFileOpenedOk(fullPath);

    bool openNewTab = SettingsUseTabs() && !args->forceReuse;
    ReportIf(openNewTab && args->forceReuse);
    if (!targetTab && openNewTab) {
        targetTab = HomeTabToReuse(win);
        args->targetTab = targetTab;
    }

    // Clear any tip from the previous document/tab (LoadModelIntoTab also does
    // this on tab switch; cover the first open / about-page case here too).
    win->DeleteToolTip();

    if (targetTab) {
        ReportIf(!IsCurrentTab(win, targetTab));
        if (!IsCurrentTab(win, targetTab)) {
            DeleteOrphanedController(win, args->ctrl);
            return nullptr;
        }
        targetTab->ClearPendingFolderLoad();
        targetTab->loadState = WindowTab::LoadState::None;
        targetTab->loadCopyBytesCopied = -1;
        targetTab->loadCopyBytesTotal = 0;
        UpdateTabIsError(targetTab);
    } else if (win->IsCurrentTabAbout()) {
        // drop the About / home page's virtual controls; rebuilt on next paint
        HomePageDestroyChrome(win);
        // there's no tab to reuse at this point
        args->forceReuse = false;
    } else {
        if (args->forceReuse && win->CurrentTab()) {
            win->CurrentTab()->ClearPendingFolderLoad();
        }
        if (openNewTab) {
            SaveCurrentWindowTab(args->win);
        } else if (win->CurrentTab() && !str::EqI(win->CurrentTab()->filePath, fullPath)) {
            MarkTabDocumentClosed(win->CurrentTab());
        }
        WindowTab* closing = win->CurrentTab();
        if (closing && args->forceReuse && !str::EqI(closing->filePath, fullPath)) {
            RefreshThumbnailOnClose(closing->ctrl, closing->skipHistory);
        }
        CloseDocumentInCurrentTab(win, true, args->forceReuse);
    }
    if (targetTab) {
        targetTab->SetFilePath(fullPath);
        targetTab->SetDisplayName(args->DisplayName());
    } else if (!args->forceReuse) {
        // insert a new tab for the loaded document
        WindowTab* tab = new WindowTab(win);
        tab->SetFilePath(fullPath);
        tab->SetDisplayName(args->DisplayName());
        tab->skipHistory = args->skipHistory;
        if (args->lazyLoad) {
            tab->tabState = args->tabState;
        }
        win->currentTabTemp = AddTabToWindow(win, tab, args->deferTabUpdate);

        if (!IsMainWindowValidAndNotClosing(win)) {
            // the ctrl was not attached to the tab yet, don't leak it
            DeleteOrphanedController(win, args->ctrl);
            return nullptr;
        }

        // logf("LoadDocument: !forceReuse, created win->CurrentTab() at 0x%p\n", win->CurrentTab());
    } else {
        win->CurrentTab()->SetFilePath(fullPath);
        win->CurrentTab()->SetDisplayName(args->DisplayName());
    }

    // TODO: stop remembering/restoring window positions when using tabs?
    args->placeWindow = !SettingsUseTabs();
    bool lazyLoad = args->lazyLoad;
    if (!lazyLoad) {
        if (!IsMainWindowValidAndNotClosing(win)) {
            // the ctrl was not attached to the tab yet, don't leak it
            DeleteOrphanedController(win, args->ctrl);
            return nullptr;
        }
        ReplaceDocumentInCurrentTab(args, args->ctrl, nullptr);
    } else {
        // the document loads when the tab is selected, but its color shows now
        ApplySavedTabColor(win->CurrentTab(), FileHistoryFindByPath(fullPath));
    }

    if (!IsMainWindowValidAndNotClosing(win)) {
        return nullptr;
    }

    if (gPluginMode) {
        // hide the menu for embedded documents opened from the plugin
        SetMenu(win->hwndFrame, nullptr);
        return win;
    }

    auto* currTab = win->CurrentTab();
    currTab->loadState = WindowTab::LoadState::None;
    currTab->loadCopyBytesCopied = -1;
    currTab->loadCopyBytesTotal = 0;
    UpdateTabIsError(currTab);
    Str path = currTab->filePath;
    // when lazy loading: first time remember tab state, second time is
    // real loading so restore tab state
    if (!currTab->ctrl && !currTab->tabState) {
        currTab->tabState = args->tabState;
    } else if (currTab->tabState) {
        SetTabState(currTab, currTab->tabState);
        currTab->tabState = nullptr;
    } else if (currTab->ctrl && args->tabState) {
        // a session tab loaded right away (StartLoadDocument finishes here
        // asynchronously, so RestoreTabOnStartup can't do it after the load)
        SetTabState(currTab, args->tabState);
    }
    // forceReuse / targetTab loads skip CloseDocumentInCurrentTab, so the
    // previous document's watcher can still be set (e.g. open next file in
    // folder, multi-file open). Always drop it before re-subscribing.
    FileWatcherUnsubscribe(currTab->watcher);
    currTab->watcher = nullptr;

    // Host-app cache extracts (OneNote, Outlook) and our copies of them are
    // not the user's file: don't watch, don't remember, don't pin the original
    // via Recent / thumbnails (issue #4705).
    bool transient = IsOpenCachePath(fullPath) || path::IsEphemeralHostFile(fullPath);
    if (args->skipHistory && win->CurrentTab()) {
        win->CurrentTab()->skipHistory = true;
    }
    bool skipHistory = transient || args->skipHistory || (win->CurrentTab() && win->CurrentTab()->skipHistory);

    // a lazy tab gets these when it's selected and loads
    if (gSettings->reloadModifiedDocuments && !transient && !lazyLoad) {
        currTab->watcher = WatchTabChanges(currTab, path);
    }

    if (SettingsRememberOpenedFiles() && !skipHistory) {
        ReportIf(!str::Eq(fullPath, path));
        FileState* ds = FileHistoryMarkFileLoaded(fullPath);
        if (gSettings->showStartPage && !lazyLoad) {
            CreateThumbnailForFile(win, ds);
        }
        // TODO: this seems to save the state of file that we just opened
        // add a way to skip saving currTab?
        if (!args->noSavePrefs) {
            ScheduleSaveSettings();
        }
    }

    // Add the file also to Windows' recently used documents (this doesn't
    // happen automatically on drag&drop, reopening from history, etc.)
    if (CanAccessDisk() && !gPluginMode && !IsStressTesting() && !skipHistory && !lazyLoad) {
        AddPathToRecentDocs(fullPath);

        // Remove Zone.Identifier (Mark of the Web) so that Windows Explorer
        // will show previews/thumbnails for this file without security warnings
        file::DeleteZoneIdentifier(fullPath);
    }

    if (!lazyLoad) {
        StartAutoOpenAnnotList(currTab);
    }
    return win;
}

static MainWindow* MaybeCreateWindowForFileLoad(LoadArgs* args) {
    MainWindow* win = args->win;
    bool openNewTab = SettingsUseTabs() && !args->forceReuse && !args->forceNewWindow;
    if (openNewTab && !args->win) {
        // modify the args so that we always reuse the same window
        // TODO: enable the tab bar if tabs haven't been initialized
        if (len(gWindows) > 0) {
            win = VecLast(gWindows);
            args->win = win;
            args->isNewWindow = false;
        }
    }

    if (!win && 1 == len(gWindows) && gWindows[0]->IsCurrentTabAbout() && !args->forceNewWindow) {
        win = gWindows[0];
        args->win = win;
        args->isNewWindow = false;
    } else if (!win || !openNewTab && !args->forceReuse && win->IsDocLoaded()) {
        MainWindow* currWin = win;
        // during startup, create window hidden to avoid flashing the about page;
        // it will be shown by ReplaceDocumentInCurrentTab or ShowMainWindow later
        win = CreateAndShowMainWindow(nullptr, !gIsStartup);
        if (!win) {
            return nullptr;
        }
        args->win = win;
        args->isNewWindow = true;
        if (currWin) {
            RememberFavTreeExpansionState(currWin);
            win->expandedFavorites = currWin->expandedFavorites;
        }
    }
    return win;
}

struct LoadDocumentAsyncData {
    LoadArgs* args = nullptr;
    // copy of the document's FileStates -> EBookUI block, taken on the UI
    // thread because the load thread can't walk the file history (#4600)
    FileEBookUI* fileEBookUI = nullptr;
    LoadDocumentAsyncData() = default;
    ~LoadDocumentAsyncData() {
        delete args;
        DeleteFileEBookUI(fileEBookUI);
    }
};

static void LoadDocumentAsync(LoadDocumentAsyncData* d);

// -dbg-control TestLoadDelay: makes opening a document as slow as a sleeping drive
AtomicInt gTestLoadDelayMs = 0;

static void MaybeTestLoadDelay() {
    int ms = AtomicIntGet(&gTestLoadDelayMs);
    if (ms > 0) {
        ::Sleep(ms);
    }
}

// When loading many documents at once (e.g. multiple files on the cmd-line or
// dropped together) we don't want to spawn an unbounded number of loading
// threads. Cap the number of concurrent background loads and queue the rest;
// each finished load starts the next queued one. All of this state is only
// touched on the UI thread (StartLoadDocument and LoadDocumentAsyncFinish),
// so it needs no locking.
static int gLoadThreadsActive = 0;
static int gMaxLoadThreads = 0;
static Vec<LoadDocumentAsyncData*> gLoadQueue;
static bool gLoadQueueDispatchPosted = false;
static UINT_PTR gLoadingMessageTimer = 0;
constexpr u64 kFolderLoadFeedbackMs = 2000;

static bool ShowFolderLoadFeedback(WindowTab* tab, u64 now) {
    return tab->pendingFolderLoad && tab->loadStartedAt && now - tab->loadStartedAt >= kFolderLoadFeedbackMs;
}

TempStr FolderLoadingMessageTemp(WindowTab* tab) {
    if (!tab || !ShowFolderLoadFeedback(tab, GetTickCount64())) {
        return {};
    }
    return LoadingMessageTemp(tab, tab->pendingFolderLoad->FilePath());
}

bool AreLoadThreadsActive() {
    return gLoadThreadsActive > 0 || AreThumbnailThreadsActive();
}

// LoadedPending is not pending: that tab's document is loaded and attaches
// when the tab is selected, which may be never
bool HasPendingDocumentLoads() {
    if (gLoadThreadsActive > 0 || len(gLoadQueue) > 0) {
        return true;
    }
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (tab->loadState == WindowTab::LoadState::Loading) {
                return true;
            }
        }
    }
    return false;
}

static void CALLBACK LoadingMessageTimerProc(HWND /*hwnd*/, UINT /*msg*/, UINT_PTR timerId, DWORD /*time*/) {
    bool hasLoadingTabs = false;
    u64 now = GetTickCount64();
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            bool loading = tab->loadState == WindowTab::LoadState::Loading;
            if (!loading && !tab->pendingFolderLoad) {
                continue;
            }
            hasLoadingTabs = true;
            bool showElapsed = loading && tab->loadStartedAt && now - tab->loadStartedAt >= 1000;
            if (IsCurrentTab(win, tab) && (showElapsed || ShowFolderLoadFeedback(tab, now))) {
                HwndInvalidate(win->hwndCanvas);
            }
        }
    }
    if (!hasLoadingTabs) {
        KillTimer(nullptr, timerId);
        gLoadingMessageTimer = 0;
    }
}

static void StartLoadingMessageTimer(WindowTab* tab) {
    if (!tab) {
        return;
    }
    tab->loadStartedAt = GetTickCount64();
    tab->loadCopyBytesCopied = -1;
    tab->loadCopyBytesTotal = 0;
    if (gLoadingMessageTimer == 0) {
        gLoadingMessageTimer = SetTimer(nullptr, 0, 1000, LoadingMessageTimerProc);
    }
}

static bool IsLoadTargetValid(LoadArgs* args) {
    if (!IsMainWindowValidAndNotClosing(args->win)) {
        return false;
    }
    return !args->targetTab || FindMainWindowByTab(args->targetTab) == args->win;
}

static void DispatchQueuedDocumentLoads();
static bool IsLoadStillWanted(LoadArgs* args);

static void StartLoadDocumentThread(LoadDocumentAsyncData* data) {
    // loading status is painted on the tab canvas (StartLoadingMessageTimer);
    // start the timer only now that we're actually loading, not while the
    // file was sitting in the queue
    LoadArgs* args = data->args;
    // Snapshot HWND for the password dialog before leaving the UI thread.
    if (args->win && args->win->hwndFrame) {
        args->hwndPwdParent = args->win->hwndFrame;
    }
    StartLoadingMessageTimer(args->targetTab);
    gLoadThreadsActive++;
    data->fileEBookUI = CopyFileEBookUIForPath(args->FilePath());
    static bool loggedFirstLoad = false;
    if (!loggedFirstLoad) {
        loggedFirstLoad = true;
        LogStartupTime(StrL("first-async-document-load-start"));
    }
    auto fn = MkFunc0<LoadDocumentAsyncData>(LoadDocumentAsync, data);
    RunAsync(fn, StrL("LoadDocumentThread"));
}

// start a background load now if a thread slot is free, otherwise queue it
static void StartOrQueueLoadDocument(LoadDocumentAsyncData* data) {
    VecAppend(gLoadQueue, data);
    if (gLoadQueueDispatchPosted) {
        return;
    }
    gLoadQueueDispatchPosted = true;
    if (gMaxLoadThreads == 0) {
        // at most min(4, CpuCoreCount()) concurrent loads
        int n = CpuCoreCount();
        gMaxLoadThreads = n < 4 ? n : 4;
    }
    auto fn = MkFunc0Void(DispatchQueuedDocumentLoads);
    uitask::Post(fn, "DispatchDocumentLoads");
}

static void DispatchQueuedDocumentLoads() {
    gLoadQueueDispatchPosted = false;
    if (gMaxLoadThreads == 0) {
        // at most min(4, CpuCoreCount()) concurrent loads
        int n = CpuCoreCount();
        gMaxLoadThreads = n < 4 ? n : 4;
    }
    while (gLoadThreadsActive < gMaxLoadThreads && len(gLoadQueue) > 0) {
        int idx = 0;
        for (int i = 0; i < len(gLoadQueue); i++) {
            LoadArgs* args = gLoadQueue[i]->args;
            if (IsLoadTargetValid(args) && IsCurrentTab(args->win, args->targetTab)) {
                idx = i;
                break;
            }
        }
        LoadDocumentAsyncData* next = VecPopAt(gLoadQueue, idx);
        if (!IsLoadTargetValid(next->args) || (next->args->deferLoadingUi && !IsLoadStillWanted(next->args))) {
            EndDocumentLoad(next->args->FilePath());
            delete next;
            continue;
        }
        StartLoadDocumentThread(next);
    }
}

// called on the UI thread when a background load finishes; frees its slot
// and starts the next queued load, if any
static void OnLoadDocumentThreadFinished() {
    gLoadThreadsActive--;
    ReportIf(gLoadThreadsActive < 0);
    DispatchQueuedDocumentLoads();
    if (gLoadThreadsActive == 0) {
        auto fn = MkFunc0Void(ReloadDeferredSettings);
        uitask::Post(fn, "ReloadDeferredSettings");
    }
}

// true if targetTab still wants this load (path not replaced by a newer open)
static bool IsLoadStillWanted(LoadArgs* args) {
    if (!args || !args->targetTab) {
        return true;
    }
    if (args->deferLoadingUi) {
        return args->targetTab->pendingFolderLoad == args;
    }
    Str want = args->targetTab->filePath;
    Str got = args->FilePath();
    if (str::EqI(want, got)) {
        return true;
    }
    if (len(want) > 0 && len(got) > 0 && path::IsSame(want, got)) {
        return true;
    }
    return false;
}

// Drop engine/controller produced by a load whose window/tab went away.
static void DiscardFailedAsyncLoad(LoadArgs* args) {
    if (!args) {
        return;
    }
    SafeEngineRelease(&args->engine);
    DeleteOrphanedController(args->win, args->ctrl);
}

static void LoadDocumentAsyncFinish(LoadDocumentAsyncData* d) {
    AutoDelete delData(d);
    OnLoadDocumentThreadFinished();

    auto* args = d->args;
    Str path = args->FilePath();
    EndDocumentLoad(path);
    MainWindow* win = args->win;
    if (!IsLoadTargetValid(args)) {
        DiscardFailedAsyncLoad(args);
        return;
    }
    // forceReuse next/prev can start a newer load into the same tab while this
    // one is still finishing; drop the stale result instead of swapping docs
    if (!IsLoadStillWanted(args)) {
        DiscardFailedAsyncLoad(args);
        return;
    }

    // DisplayModel needs win->cbHandler: create it only on the UI thread after
    // the window is known to still exist (load thread must not touch MainWindow).
    if (!args->ctrl && args->engine) {
        EngineBase* eng = args->engine;
        args->engine = nullptr;
        args->ctrl = CreateControllerForEngineOrFile(eng, path, nullptr, win);
        // CreateControllerForEngineOrFile takes ownership of eng (or releases it)
    }

    if (args->targetTab) {
        args->targetTab->loadStartedAt = 0;
        args->targetTab->loadCopyBytesCopied = -1;
        args->targetTab->loadCopyBytesTotal = 0;
    }
    if (!args->ctrl) {
        if (args->deferLoadingUi) {
            args->targetTab->ClearPendingFolderLoad();
            if (IsCurrentTab(win, args->targetTab)) {
                HwndInvalidate(win->hwndCanvas);
            }
            args->NotifyFinished(LoadResult::Failed);
            return;
        }
        ShowLoadErrorInTab(win, args, path);
        // re-sync win->ctrl with current tab after ShowErrorLoadingNotification
        // which can pump messages and change tab selection
        WindowTab* currTab = win->CurrentTab();
        win->ctrl = currTab ? currTab->ctrl : nullptr;
        args->NotifyFinished(LoadResult::Failed);
        return;
    }
    if (args->targetTab && !IsCurrentTab(win, args->targetTab)) {
        WindowTab* tab = args->targetTab;
        tab->loadState = WindowTab::LoadState::LoadedPending;
        // a background reload of a previously failed tab succeeded
        UpdateTabIsError(tab);
        // a newer load of the same tab replaces one still waiting to attach
        tab->DropPendingLoad();
        tab->pendingLoadArgs = args;
        d->args = nullptr;
        if (!args->deferLoadingUi) {
            args->NotifyFinished(LoadResult::Loaded);
        }
        return;
    }
    args->activateExisting = false;
    if (LoadDocumentFinish(args)) {
        args->NotifyFinished(LoadResult::Loaded);
    }
}

// Network-drive cbx cache copy progress. Stored on the loading tab and
// painted on the canvas when that tab is selected; the elapsed-time timer
// only invalidates and re-reads these fields so it does not replace the
// copy message.
struct CopyProgressUITask {
    WindowTab* targetTab = nullptr;
    LoadArgs* folderLoad = nullptr;
    i64 bytesCopied = 0;
    i64 bytesTotal = 0;
};

static void UpdateCopyProgressUI(CopyProgressUITask* task) {
    AutoDelete delTask(task);
    WindowTab* tab = task->targetTab;
    MainWindow* win = FindMainWindowByTab(tab);
    if (!win || (task->folderLoad && tab->pendingFolderLoad != task->folderLoad)) {
        return;
    }
    ReportIf(tab->win != win);
    tab->loadCopyBytesCopied = task->bytesCopied;
    tab->loadCopyBytesTotal = task->bytesTotal;
    if (IsCurrentTab(win, tab) && (!task->folderLoad || ShowFolderLoadFeedback(tab, GetTickCount64()))) {
        HwndInvalidate(tab->win->hwndCanvas);
    }
}

struct CopyProgressState {
    WindowTab* targetTab = nullptr;
    LoadArgs* folderLoad = nullptr;
};

static void OnFileCopyProgress(CopyProgressState* s, file::CopyProgress* p) {
    if (!s->targetTab) {
        return;
    }
    auto* task = new CopyProgressUITask;
    task->targetTab = s->targetTab;
    task->folderLoad = s->folderLoad;
    task->bytesCopied = p->bytesCopied;
    task->bytesTotal = p->bytesTotal;
    auto fn = MkFunc0<CopyProgressUITask>(UpdateCopyProgressUI, task);
    uitask::Post(fn, "CopyProgress");
    // TestLoadDelay holds the copy while set, so a test sees its progress
    while (AtomicIntGet(&gTestLoadDelayMs) > 0) {
        ::Sleep(20);
    }
}

// Background load thread: create the engine only. Never touch MainWindow* /
// WindowTab* here — the UI thread may CloseWindow/DeleteMainWindow while we
// are in CreateEngineFromFile (ASan heap-use-after-free on win->cbHandler).
// DisplayModel is built on the UI thread in LoadDocumentAsyncFinish.
static void LoadDocumentAsync(LoadDocumentAsyncData* d) {
    auto* args = d->args;
    AtomicIntInc(&gDangerousThreadCount);
    // load threads are reused, so this has to be cleared before we return
    SetLoadThreadFileEBookUI(d->fileEBookUI);
    float previousAspect = EngineMupdfSetEbookLayoutAspect(args->ebookLayoutAspect);
    defer {
        EngineMupdfSetEbookLayoutAspect(previousAspect);
    };
    Str path = args->FilePath();
    EngineBase* engine = args->engine;

    // Network-drive cbx cache copy reports bytes onto the loading tab canvas.
    // targetTab is only used to post UI tasks; FindMainWindowByTab rejects dead tabs.
    CopyProgressState copyState;
    copyState.targetTab = args->targetTab;
    copyState.folderLoad = args->deferLoadingUi ? args : nullptr;
    file::CopyProgressCb copyProgress;
    if (args->targetTab) {
        copyProgress = MkFunc1<CopyProgressState, file::CopyProgress*>(OnFileCopyProgress, &copyState);
    }

    HwndPasswordUI pwdUI(args->hwndPwdParent);
    bool chmInFixedUI = gSettings->chmUI.useFixedPageUI;
    if (!engine) {
        MaybeTestLoadDelay();
        engine = CreateEngineFromFile(path, &pwdUI, chmInFixedUI, copyProgress);
    }
    if (engine && engine->pageCount <= 0) {
        // same guard as CreateControllerForEngineOrFile
        SafeEngineRelease(&engine);
    }
    args->engine = engine;
    // args->ctrl stays null until LoadDocumentAsyncFinish

    SetLoadThreadFileEBookUI(nullptr);

    auto fn = MkFunc0<LoadDocumentAsyncData>(LoadDocumentAsyncFinish, d);
    uitask::Post(fn, "TaskLoadDocumentAsyncFinish");
    AtomicIntDec(&gDangerousThreadCount);
}

// Async auto-reload: the engine loads on a background thread while the old
// document stays visible and interactive, then FinishReloadDocument swaps it
// in on the UI thread.
struct ReloadAsyncData {
    MainWindow* win = nullptr;
    u64 winLifetimeId = 0;
    WindowTab* tab = nullptr;
    u64 tabLifetimeId = 0;
    // lifetimeId of the controller the tab had when the reload started: a
    // different one at finish means the tab shows another document now (or the
    // same file loaded again), so the result is stale
    int oldCtrlLifetimeId = 0;
    Str path;
    float ebookAspect = 0.f;
    // read on the UI thread: the load thread can't walk the file history (#4600)
    // or read gSettings, which a settings reload can free
    FileEBookUI* fileEBookUI = nullptr;
    bool chmInFixedUI = false;
    HWND hwndPwdParent = nullptr;
    EngineBase* engine = nullptr;
    u64 startMs = 0;

    ~ReloadAsyncData() {
        str::Free(path);
        DeleteFileEBookUI(fileEBookUI);
    }
};

static void ReloadDocumentAsyncFinish(ReloadAsyncData* d) {
    MainWindow* win = d->win;
    WindowTab* tab = d->tab;
    bool tabAlive = IsMainWindowValid(win) && win->lifetimeId == d->winLifetimeId && IsWindowTabValid(tab) &&
                    tab->lifetimeId == d->tabLifetimeId;
    if (tabAlive) {
        tab->autoReloadInFlight = false;
    }
    bool sameDoc = tabAlive && tab->ctrl && tab->ctrl->lifetimeId == d->oldCtrlLifetimeId && tab->IsDocLoaded() &&
                   path::IsSame(tab->filePath, d->path);
    if (!sameDoc) {
        SafeEngineRelease(&d->engine);
        delete d;
        return;
    }
    if (!IsCurrentTab(win, tab)) {
        // only the visible tab can swap documents; retry when it is selected
        tab->reloadOnFocus = true;
        SafeEngineRelease(&d->engine);
        delete d;
        return;
    }

    DocController* ctrl = nullptr;
    if (d->engine) {
        EngineBase* eng = d->engine;
        d->engine = nullptr;
        ctrl = CreateControllerForEngineOrFile(eng, d->path, nullptr, win);
    }
    // StartReloadDocumentAsync cleared reloadOnFocus: set again, the file
    // changed while it was loading and what we loaded can be out of date
    bool changedWhileLoading = tab->reloadOnFocus;
    FinishReloadDocument(win, tab, ctrl, true);
    if (changedWhileLoading || !ctrl) {
        // a failed load (e.g. file still being written) is retried on the
        // next change or focus, like the synchronous reload
        tab->reloadOnFocus = true;
    }
    if (changedWhileLoading) {
        SetTimer(win->hwndCanvas, kAutoReloadTimerID, kAutoReloadDelayInMs, nullptr);
    }
    logf("ReloadDocumentAsyncFinish: %s reloaded in %d ms, changed while loading: %d\n", d->path,
         (int)(GetTickCount64() - d->startMs), (int)changedWhileLoading);
    delete d;
}

static void ReloadDocumentAsyncLoad(ReloadAsyncData* d) {
    AtomicIntInc(&gDangerousThreadCount);
    // load threads are reused, so this has to be cleared before we return
    SetLoadThreadFileEBookUI(d->fileEBookUI);
    float previousAspect = EngineMupdfSetEbookLayoutAspect(d->ebookAspect);
    HwndPasswordUI pwdUI(d->hwndPwdParent);
    MaybeTestLoadDelay();
    EngineBase* engine = CreateEngineFromFile(d->path, &pwdUI, d->chmInFixedUI, {});
    if (engine && engine->pageCount <= 0) {
        SafeEngineRelease(&engine);
    }
    d->engine = engine;
    EngineMupdfSetEbookLayoutAspect(previousAspect);
    SetLoadThreadFileEBookUI(nullptr);
    auto fn = MkFunc0<ReloadAsyncData>(ReloadDocumentAsyncFinish, d);
    uitask::Post(fn, "ReloadDocumentAsyncFinish");
    AtomicIntDec(&gDangerousThreadCount);
}

static void StartReloadDocumentAsync(MainWindow* win, WindowTab* tab, bool canAskForPassword) {
    auto* d = new ReloadAsyncData;
    d->win = win;
    d->winLifetimeId = win->lifetimeId;
    d->tab = tab;
    d->tabLifetimeId = tab->lifetimeId;
    d->oldCtrlLifetimeId = tab->ctrl->lifetimeId;
    d->path = str::Dup(tab->filePath);
    d->ebookAspect = EbookLayoutAspectForView(win, d->path, tab->ctrl->GetDisplayMode(), tab->ctrl->GetZoomVirtual());
    d->fileEBookUI = CopyFileEBookUIForPath(d->path);
    d->chmInFixedUI = gSettings->chmUI.useFixedPageUI;
    d->hwndPwdParent = canAskForPassword ? win->hwndFrame : nullptr;
    d->startMs = GetTickCount64();
    tab->autoReloadInFlight = true;
    // set again by a change while loading (ReloadTab); see ReloadDocumentAsyncFinish
    tab->reloadOnFocus = false;
    auto fn = MkFunc0<ReloadAsyncData>(ReloadDocumentAsyncLoad, d);
    RunAsync(fn, StrL("ReloadDocumentAsync"));
}

// height / width of the area a document is displayed in, 0 if not known yet
static float EbookLayoutAspectForWindow(MainWindow* win) {
    if (!win) {
        return 0;
    }
    // A hidden frame is the startup window, which is shown (and maximized) only
    // after the document loads -- its canvas still has the creation size.
    bool canvasIsReal = win->hwndCanvas && HwndIsVisible(win->hwndFrame);
    Rect rc = canvasIsReal ? HwndClientRect(win->hwndCanvas) : Rect();
    if (rc.dx > 0 && rc.dy > 0) {
        return (float)rc.dy / (float)rc.dx;
    }
    // So use the size the window is about to be restored to. That is the frame,
    // not the canvas, so take off the toolbar and tab bar: guessing too tall
    // would leave the page overflowing, which is the whole bug.
    if (gSettings->windowState == WIN_STATE_MAXIMIZED || gSettings->windowState == WIN_STATE_FULLSCREEN) {
        HMONITOR mon = MonitorFromWindow(win->hwndFrame, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(mon, &mi)) {
            rc = ToRect(mi.rcWork);
        }
    } else {
        rc = gSettings->windowPos;
    }
    if (rc.dx < 1 || rc.dy < 1) {
        // nothing remembered (first run): the hidden frame already has the
        // size it will be shown at
        rc = win->hwndFrame ? HwndClientRect(win->hwndFrame) : Rect();
    }
    if (rc.dx < 1 || rc.dy < 1) {
        return 0;
    }
    int chromeDy = 0;
    if (gSettings->showToolbar) {
        chromeDy += DpiScale(40);
    }
    if (SettingsUseTabs()) {
        chromeDy += DpiScale(34);
    }
    rc.dy = std::max(rc.dy - chromeDy, 100);
    return (float)rc.dy / (float)rc.dx;
}

static float EbookLayoutAspectForView(MainWindow* win, Str path, DisplayMode displayMode, float zoom) {
    FileType ft = GuessFileTypeFromName(path, true);
    if (!IsEbookFileType(ft) || displayMode != DisplayMode::SinglePage || zoom != kZoomFitWidth) {
        return 0;
    }
    return EbookLayoutAspectForWindow(win);
}

static float EbookLayoutAspectForLoad(LoadArgs* args, MainWindow* win) {
    Str path = args->FilePath();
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
    if (args->tabState) {
        DisplayMode tabMode = DisplayModeFromString(args->tabState->displayMode, DisplayMode::Automatic);
        float tabZoom = ZoomFromString(args->tabState->zoom, kInvalidZoom);
        if (tabMode != DisplayMode::Automatic) {
            displayMode = tabMode;
        }
        if (tabZoom != kInvalidZoom) {
            zoom = tabZoom;
        }
    }
    if (args->initialDisplayMode != DisplayMode::Automatic) {
        displayMode = args->initialDisplayMode;
    }
    if (args->initialZoom != kInvalidZoom) {
        zoom = args->initialZoom;
    }
    return EbookLayoutAspectForView(win, path, displayMode, zoom);
}

static void MaybeDetachEphemeralHostFile(LoadArgs* args);

static bool RequiresUiThreadForLoad(Str path) {
    FileType kind = GuessFileTypeFromName(path);
    return (!gSettings->chmUI.useFixedPageUI && ChmModel::IsSupportedFileType(kind)) || ShouldUseBrowserView(kind);
}

void StartLoadDocument(LoadArgs* argsIn) {
    if (gCrashOnOpen) {
        log(StrL("LoadDocumentAsync: about to call CrashMe()\n"));
        CrashMe();
    }

    MainWindow* win = argsIn->win;
    bool failEarly = AdjustPathForMaybeMovedFile(argsIn);
    Str path = argsIn->FilePath();
    if (failEarly) {
        if (!argsIn->deferLoadingUi) {
            ShowFileNotFound(win, path, argsIn->noSavePrefs, argsIn->showWin);
        }
        argsIn->NotifyFinished(LoadResult::Failed);
        return;
    }

    if (argsIn->activateExisting) {
        MainWindow* limitWin = argsIn->activateExistingInWindow ? win : nullptr;
        MainWindow* existing = FindMainWindowToActivate(path, limitWin);
        if (existing) {
            existing->Focus();
            argsIn->NotifyFinished(LoadResult::Loaded);
            return;
        }
        // Tab is created only after load finishes; without this, a second open of
        // the same path while a password dialog is up creates a duplicate tab.
        if (IndexOfLoadingFile(path) >= 0) {
            logf("StartLoadDocument: skipping in-flight load of '%s'\n", path);
            argsIn->NotifyFinished(LoadResult::Loaded);
            return;
        }
    }

    win = MaybeCreateWindowForFileLoad(argsIn);
    if (!win) {
        argsIn->NotifyFinished(LoadResult::Failed);
        return;
    }

    MaybeDetachEphemeralHostFile(argsIn);
    path = argsIn->FilePath();
    bool loadOnUiThread = RequiresUiThreadForLoad(path);
    if (loadOnUiThread) {
        argsIn->deferLoadingUi = false;
    }
    // overlap folder listing with the document load so next/prev and the
    // last-page hint are ready without a UI-thread scan
    EnsureNextPrevDirScan(path);

    if (argsIn->deferLoadingUi) {
        argsIn->targetTab = win->CurrentTab();
    } else if (argsIn->targetTab) {
        argsIn->targetTab->ClearPendingFolderLoad();
        argsIn->targetTab->skipHistory = argsIn->skipHistory;
        argsIn->targetTab->loadState = WindowTab::LoadState::Loading;
        if (IsCurrentTab(win, argsIn->targetTab)) {
            HwndInvalidate(win->hwndCanvas);
        }
    } else if (SettingsUseTabs() && !argsIn->forceReuse) {
        if (!win->IsCurrentTabAbout()) {
            SaveCurrentWindowTab(win);
            CloseDocumentInCurrentTab(win, true, false);
        }
        WindowTab* homeTab = HomeTabToReuse(win);
        WindowTab* tab = homeTab ? homeTab : new WindowTab(win);
        tab->SetFilePath(path);
        tab->SetDisplayName(argsIn->DisplayName());
        tab->loadState = WindowTab::LoadState::Loading;
        tab->skipHistory = argsIn->skipHistory;
        argsIn->targetTab = homeTab ? homeTab : AddTabToWindow(win, tab);
        win->currentTabTemp = argsIn->targetTab;
        LoadModelIntoTab(argsIn->targetTab);
        if (homeTab) {
            TabsOnChangedDoc(win);
        }
    } else if (argsIn->forceReuse && win->CurrentTab() && !win->IsCurrentTabAbout()) {
        // This tab shows the standard loading screen while the engine loads.
        WindowTab* tab = win->CurrentTab();
        tab->ClearPendingFolderLoad();
        DeleteOldSelectionInfo(win, true);
        if (!str::EqI(tab->filePath, path)) {
            MarkTabDocumentClosed(tab);
        }
        if (tab->ctrl || win->ctrl) {
            CloseDocumentInCurrentTab(win, true, true);
        }
        tab->SetFilePath(path);
        tab->SetDisplayName(argsIn->DisplayName());
        tab->loadState = WindowTab::LoadState::Loading;
        tab->skipHistory = argsIn->skipHistory;
        tab->loadCopyBytesCopied = -1;
        tab->loadCopyBytesTotal = 0;
        argsIn->targetTab = tab;
        win->currentTabTemp = tab;
        win->ctrl = nullptr;
        SetFrameTitleForTab(tab, false);
        UpdateUiForCurrentTab(win);
        TabsOnChangedDoc(win);
        // show loading UI right away (don't wait for the background thread to start)
        StartLoadingMessageTimer(tab);
        HwndInvalidate(win->hwndCanvas);
        UpdateWindow(win->hwndCanvas);
    } else if (SettingsUseTabs() && win->CurrentTab()) {
        argsIn->targetTab = win->CurrentTab();
        argsIn->targetTab->ClearPendingFolderLoad();
        argsIn->targetTab->skipHistory = argsIn->skipHistory;
        argsIn->targetTab->loadState = WindowTab::LoadState::Loading;
        HwndInvalidate(win->hwndCanvas);
    }

    // A reflow document's page size cannot change after loading. Match it to
    // the window only for the Single Page + Fit Width view that needs one
    // page to fill one screen (#3472); continuous view keeps stable pagination.
    // Compute this here because the load thread must not touch MainWindow.
    argsIn->ebookLayoutAspect = EbookLayoutAspectForLoad(argsIn, win);

    LoadArgs* args = argsIn->CloneForAsync();
    if (args->deferLoadingUi) {
        WindowTab* tab = args->targetTab;
        bool hadFeedback = ShowFolderLoadFeedback(tab, GetTickCount64());
        tab->ClearPendingFolderLoad();
        tab->pendingFolderLoad = args;
        if (hadFeedback) {
            HwndInvalidate(win->hwndCanvas);
        }
    }
    BeginDocumentLoad(path);

    // when using mshtml to display CHM files, we can't load in a thread
    // TODO: that's because we create web control on a thread which
    // violates threading rules and that happens as part of CreateControllerForEngineOrFile()
    // we could probably delay creating web control but that's more complicated
    {
        if (loadOnUiThread) {
            // TODO: repeating the code below
            HwndPasswordUI pwdUI(win->hwndFrame ? win->hwndFrame : nullptr);
            EngineBase* engine = args->engine;
            StartLoadingMessageTimer(args->targetTab);
            args->ctrl = CreateControllerForEngineOrFile(engine, path, &pwdUI, win);
            if (args->targetTab) {
                args->targetTab->loadStartedAt = 0;
                args->targetTab->loadCopyBytesCopied = -1;
                args->targetTab->loadCopyBytesTotal = 0;
            }
            EndDocumentLoad(path);
            // CreateController can pump messages (WebView2 / COM / password UI)
            if (!IsLoadTargetValid(args)) {
                DiscardFailedAsyncLoad(args);
                delete args;
                return;
            }
            if (!args->ctrl) {
                ShowLoadErrorInTab(win, args, path);
                // re-sync win->ctrl with current tab after ShowErrorLoadingNotification
                // which can pump messages and change tab selection
                WindowTab* currTab = win->CurrentTab();
                win->ctrl = currTab ? currTab->ctrl : nullptr;
                args->NotifyFinished(LoadResult::Failed);
                delete args;
                return;
            }
            // Multi-file Open (StartLoadDocuments) selects only the first tab as
            // current. Browser-view loads finish synchronously here; if this tab
            // is not current, defer attach the same way LoadDocumentAsyncFinish
            // does — LoadModelIntoTab will call LoadDocumentFinish later.
            // Without this we ReportIf and drop the controller (crash 8c4d3ae8).
            if (args->targetTab && !IsCurrentTab(win, args->targetTab)) {
                WindowTab* tab = args->targetTab;
                tab->loadState = WindowTab::LoadState::LoadedPending;
                tab->DropPendingLoad();
                tab->pendingLoadArgs = args;
                args->NotifyFinished(LoadResult::Loaded);
                return;
            }
            args->activateExisting = false;
            if (LoadDocumentFinish(args)) {
                args->NotifyFinished(LoadResult::Loaded);
            }
            delete args;
            return;
        }
    }

    auto* data = new LoadDocumentAsyncData;
    data->args = args;
    StartOrQueueLoadDocument(data);
}

void StartLoadDocuments(StrVec& paths, MainWindow* win, bool skipHistory) {
    if (!SettingsUseTabs() || !win) {
        for (Str path : paths) {
            LoadArgs args(path, win);
            args.activateExisting = true;
            args.activateExistingInWindow = win != nullptr;
            args.skipHistory = skipHistory;
            StartLoadDocument(&args);
        }
        return;
    }

    StrVec pathsToLoad;
    for (Str path : paths) {
        if (!DocumentPathExists(path)) {
            LoadArgs args(path, win);
            args.skipHistory = skipHistory;
            StartLoadDocument(&args);
            continue;
        }
        if (FindMainWindowByFile(path, true, win)) {
            continue;
        }
        AppendIfNotExists(&pathsToLoad, path);
    }
    if (pathsToLoad.IsEmpty()) {
        return;
    }
    SortNatural(&pathsToLoad);

    if (!win->IsCurrentTabAbout()) {
        SaveCurrentWindowTab(win);
    }

    WindowTab* homeTab = HomeTabToReuse(win);
    Vec<WindowTab*> tabs;
    for (int i = 0; i < len(pathsToLoad); i++) {
        // the first file takes over an extra Home tab, the others get tabs
        WindowTab* tab = homeTab;
        homeTab = nullptr;
        bool isNewTab = !tab;
        if (isNewTab) {
            tab = new WindowTab(win);
        }
        tab->SetFilePath(pathsToLoad[i]);
        tab->loadState = WindowTab::LoadState::Loading;
        tab->skipHistory = skipHistory;
        bool deferUpdate = i != len(pathsToLoad) - 1;
        VecAppend(tabs, isNewTab ? AddTabToWindow(win, tab, deferUpdate) : tab);
    }
    WindowTab* visibleTab = tabs[0];
    win->tabsCtrl->SetSelected(win->GetTabIdx(visibleTab));
    LoadModelIntoTab(visibleTab);
    TabsOnChangedDoc(win);

    for (int i = 0; i < len(pathsToLoad); i++) {
        LoadArgs args(pathsToLoad[i], win);
        args.targetTab = tabs[i];
        args.skipHistory = skipHistory;
        StartLoadDocument(&args);
    }
}

// OneNote / Outlook extract the attachment to a cache file then need it back
// exclusively to sync. Copy to our open-cache and load that instead (#4705).
static void MaybeDetachEphemeralHostFile(LoadArgs* args) {
    Str path = args->FilePath();
    // TemporaryFileAutoMove: open the copy in TemporaryFileDestDir (#6437)
    TempStr permanent = MaybeAutoCopyTemporaryFile(path);
    if (len(permanent) > 0) {
        args->SetFilePath(permanent);
        return;
    }
    if (!path::IsEphemeralHostFile(path) || IsOpenCachePath(path)) {
        return;
    }
    if (len(args->DisplayName()) == 0) {
        args->SetDisplayName(path::GetBaseNameTemp(path));
    }
    TempStr copy = MaybeCopyEphemeralHostFile(path);
    if (len(copy) == 0) {
        return;
    }
    args->SetFilePath(copy);
}

// reads page count and creates a child element for each page
MainWindow* LoadDocument(LoadArgs* args) {
    if (gCrashOnOpen) {
        log(StrL("LoadDocument: about to call CrashMe()\n"));
        CrashMe();
    }

    Str path = args->FilePath();
    if (args->activateExisting) {
        MainWindow* limitWin = args->activateExistingInWindow ? args->win : nullptr;
        MainWindow* existing = FindMainWindowToActivate(path, limitWin);
        if (existing) {
            existing->Focus();
            return existing;
        }
        // Tab is created only after load finishes; without this, a second open of
        // the same path while a password dialog is up creates a duplicate tab.
        if (IndexOfLoadingFile(path) >= 0) {
            logf("LoadDocument: skipping in-flight load of '%s'\n", path);
            return args->win;
        }
    }

    MainWindow* win = args->win;
    // a lazy tab's file is checked when the tab is selected and loads
    bool failEarly = !args->lazyLoad && AdjustPathForMaybeMovedFile(args);

    // fail fast if the file doesn't exist and there is a window the user
    // has just been interacting with
    if (failEarly) {
        ShowFileNotFound(win, path, args->noSavePrefs, args->showWin);
        return nullptr;
    }

    win = MaybeCreateWindowForFileLoad(args);
    if (!win) {
        return nullptr;
    }

    // an already-open engine (a tab moved to another window) keeps its path
    if (!args->lazyLoad && !args->engine) {
        MaybeDetachEphemeralHostFile(args);
    }
    path = args->FilePath();

    args->ebookLayoutAspect = EbookLayoutAspectForLoad(args, win);
    float previousAspect = EngineMupdfSetEbookLayoutAspect(args->ebookLayoutAspect);
    defer {
        EngineMupdfSetEbookLayoutAspect(previousAspect);
    };

    BeginDocumentLoad(path);
    auto timeStart = TimeGet();
    HwndPasswordUI pwdUI(win->hwndFrame);
    DocController* ctrl = nullptr;
    if (!args->lazyLoad) {
        MaybeTestLoadDelay();
        ctrl = CreateControllerForEngineOrFile(args->engine, path, &pwdUI, win);
        // the controller took the engine (or released it); ~LoadArgs must not
        args->engine = nullptr;
        {
            auto durMs = TimeSinceInMs(timeStart);
            if (ctrl) {
                int nPages = ctrl->PageCount();
                logf("LoadDocument: %.2f ms, %d pages for '%s'\n", (float)durMs, nPages, path);
            } else {
                logf("LoadDocument: failed to load '%s' in %.2f ms\n", path, (float)durMs);
                MarkFileFailedToOpen(path);
            }
        }

        // creating the controller pumps messages (password prompt, progress),
        // so the window can be closed and freed while we were loading
        if (!IsMainWindowValidAndNotClosing(win)) {
            DeleteOrphanedController(win, ctrl);
            EndDocumentLoad(path);
            return nullptr;
        }

        if (!ctrl) {
            EndDocumentLoad(path);
            // ensure window is visible even if loading failed
            // (it may have been created hidden during startup)
            if (!HwndIsVisible(win->hwndFrame)) {
                ShowMainWindow(win, gSettings->windowState);
            }
            ShowLoadErrorInTab(win, args, path);
            // re-sync win->ctrl with current tab: the above can pump messages
            // and change tab selection
            WindowTab* currTab = win->CurrentTab();
            win->ctrl = currTab ? currTab->ctrl : nullptr;
            return win;
        }
    }
    args->ctrl = ctrl;
    MainWindow* result = LoadDocumentFinish(args);
    EndDocumentLoad(path);
    return result;
}

// as in ng: open path in win (or a new window when win is null) with default arguments
MainWindow* LoadDocument(MainWindow* win, Str path) {
    LoadArgs args(path, win);
    return LoadDocument(&args);
}

// First load of a lazy tab (LazyLoading), on a background thread: its file may
// be on a sleeping drive and the UI must stay usable while the drive spins up
static void StartLazyTabLoad(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || tab->IsNonDocumentTab() || tab->IsDocLoaded() || len(tab->filePath) == 0) {
        return;
    }
    LoadArgs args(tab->filePath, win);
    args.forceReuse = true;
    args.noSavePrefs = true;
    args.tabState = tab->tabState;
    StartLoadDocument(&args);
}

// Loads document data into the MainWindow.
void LoadModelIntoTab(WindowTab* tab) {
    if (!tab) {
        return;
    }

    MainWindow* win = tab->win;
    StripGroupOnSelected(win, tab);
    ReadingAutoScrollHideBar(win);
    CloseMeasurement(win);
    ExitContentEdit(win);
    ReadingBarCancelDrag(win);
    // Document content is about to change; drop any page-element / about-page tip
    // so it cannot linger over the new document.
    win->DeleteToolTip();
    // the link-hint overlay and the selection caret belong to the outgoing
    // document
    StopKeyboardLinkFollowing(win);
    StopSelectTextWithKeyboard(win);
    // the tab bar already selected tab but win->ctrl is still the outgoing
    // document; keep CurrentTab() matching win->ctrl until that document is
    // closed (paints, toolbar updates from cancelled placement)
    if (win->ctrl) {
        win->currentTabTemp = FindTabByController(win->ctrl);
    }
    if (gSettings->lazyLoading && win->ctrl && !tab->ctrl && !tab->IsNonDocumentTab() &&
        tab->loadState == WindowTab::LoadState::None) {
        ShowWarningNotification(win, Tr("Loading..."), kNotifNoTimeout);
        // Use ShowMainWindow so SW_SHOW does not drop a pending maximize (#5529)
        ShowMainWindow(win, gSettings->windowState);
        // display the notification ASAP
        win->RedrawAll(true);
    }
    // ShowWindow / RedrawAll can pump messages, potentially destroying win
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    DisplayModel* prevDm = win->AsFixed();
    if (prevDm && win->IsFullScreen()) {
        prevDm->ApplyFullscreenDisplayMode(false);
    }
    // Keep the old page visible until the incoming fixed-page tab paints.
    CanvasClear clear = prevDm && tab->AsFixed() ? CanvasClear::No : CanvasClear::Yes;
    CloseDocumentInCurrentTab(win, true, false, clear);

    win->currentTabTemp = tab;
    win->ctrl = tab->ctrl;

    if (tab->loadState == WindowTab::LoadState::LoadedPending) {
        LoadArgs* args = tab->pendingLoadArgs;
        tab->pendingLoadArgs = nullptr;
        tab->loadState = WindowTab::LoadState::None;
        if (!args->deferLoadingUi) {
            win->ctrl = nullptr;
        }
        bool attached = LoadDocumentFinish(args) != nullptr;
        if (attached) {
            args->NotifyFinished(LoadResult::Loaded);
        }
        delete args;
        if (attached || !IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab)) {
            return;
        }
    }

    // Favorites tab: no document, no viewport — full-area tree via RelayoutFrame
    if (tab->IsFavoritesTab()) {
        InvalidateFindForDocumentChange(win);
        UpdateUiForCurrentTab(win);
        PopulateFavTreeIfNeeded(win);
        // the favorites move from their sidebar panel to the tab's
        AttachSidebarViews(win);
        // force layout: a stale UILayout snapshot would skip RelayoutFrame
        // (blank until re-select)
        win->uiState.layout = {};
        RelayoutFrame(win, true, -1);
        RelayoutSidebarPanel(win->favoritesTabPanel);
        // expand all file groups; start typing in the search box
        if (win->favTreeView) {
            win->favTreeView->ExpandAll();
            RedrawWindow(win->favTreeView->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        EditSetFocus(win->favFilterEdit);
        EditSetCursorPosAtEnd(win->favFilterEdit);
        ReadingAutoScrollSyncToTab(tab);
        return;
    }

    // Find matches / count cache are for the previous tab's document. Drop them
    // before paint (UpdateWindow below). Keeps find box text (#5308); rebuilds
    // all-match highlights if find UI is still open.
    InvalidateFindForDocumentChange(win);

    bool isBrowserTab = win->AsBrowser() != nullptr;
    if (isBrowserTab) {
        // wipe before SetParentHwnd shows the WebView2: the canvas has
        // WS_CLIPCHILDREN, so once the (transparent-background) webview is
        // visible the fill is clipped away and a previous tab's leftover pixels
        // would show through. Closing a tab gets here with the leftover pixels
        // still on the canvas: RemoveTab nulls win->ctrl, which skips the wipe
        // in CloseDocumentInCurrentTab that covers a regular tab switch
        FillCanvasThemeBackground(win->hwndCanvas);
    } else if (win->AsFixed() && win->uiaProvider) {
        // tell UI Automation about content change
        win->uiaProvider->OnDocumentLoad(win->AsFixed());
    }
    // the home page's search edit is a child of the shared canvas and is
    // normally torn down lazily by the canvas WndProc. Over a webview tab the
    // canvas may not receive a message for a long time, leaving the edit (and
    // its "Search %d files" cue) floating over the document
    if (!tab->IsAboutTab()) {
        HomePageHideSearch(win);
    }

    UpdateUiForCurrentTab(win);
    PickAnotherRandomTip();

    if (win->InPresentation()) {
        SetTocVisibility(win, tab->showTocPresentation);
    } else {
        SetTocVisibility(win, tab->showToc);
    }

    // Leaving Favorites tab: restore canvas size/visibility before SetViewPortSize
    // (deferred ScheduleUiUpdate would leave canvas hidden / wrong size).
    win->uiState.layout = {};
    RelayoutFrame(win, true, -1);
    if (tab->IsAboutTab()) {
        HomePageRelayout(win);
    }

    // show the webview only now, when the toolbar/sidebar layout is final:
    // showing it earlier (at the previous tab's canvas geometry) made it
    // visibly jump when e.g. the Home tab has no toolbar or ToC sidebar
    if (win->AsBrowser()) {
        win->AsBrowser()->SetParentWindow(win, win->hwndCanvas);
    }

    DisplayModel* dm = win->AsFixed();
    if (dm) {
        Size viewPort = win->GetViewPortSize();
        if (viewPort.IsEmpty()) {
            // still no canvas (e.g. minimized); skip Relayout that asserts in CalcZoomReal
            logf("LoadModelIntoTab: empty viewport, skipping SetViewPortSize\n");
        } else if (tab->canvasRc != win->canvasRc) {
            win->ctrl->SetViewPortSize(viewPort);
        } else {
            // avoid double setting of scroll state -> it gets triggered by SetViewPortSize();
            dm->SetScrollState(dm->GetScrollState());
        }
        if (dm->InPresentation() != win->InPresentation()) {
            dm->SetInPresentation(win->InPresentation());
        } else if (win->IsFullScreen()) {
            dm->ApplyFullscreenDisplayMode(true);
        }
    } else if (IsBrowserDocController(win->ctrl)) {
        win->ctrl->GoToPage(win->ctrl->CurrentPageNo(), false);
    }
    tab->canvasRc = win->canvasRc;
    HexViewUpdateScrollbars(win);

    win->showSelection = tab->selectionOnPage != nullptr;
    ResetSelectionToolbarDismissed(win);
    if (win->showSelection) {
        ShowSelectionToolbar(win, SelToolbarShow::Settled);
    }
    if (win->uiaProvider) {
        win->uiaProvider->OnSelectionChanged();
    }

    HwndSetFocus(win->hwndFrame);
    if (tab->type == WindowTab::Type::None) {
        logf("LoadModelIntoTab: tab 0x%p has Type::None, skipping reload\n", tab);
    } else if (!tab->IsAboutTab()) {
        if (gSettings->lazyLoading && !tab->ctrl && tab->loadState == WindowTab::LoadState::None) {
            StartLazyTabLoad(win);
        } else if (DecideAutoReload(tab, AutoReloadTrigger::TabFocus) == AutoReloadAction::Reload) {
            AutoReloadDocument(win, true);
        }
    }
    HwndInvalidate(win->hwndCanvas);
    UpdateWindow(win->hwndCanvas);

    // show/hide notifications that are tied to a specific tab
    ShowNotificationsForActiveTab(win->hwndCanvas, tab);
    // CloseDocumentInCurrentTab cleared page-info; restore if still wanted
    ShowPageInfoIfWanted(win);
    StartPendingSearch(win);

    if (IsMainWindowValidAndNotClosing(win)) {
        bool aiChatWas = win->uiState.aiChatVisible;
        AIChatSyncPanelsToCurrentTab(win);
        if (aiChatWas != win->uiState.aiChatVisible) {
            ScheduleUiUpdate(win);
        }
        OnAIChatTabChanged(win);
    }
    if (IsMainWindowValidAndNotClosing(win)) {
        ReadingAutoScrollSyncToTab(tab);
        MaybeAutoOpenAnnotList(tab);
    }
}

void UpdateCursorPositionHelper(MainWindow* win, Point pos, NotificationWnd* wnd) {
    if (ReportIf(!win->AsFixed())) {
        return;
    }
    EngineBase* engine = win->AsFixed()->GetEngine();
    PointF pt = win->AsFixed()->CvtFromScreen(pos);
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

// re-render the document currently displayed in this window
// The frame's non-client strips WM_NCPAINT fills, in window coordinates.
// Left unpainted they show as a white / wrong-color glitch (#5851)
void GetFrameNcStrips(MainWindow* win, Vec<Rect>& out) {
    HWND hwnd = win->hwndFrame;
    // maximized, the client is the whole work area and the non-client area hangs
    // over the monitor's edges: painting it showed on the next monitor (#6259)
    if (IsZoomed(hwnd)) {
        return;
    }
    Rect wr = HwndWindowRect(hwnd);
    Rect cr = HwndClientRect(hwnd);
    // client origin in window coordinates (window DC origin = top-left of frame)
    Point clientScreen = HwndClientToScreen(hwnd, Point(0, 0));
    int clientX = clientScreen.x - wr.x;
    int clientY = clientScreen.y - wr.y;
    int bottomNcTop = clientY + cr.dy;
    int rightNcLeft = clientX + cr.dx;
    if (clientY > 0) {
        VecAppend(out, Rect{0, 0, wr.dx, clientY});
    }
    if (bottomNcTop < wr.dy) {
        VecAppend(out, Rect{0, bottomNcTop, wr.dx, wr.dy - bottomNcTop});
    }
    if (clientX > 0) {
        VecAppend(out, Rect{0, clientY, clientX, bottomNcTop - clientY});
    }
    if (rightNcLeft < wr.dx) {
        VecAppend(out, Rect{rightNcLeft, clientY, wr.dx - rightNcLeft, bottomNcTop - clientY});
    }
}

void MainWindowRerender(MainWindow* win, bool includeNonClientArea) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    // restyle/layout can shrink engine pageCount; paint uses dm page numbers
    dm->SyncWithEngineLayout();
    // don't wait for in-flight renders: dm stays alive and a render that lands
    // after this is either still valid or dropped by the darkModeEpoch check
    gRenderCache->AbortRendering(dm);
    gRenderCache->KeepForDisplayModel(dm, dm);
    if (win->pageThumbs && win->pageThumbs->active) {
        win->pageThumbs->Refresh();
    }
    if (includeNonClientArea) {
        win->RedrawAllIncludingNonClient();
    } else {
        win->RedrawAll(true);
    }
}

// re-render one page (e.g. an annotation on it changed): unlike MainWindowRerender
// leaves the other pages, their thumbnails and the rest of the window alone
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
    if (win->pageThumbs && win->pageThumbs->active) {
        win->pageThumbs->RefreshPage(pageNo);
    }
    HwndInvalidate(win->hwndCanvas);
}

static void RerenderEverything() {
    for (auto* win : gWindows) {
        // rerender the currently displayed tab right away
        MainWindowRerender(win);
        // drop cached renders of the other (non-current) tabs so they
        // get re-rendered with the new colors when switched to (issue #5646)
        DisplayModel* currentDm = win->AsFixed();
        for (WindowTab* tab : win->Tabs()) {
            DisplayModel* dm = tab->AsFixed();
            if (dm && dm != currentDm) {
                // no wait: only reached after darkModeEpoch was bumped, so a
                // render still in flight is discarded when it finishes
                gRenderCache->AbortRendering(dm);
                gRenderCache->FreeForDisplayModel(dm);
            }
        }
    }
}

static void RerenderFixedPage() {
    for (auto* win : gWindows) {
        if (win->AsFixed()) {
            MainWindowRerender(win, true);
        }
    }
}

void UpdateDocumentColors() {
    // unit tests switch themes without a render cache
    if (!gRenderCache) {
        return;
    }
    Color bg;
    Color text = ThemePageRenderColors(bg);
    bool pagesDark = !IsLightColor(bg);
    Color link = ThemePageLinkColor(bg);

    // dark-mode options that also affect rendered pages but not the two
    // cache colors; a change must invalidate cached renders the same way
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

    // abort in-flight renders before restyle drops fz_page (ApplyReflowThemeCss)
    // also drop the engines' cached dark-mode analyses / processed images
    // and regenerate markdown previews (their colors are baked into the html)
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            DisplayModel* dm = tab->AsFixed();
            if (dm) {
                gRenderCache->AbortRendering(dm);
                EngineMupdfInvalidateDarkMode(dm->GetEngine());
                dm->SyncWithEngineLayout();
                if (dm->GetEngine()) {
                    dm->GetEngine()->StartBackgroundChapterLayout();
                }
                continue;
            }
            BrowserDocController* browser = tab->AsBrowser();
            if (browser) {
                browser->UpdateTheme();
            }
        }
    }

    RerenderEverything();
}

void UpdateFixedPageScrollbarsVisibility() {
    bool showOverlayScrollbar = ScrollbarsUseOverlay();
    auto mode = ScrollbarsOverlayMode();
    for (MainWindow* w : gWindows) {
        OverlayScrollbarSetMode(w->overlayScrollV, mode);
        OverlayScrollbarSetMode(w->overlayScrollH, mode);
        // no document (about / empty window): never show bars (issue #6062)
        if (!w->AsFixed()) {
            HideCanvasScrollbars(w);
            continue;
        }
        OverlayScrollbarShow(w->overlayScrollV, showOverlayScrollbar);
        OverlayScrollbarShow(w->overlayScrollH, showOverlayScrollbar);
        // changing the scrollbar mode changes whether window scrollbars reserve
        // canvas space, so the usable viewport changes. Relayout the document
        // (recomputes page layout and window-scrollbar visibility for the new
        // mode), the same way a resize does; RerenderFixedPage() then redraws.
        w->AsFixed()->SetViewPortSize(w->GetViewPortSize());
    }
    RerenderFixedPage();
}

static void OnMenuExit() {
    if (gPluginMode) {
        return;
    }

    for (MainWindow* win : gWindows) {
        if (!CanCloseWindow(win)) {
            return;
        }
    }

    // we want to preserve the session state of all windows,
    // so we save it now
    // since we are closing the windows one by one,
    // CloseWindow() must not save the session state every time
    // (or we will end up with just the last window)
    MarkAllDocumentsClosed();
    ScheduleSaveSettings();
    FlushScheduledSaveSettings();
    gDontSaveSettings = true;
    gAppQuitting = true;

    // CloseWindow removes the MainWindow from gWindows,
    // so use a stable copy for iteration
    Vec<MainWindow*> toClose = gWindows;
    for (MainWindow* win : toClose) {
        CloseWindow(win, true, false);
    }
    // a window whose unsaved-changes prompt was cancelled stays open; keep
    // saving its settings
    if (len(gWindows) > 0) {
        gDontSaveSettings = false;
        gAppQuitting = false;
    }
}

// quit by going through the same path as CmdExit so that windows close
// their tabs before ~MainWindow (a raw PostQuitMessage leaves tabs open
// and trips TabCount() > 0 in the WinMain cleanup loop)
void PostAppExit() {
    if (len(gWindows) == 0) {
        PostQuitMessage(0);
        return;
    }
    PostMessageW(gWindows[0]->hwndFrame, WM_COMMAND, CmdExit, 0);
}

// closes a document inside a MainWindow and optionally turns it into
// about window (set keepUIEnabled if a new document will be loaded
// into the tab right afterwards and ReplaceDocumentInCurrentTab would revert
// the UI disabling afterwards anyway)
static void CloseDocumentInCurrentTab(MainWindow* win, bool keepUIEnabled, bool deleteModel, CanvasClear clear) {
    // tear down any in-place form-field edit before the model/engine goes away,
    // so the overlay's widget pointer can't dangle (cancel: don't write/re-render
    // a document that's being closed or reloaded)
    CommitFormFieldEdit(false);
    // a tab switch clears the selection below, which would drop typed contents
    if (IsEditingAnnotContents(win)) {
        EndAnnotContentsEdit(true);
    }
    CloseMeasurement(win);
    ExitContentEdit(win);
    CancelAnnotationPlacement(win);
    // signing writes into this document's engine; a tab switch or close would
    // leave the hidden placement dialog aimed at a dead model
    CloseSignDocumentDialog(win);
    bool wasntFixed = !win->AsFixed();
    // the canvas HWND is shared across tabs; wipe leftover page pixels so a
    // following markdown/CHM tab cannot flash this document on resize
    if (!wasntFixed && clear == CanvasClear::Yes) {
        FillCanvasThemeBackground(win->hwndCanvas);
    }
    if (win->AsBrowser()) {
        win->AsBrowser()->RemoveParentWindow();
    }
    ClearTocBox(win);
    ClearSidebarThumbnails(win);
    // stop render threads before waiting on find: they hold pagesLock/renderLock
    // that the find thread needs for text extraction (issue: stress-test hang in
    // AbortFinding while RenderCacheThread holds engine locks).
    //
    // Only actually wait for them when there is a find to wait on. With no find
    // running this call has nothing to protect -- the model outlives us here
    // (deleteModel callers free it later, and ~DisplayModel does its own
    // CancelRenderingBlocking()) -- and blocking on an in-flight image decode froze the
    // UI for the length of the decode on every tab switch.
    if (DisplayModel* dm = win->AsFixed()) {
        bool findRunning = win->findThread || win->findCountThread;
        if (findRunning) {
            gRenderCache->CancelRenderingBlocking(dm);
        } else {
            gRenderCache->AbortRendering(dm);
        }
    }
    AbortFinding(win, true);

    ClearMouseState(win);
    EndPdfEditOperation(win);
    win->annotationUnderCursor = nullptr;
    win->annotationBeingDragged = nullptr;
    win->annotationBeingResized = false;

    win->fwdSearchMark.show = false;
    VecReset(win->findFlash.rects);
    // hide the citation-hover popup and cancel a pending hover: it
    // belongs to the document being closed / replaced
    RefHoverHide(win->refHover, win->hwndCanvas);
    if (win->uiaProvider) {
        win->uiaProvider->OnDocumentUnload();
    }
    win->ctrl = nullptr;
    WindowTab* currentTab = win->CurrentTab();
    if (currentTab) {
        currentTab->selectedAnnotation = nullptr;
        bool hadReading = !deleteModel && (GetReadAloudSourceTab() == currentTab || CanContinueReadAloud(currentTab));
        ResetReadAloudStateForTab(currentTab);
        if (hadReading && win->hwndCanvas) {
            ShowTemporaryNotification(win, Tr("Reading stopped"), 2000);
        }
        // Compact toolbar / filter list hold non-owning Annotation* into the
        // engine about to die.
        if (deleteModel) {
            CloseAnnotationUiForTab(currentTab);
        }
    }
    if (deleteModel) {
        if (currentTab) {
            DeleteControllerAsync(currentTab->ctrl);
            currentTab->ctrl = nullptr;
            FileWatcherUnsubscribe(currentTab->watcher);
            currentTab->watcher = nullptr;
        }
    } else {
        win->currentTabTemp = nullptr;
    }
    RemoveNotificationsForGroup(win, kNotifActionResponse);
    RemoveNotificationsForGroup(win, kNotifPageInfo);
    RemoveNotificationsForGroup(win, kNotifCursorPos);
    RemoveNotificationsForGroup(win, kNotifZoomOrView);

    // Tab/document change aborts any in-progress drag/select. Without releasing
    // capture, LoadModelIntoTab left the canvas capturing the mouse after the
    // previous tab's button-down (cf. OnSelectionStop).
    win->mouseAction = MouseAction::None;
    CanvasSetCapture(win, false);

    DeletePropertiesWindow(win->hwndFrame);

    {
        // on 3.4.6 we would call DeleteOldSelectionInfo()
        // but it wouldn't delete tab->selectionOnPage because
        // win->currentTab was null. In 3.5 we changed
        // to win->GetCurrentTab() which always returns something
        // other calls to DeleteOldSelectionInfo() might
        // incorrectly clear tab->selectionOnPage
        win->showSelection = false;
        win->selectionMeasure = SizeF();
    }

    if (!keepUIEnabled) {
        SetTocVisibility(win, false);
        ToolbarUpdateStateForWindow(win, true);
        UpdateToolbarPageText(win, 0);
        UpdateToolbarFindText(win);
        UpdateFindbox(win);
        UpdateTabWidth(win);
        win->currPageNo = 0;
        // NoHomeTab empty window never goes through UpdateUiForCurrentTab
        // (that path needs a CurrentTab). Drop the last document's page
        // number and scrollbars (issue #6062).
        if (win->pageEdit) {
            win->pageEdit->SetIsEnabled(false);
            win->pageEdit->SetText({});
        }
        if (win->chapterEdit) {
            win->chapterEdit->SetIsEnabled(false);
            win->chapterEdit->SetText({});
        }
        if (wasntFixed) {
            // restore the full menu and toolbar
            RebuildMenuBarForWindow(win);
            ShowOrHideToolbar(win);
        }
        HideCanvasScrollbars(win);
        win->RedrawAllIncludingNonClient();
        HwndSetText(win->hwndFrame, Str(kSumatraWindowTitle));
        ReportIf(win->TabCount() != 0 || win->CurrentTab());
    }

    // Note: this causes https://code.google.com/archive/p/sumatrapdf/issues/2702. For whatever reason
    // edit ctrl doesn't receive WM_KILLFOCUS if we do SetFocus() here, even if we call SetFocus() later on
    // HwndSetFocus(win->hwndFrame);
}

static void ShowSavedAnnotationsNotification(HWND hwndParent, Str path) {
    str::Builder msg;
    msg.Append(fmt(Tr("Saved annotations to '%s'").s, path));
    NotificationCreateArgs nargs;
    nargs.hwndParent = hwndParent;
    nargs.font = GetDefaultGuiFont();
    nargs.timeoutMs = 5000;
    nargs.msg = ToStr(msg);
    nargs.plainText = true; // `path` is not ours, don't parse it as tip markup
    ShowNotification(nargs);
}

static void ShowSavedAnnotationsFailedNotification(HWND hwndParent, Str path, Str mupdfErr) {
    str::Builder msg;
    msg.Append(fmt(Tr("Failed to save '%s': %s").s, path, mupdfErr));
    // both `path` and the mupdf error come from the document, so no markup
    ShowPlainWarningNotification(hwndParent, ToStr(msg), 0);
}

struct ShowErrorData {
    WindowTab* tab;
    Str path;
};

// signing can pump messages (smart card PIN prompt), so the tab may be gone
static void ShowSaveAnnotationError(ShowErrorData* d, Str err) {
    MainWindow* win = FindMainWindowByTab(d->tab);
    if (!win) {
        return;
    }
    ShowSavedAnnotationsFailedNotification(win->hwndCanvas, d->path, err);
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
    engine->AddRef();
    AutoCall releaseEngine(SafeEngineRelease<EngineBase>, &engine);
    Str path = engine->FilePath();
    tab->ignoreNextAutoReload = true;
    ShowErrorData data{tab, path};
    auto fn = MkFunc1(ShowSaveAnnotationError, &data);
    bool ok = EngineMupdfSaveUpdated(engine, {}, fn);
    if (GetLiveTabEngine(tab, &win) != engine) {
        return ok;
    }
    if (!ok) {
        tab->ignoreNextAutoReload = false;
        return false;
    }
    ShowSavedAnnotationsNotification(win->hwndCanvas, path);

    ReloadDocument(win, false);
    // Re-arm: the save notifies the file watcher, which schedules an auto-reload.
    // We already reloaded above; skip that one watcher event so we do not open
    // the PDF twice (and race background work against a just-rewritten file).
    tab->ignoreNextAutoReload = true;
    return true;
}

static void InvokeInverseSearch(WindowTab* tab) {
    if (!tab) {
        return;
    }
    if (!gSettings->enableTeXEnhancements) {
        return;
    }
    MainWindow* win = tab->win;
    Point pt = HwndGetCursorPos(win->hwndCanvas);
    OnInverseSearch(win, pt.x, pt.y);
}

// ask where to save a copy of the PDF that keeps the view's trim (#6520)
static void SaveTrimmedPagesAs(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab || !CanSaveTrimmedPages(win)) {
        return;
    }
    WCHAR dstFileName[MAX_PATH + 1]{};
    TempStr suggested = TrimmedPagesPathTemp(tab->filePath);
    wstr::BufSet(WStr(dstFileName, dimof(dstFileName)), ToWStrTemp(suggested));

    TempStr filter = fmt("%s\1*.pdf\1\1*.*\1", Tr("PDF documents"));
    str::TransCharsInPlace(filter, StrL("\1"), StrL("\0"));
    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = win->hwndFrame;
    ofn.lpstrFile = dstFileName;
    ofn.nMaxFile = dimof(dstFileName);
    ofn.lpstrFilter = CWStrTemp(filter);
    ofn.nFilterIndex = 1;
    ofn.lpstrDefExt = L".pdf";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!(TakeTestSaveFileName(&ofn) || GetSaveFileNameW(&ofn))) {
        return;
    }
    // the dialog pumps messages: the tab may be gone
    if (!IsMainWindowValid(win) || win->CurrentTab() != tab) {
        return;
    }
    TempStr dstPath = ToUtf8Temp(dstFileName);
    if (path::IsSame(dstPath, tab->filePath)) {
        // the open file can't be replaced while it's read from
        ShowTemporaryNotification(win, Tr("Failed to save a file"));
        return;
    }
    SaveTrimmedPages(win, dstPath);
}

// returns true if saved successully
bool SaveAnnotationsToMaybeNewPdfFile(WindowTab* tab) {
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
    EngineBase* engineBeforeDialog = engine;
    engineBeforeDialog->AddRef();
    AutoCall releaseEngine(SafeEngineRelease<EngineBase>, &engineBeforeDialog);
    WCHAR dstFileName[MAX_PATH + 1]{};

    OPENFILENAME ofn{};
    str::Builder fileFilter;
    fileFilter.Reserve(256);
    fileFilter.Append(Tr("PDF documents"));
    fileFilter.Append(StrL("\1*.pdf\1"));
    fileFilter.Append(StrL("\1*.*\1"));
    Str fileFilterStr = ToStr(fileFilter);
    str::TransCharsInPlace(fileFilterStr, StrL("\1"), StrL("\0"));
    WCHAR* fileFilterW = CWStrTemp(fileFilterStr);

    TempStr srcFileName = str::DupTemp(engine->FilePath());
    // Seed the dialog with "foo Copy.pdf" so Save doesn't overwrite the source
    // unless the user deliberately picks the original name. For our copy of an
    // Outlook / OneNote attachment, just the name: not our cache folder (#6435)
    TempStr seed = IsOpenCachePath(srcFileName) ? path::GetBaseNameTemp(srcFileName) : srcFileName;
    TempStr noExt = path::GetPathNoExtTemp(seed);
    TempStr ext = path::GetExtTemp(srcFileName);
    TempStr suggested = fmt("%s Copy%s", noExt, ext);
    TempWStr suggestedW = ToWStrTemp(suggested);
    wstr::BufSet(WStr(dstFileName, dimof(dstFileName)), suggestedW);

    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = win->hwndFrame;
    ofn.lpstrFile = dstFileName;
    ofn.nMaxFile = dimof(dstFileName);
    ofn.lpstrFilter = fileFilterW;
    ofn.nFilterIndex = 1;
    // ofn.lpstrTitle = Tr("Rename To");
    // ofn.lpstrInitialDir = initDir;
    ofn.lpstrDefExt = L".pdf";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    bool ok = (TakeTestSaveFileName(&ofn) || GetSaveFileNameW(&ofn));
    if (!ok) {
        return false;
    }

    // The file dialog pumps messages. The original tab might have been closed,
    // switched away from, or reloaded with a different engine while it was open.
    engine = GetLiveTabEngine(tab, &win);
    if (!engine || engine != engineBeforeDialog || !IsCurrentTab(win, tab) ||
        !str::Eq(engine->FilePath(), srcFileName)) {
        return false;
    }
    TempStr dstFilePath = ToUtf8Temp(dstFileName);
    bool savingToExisting = path::IsSame(dstFilePath, srcFileName);
    if (savingToExisting) {
        return SaveAnnotationsToExistingFile(tab);
    }

    ShowErrorData data{tab, dstFilePath};
    auto fn = MkFunc1(ShowSaveAnnotationError, &data);
    ok = EngineMupdfSaveUpdated(engine, dstFilePath, fn);
    if (!ok || GetLiveTabEngine(tab, &win) != engine) {
        return ok;
    }

    // Capture selection before the engine (and Annotation*) is torn down.
    SavedAnnotSel sel = CaptureSelectedAnnotation(tab);
    CloseAnnotationUiForTab(tab);

    UpdateTabFileDisplayStateForTab(tab);
    CloseDocumentInCurrentTab(win, true, true);
    HwndSetFocus(win->hwndFrame);

    TempStr newPath = path::NormalizeTemp(dstFilePath);
    // TODO: this should be 'duplicate FileInHistory"
    RenameFileInHistory(srcFileName, newPath);

    LoadArgs args(newPath, win);
    args.forceReuse = true;
    LoadDocument(&args);

    ShowSavedAnnotationsNotification(win->hwndCanvas, newPath);
    if (sel.valid) {
        Annotation* match = FindMatchingAnnotation(tab, sel);
        SetSelectedAnnotation(tab, match);
    }
    return true;
}

enum class SaveChoice {
    Discard,
    SaveNew,
    SaveExisting,
    Cancel,
};

// -dbg-control's TestFailSavePrompt
bool gTestFailSavePrompt = false;

static SaveChoice ShouldSaveAnnotationsDialog(HWND hwndParent, Str filePath) {
    TempStr fileName = path::GetBaseNameTemp(filePath);
    TempStr mainInstrA = fmt(Tr("Unsaved changes in '%s'").s, fileName);
    WCHAR* mainInstr = CWStrTemp(mainInstrA);
    auto content = Tr("Save changes?");

    constexpr int kBtnIdDiscard = 100;
    constexpr int kBtnIdSaveToExisting = 101;
    constexpr int kBtnIdSaveToNew = 102;
    // constexpr int kBtnIdCancel = 103;
    TASKDIALOGCONFIG dialogConfig{};
    TASKDIALOG_BUTTON buttons[4];

    buttons[0].nButtonID = kBtnIdSaveToExisting;
    auto s = Tr("&Save to existing PDF");
    buttons[0].pszButtonText = CWStrTemp(s);
    buttons[1].nButtonID = kBtnIdSaveToNew;
    s = Tr("Save to &new PDF");
    buttons[1].pszButtonText = CWStrTemp(s);
    buttons[2].nButtonID = kBtnIdDiscard;
    s = Tr("&Discard changes");
    buttons[2].pszButtonText = CWStrTemp(s);
    buttons[3].nButtonID = IDCANCEL;
    s = Tr("&Cancel");
    buttons[3].pszButtonText = CWStrTemp(s);

    DWORD flags =
        TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_ENABLE_HYPERLINKS | TDF_POSITION_RELATIVE_TO_WINDOW;
    if (trans::IsCurrLangRtl()) {
        flags |= TDF_RTL_LAYOUT;
    }
    dialogConfig.cbSize = sizeof(TASKDIALOGCONFIG);
    s = Tr("Unsaved changes");
    dialogConfig.pszWindowTitle = CWStrTemp(s);
    dialogConfig.pszMainInstruction = mainInstr;
    dialogConfig.pszContent = CWStrTemp(content);
    dialogConfig.nDefaultButton = IDCANCEL;
    dialogConfig.dwFlags = (TASKDIALOG_FLAGS)flags;
    dialogConfig.cxWidth = 0;
    dialogConfig.pfCallback = nullptr;
    dialogConfig.dwCommonButtons = 0;
    dialogConfig.cButtons = dimof(buttons);
    dialogConfig.pButtons = &buttons[0];
    dialogConfig.pszMainIcon = TD_INFORMATION_ICON;
    dialogConfig.hwndParent = hwndParent;

    int buttonPressedId = 0;

    HRESULT hr = E_FAIL;
    if (gTestFailSavePrompt) {
        gTestFailSavePrompt = false;
    } else {
        hr = TaskDialogIndirect(&dialogConfig, &buttonPressedId, nullptr, nullptr);
    }
    ReportIf(hr == E_INVALIDARG);
    // no answer is not "discard": keep the document open with its changes
    if (hr != S_OK) {
        logf("ShouldSaveAnnotationsDialog: TaskDialogIndirect failed with 0x%x\n", (uint)hr);
        return SaveChoice::Cancel;
    }
    switch (buttonPressedId) {
        case kBtnIdSaveToExisting:
            return SaveChoice::SaveExisting;
        case kBtnIdSaveToNew:
            return SaveChoice::SaveNew;
        case kBtnIdDiscard:
            return SaveChoice::Discard;
        case IDCANCEL:
            return SaveChoice::Cancel;
    }
    ReportIf(true);
    return SaveChoice::Cancel;
}

// if returns true, can proceed with closing
// if returns false, should cancel closing
// false if the user canceled (don't proceed with closing/replacing the doc)
bool MaybeSaveAnnotations(WindowTab* tab) {
    if (!tab) {
        return true;
    }
    // text typed into a free text box is not in the document until committed;
    // teardown would commit it only after this prompt, into a closing engine
    if (tab->win && IsEditingFreeTextInPlace(tab->win)) {
        EndFreeTextInPlaceEdit(true);
    }
    // TODO: hacky because CloseCurrentTab() can call CloseWindow() and
    // they both ask to save annotations
    // Could determine in CloseCurrentTab() if will CloseWindow() and
    // not ask
    if (tab->askedToSaveAnnotations) {
        return true;
    }

    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return true;
    }
    EngineBase* engine = dm->GetEngine();
    // shouldn't really happen but did happen.
    // don't block stress testing if opening a document flags it hasving unsaved annotations
    if (IsStressTesting()) {
        return true;
    }
    // if the file no longer exists (e.g. USB removed, network drive disconnected),
    // don't try to access it - engine uses memory-mapped I/O and accessing
    // pages of a gone file causes EXCEPTION_IN_PAGE_ERROR
    auto filePath = dm->GetFilePath();
    if (!file::Exists(filePath)) {
        logf("MaybeSaveAnnotations: file '%s' no longer exists, skipping\n", filePath);
        return true;
    }
    bool shouldConfirm = EngineHasUnsavedAnnotations(engine);
    if (!shouldConfirm) {
        return true;
    }
    tab->askedToSaveAnnotations = true;
    MainWindow* win = tab->win;
    EngineBase* engineBeforeDialog = engine;
    engineBeforeDialog->AddRef();
    AutoCall releaseEngine(SafeEngineRelease<EngineBase>, &engineBeforeDialog);
    auto choice = ShouldSaveAnnotationsDialog(win->hwndFrame, dm->GetFilePath());
    // The dialog pumps messages; validate tab itself, not just its former window.
    // A tab can be closed or its engine replaced while the window stays alive.
    win = FindMainWindowByTab(tab);
    if (!win) {
        return true;
    }
    engine = tab->GetEngine();
    if (!engine || engine != engineBeforeDialog) {
        tab->askedToSaveAnnotations = false;
        return false;
    }
    switch (choice) {
        case SaveChoice::Discard:
            return true;
        case SaveChoice::SaveNew: {
            if (!EngineHasUnsavedAnnotations(engine)) {
                return true;
            }
            bool didSave = SaveAnnotationsToMaybeNewPdfFile(tab);
            if (!didSave) {
                tab->askedToSaveAnnotations = false;
            }
            return didSave;
        }
        case SaveChoice::SaveExisting: {
            if (!EngineHasUnsavedAnnotations(engine)) {
                return true;
            }
            Str path = engine->FilePath();
            ShowErrorData data{tab, path};
            auto fn = MkFunc1(ShowSaveAnnotationError, &data);
            bool didSave = EngineMupdfSaveUpdated(engine, {}, fn);
            if (!didSave) {
                // fn reported the error. Don't close: that would discard the
                // annotations. Re-arm the prompt so the user can retry or pick
                // Discard, same as the SaveNew case above.
                tab->askedToSaveAnnotations = false;
                return false;
            }
        } break;
        case SaveChoice::Cancel:
            tab->askedToSaveAnnotations = false;
            return false;
        default:
            ReportIf(true);
    }
    return true;
}

// Answer the "Unsaved changes" prompt for tab without showing it (tests).
// Discard leaves the changes in memory but lets the tab close silently.
bool ResolveUnsavedChanges(WindowTab* tab, UnsavedChangesAction action, Str newPath) {
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    if (!engine || !EngineHasUnsavedAnnotations(engine)) {
        return true;
    }
    switch (action) {
        case UnsavedChangesAction::Discard:
            tab->askedToSaveAnnotations = true;
            return true;
        case UnsavedChangesAction::SaveExisting:
            tab->ignoreNextAutoReload = true;
            return EngineMupdfSaveUpdated(engine, {}, {});
        case UnsavedChangesAction::SaveNew:
            return EngineMupdfSaveUpdated(engine, newPath, {});
    }
    return false;
}

void CloseTab(WindowTab* tab, bool quitIfLast) {
    if (!tab) {
        return;
    }
    MainWindow* win = tab->win;
    if (!TabStillInWindow(win, tab)) {
        return;
    }
    logf("CloseTab: tab: 0x%p win: 0x%p, hwndFrame: 0x%x, quitIfLast: %d, dm: 0x%p\n", tab, win, win->hwndFrame,
         (int)quitIfLast, tab->AsFixed());

    AbortFinding(win, true);
    if (!TabStillInWindow(win, tab)) {
        return;
    }
    // Dismiss find UI when closing the active tab so floating results from that
    // document cannot be clicked after a different tab is shown (issue #5807).
    // Tab switches already call HideFindBar via SaveCurrentWindowTab.
    // Same for the floating selection/highlight toolbar: it holds a tab*
    // and would otherwise stay on screen after the tab is gone.
    if (IsCurrentTab(win, tab)) {
        HideFindBar(win);
        HideSelectionToolbar(win);
        HideAnnotationHoverOverlay(win);
        // cancel now, while win->ctrl still matches this tab: RemoveTab nulls
        // win->ctrl before LoadModelIntoTab cancels it, and the toolbar update
        // would then see the newly selected tab loaded but no win->ctrl
        CancelAnnotationPlacement(win);
        if (!TabStillInWindow(win, tab)) {
            return;
        }
    }
    RemoveNotificationsForGroup(win, kNotifPageInfo);
    RemoveNotificationsForGroup(win, kNotifAnnotation);
    RemoveNotificationsForGroup(win, kNotifZoomOrView);
    RemoveNotificationsForTab(tab);

    RememberRecentlyClosedDocument(tab->filePath);

    // TODO: maybe should have a way to over-ride this for unconditional close?
    bool canClose = MaybeSaveAnnotations(tab);
    if (!canClose) {
        return;
    }
    MarkTabDocumentClosed(tab);
    // MaybeSaveAnnotations() can show a dialog that pumps messages.
    // During message pumping, the window might be destroyed
    // (e.g., WM_DESTROY from a plugin host). If so, everything
    // is already cleaned up by the reentrant CloseWindow().
    // Nested DDE CloseAllTabs can also remove this tab without destroying win
    // (last window, quitIfLast=false clears isBeingClosed after TabsOnCloseWindow).
    if (!TabStillInWindow(win, tab)) {
        return;
    }

    // Stop eventual TTS reading. The full reset (rather than just
    // StopReadAloudIfSourceTab) also drops the pointers to this tab held by the
    // playback bar and the session, which is about to be a dangling one
    ResetReadAloudStateForTab(tab);
    ReadingAutoScrollForgetTab(tab);
    ReadingBarForgetTab(tab);
    if (!TabStillInWindow(win, tab)) {
        return;
    }

    // closing a Home tab isn't "the last document is gone": see below
    bool closedHome = tab->IsAboutTab();
    int tabCount = win->TabCount();
    if (tabCount == 1 || (tabCount == 0 && quitIfLast)) {
        if (CanCloseWindow(win)) {
            CloseWindow(win, quitIfLast, false);
            return;
        }
    } else {
        ReportIf(gPluginMode && !VecContains(gWindows, win));
        // RemoveTab no-ops if a nested close already unlinked this tab; do not
        // delete a tab we no longer own.
        if (win->GetTabIdx(tab) < 0) {
            return;
        }
        RemoveTab(tab);
        // RemoveTab -> LoadModelIntoTab can pump messages, potentially destroying win
        // and its cbHandler. Since tab was already removed from win's tab list,
        // ~MainWindow won't delete it, so we must delete it here.
        // Null out cb to prevent dangling pointer access in ~DisplayModel.
        if (!IsMainWindowValid(win)) {
            if (tab->ctrl) {
                tab->ctrl->cb = nullptr;
            }
            delete tab;
            return;
        }
        delete tab;
    }

    if (!IsMainWindowValid(win)) {
        return;
    }

    tabCount = win->TabCount();
    WindowTab* lastTab = (tabCount == 1) ? win->GetTab(0) : nullptr;
    if (lastTab && lastTab->type == WindowTab::Type::About && !closedHome) {
        // showing only home page tab so remove it
        // if there are other windows, close this one
        if (len(gWindows) > 1) {
            CloseWindow(win, false, false);
        } else {
            tab = win->GetTab(0);
            // re-use quitIfLast logic
            CloseTab(tab, quitIfLast);
            return;
        }
    }

    ScheduleSaveSettings();
}

// closes the current tab, selecting the next one
// if there's only a single tab left, the window is closed if there
// are other windows, else the Frequently Read page is displayed
void CloseCurrentTab(MainWindow* win, bool quitIfLast) {
    WindowTab* tab = win->CurrentTab();
    logf("CloseCurrentTab: tab: 0x%p win: 0x%p, hwndFrame: 0x%x, quitIfLast: %d\n", tab, win, win->hwndFrame,
         (int)quitIfLast);
    if (tab) {
        CloseTab(tab, quitIfLast);
    } else {
        // Close tabless Frequently Read/About page
        CloseWindow(win, true, false);
    }
}

// a print job is running and was not asked to stop
static bool IsPrintInProgress(MainWindow* win) {
    if (!win || !win->printThread || AtomicBoolGet(&win->printCanceled)) {
        return false;
    }
    return WaitForSingleObject(win->printThread, 0) == WAIT_TIMEOUT;
}

bool CanCloseWindow(MainWindow* win) {
    if (!win) {
        return false;
    }
    // a plugin window should only be closed when its parent is destroyed
    if (gPluginMode && !VecContains(gWindows, win)) {
        return false;
    }

    if (IsPrintInProgress(win)) {
        UINT flags = MB_ICONEXCLAMATION | MB_YESNO | MbRtlReadingMaybe();
        auto caption = Tr("Printing in progress.");
        auto msg = Tr("Printing is still in progress. Abort and quit?");
        int res = MsgBox(win->hwndFrame, msg, caption, flags);
        if (IDNO == res) {
            return false;
        }
    }

    return true;
}

/* Close the documents associated with window 'hwnd'.
   Closes the window unless this is the last window in which
   case it switches to empty window and disables the "File\Close"
   menu item. */
void CloseWindow(MainWindow* win, bool quitIfLast, bool forceClose) {
    if (!win) {
        return;
    }
    // guard against reentrant CloseWindow calls triggered by Windows theme
    // system message pumping (uxtheme.dll). The forceClose=true path from
    // WM_DESTROY is the expected reentrant cleanup and must still proceed.
    if (win->isBeingClosed && !forceClose) {
        return;
    }
    logf("CloseWindow: win: 0x%p, hwndFrame: 0x%x, quitIfLast: %d, forceClose: %d\n", win, win->hwndFrame,
         (int)quitIfLast, (int)forceClose);
    win->isBeingClosed = true;
    ReportIf(forceClose && !quitIfLast);
    if (forceClose) {
        quitIfLast = true;
    }

    // when used as an embedded plugin, closing should happen automatically
    // when the parent window is destroyed (cf. WM_DESTROY)
    if (gPluginMode && !VecContains(gWindows, win) && !forceClose) {
        win->isBeingClosed = false;
        return;
    }

    AbortFinding(win, true);
    AbortPrinting(win);

    for (auto& tab : win->Tabs()) {
        if (tab->AsFixed()) {
            tab->AsFixed()->pauseRendering = true;
        }
    }

    if (win->InPresentation()) {
        ExitFullScreen(win);
    }

    bool canCloseWindow = true;
    for (auto& tab : win->Tabs()) {
        bool canCloseTab = MaybeSaveAnnotations(tab);
        if (!canCloseTab) {
            canCloseWindow = false;
        }
        // MaybeSaveAnnotations() can show a dialog that pumps messages.
        // During message pumping, the window might be destroyed by a
        // reentrant CloseWindow() call (e.g., from WM_DESTROY).
        if (!IsMainWindowValid(win)) {
            return;
        }
    }

    // TODO: should be more intelligent i.e. close the tabs we can and only
    // leave those where user cancelled closing
    // would have to remember a list of tabs to not close above
    // if list not empty, only close the tabs not on the list
    if (!canCloseWindow) {
        win->isBeingClosed = false;
        // the tabs stay open: ask again on their next close, even those
        // answered with Discard above
        for (auto& tab : win->Tabs()) {
            tab->askedToSaveAnnotations = false;
            if (tab->AsFixed()) {
                tab->AsFixed()->pauseRendering = false;
            }
        }
        return;
    }

    for (WindowTab* tab : win->Tabs()) {
        MarkTabDocumentClosed(tab);
    }
    RememberClosedWindow(win);
    SyncTabGroup(win);
    // Stop eventual TTS reading
    StopReadAloudIfSourceWindow(win);
    bool lastWindow = (1 == len(gWindows));
    if (lastWindow && quitIfLast) {
        gAppQuitting = true;
    }
    // if not the last window, save after the window is removed from gWindows
    // (so its now-closed state isn't re-saved); via defer so it also runs on the
    // reentrant early-return path below (#5418, #5668)
    bool saveAfterClose = !lastWindow;
    defer {
        if (saveAfterClose) {
            ScheduleSaveSettings();
        }
    };
    // RememberDefaultWindowPosition becomes a no-op once the window is hidden
    RememberDefaultWindowPosition(win);
    // Persist before ShowWindow(SW_HIDE): hiding can pump WM_DESTROY and
    // return with win already freed, which skipped this save and dropped
    // ScheduleSaveSettings posts (home-page history / view mode).
    if (lastWindow) {
        ScheduleSaveSettings();
        FlushScheduledSaveSettings();
    }
    // hide the window before tearing down (closing seems slightly faster that way)
    if (!lastWindow || quitIfLast) {
        ShowWindow(win->hwndFrame, SW_HIDE);
        // ShowWindow can pump messages. If the window is embedded (e.g. in Total Commander),
        // the host may react by sending WM_DESTROY, which triggers a reentrant CloseWindow()
        // that frees win. Check if win is still valid before continuing.
        if (!IsMainWindowValid(win)) {
            return;
        }
    }
    TabsOnCloseWindow(win);

    if (forceClose) {
        // WM_DESTROY has already been sent, so don't destroy win->hwndFrame again
        DeleteMainWindow(win);
    } else if (lastWindow && !quitIfLast) {
        /* last window - don't delete it */
        CloseDocumentInCurrentTab(win, false, false);
        win->isBeingClosed = false;
        HwndSetFocus(win->hwndFrame);
        ReportIf(!VecContains(gWindows, win));
    } else {
        HWND hwnd = win->hwndFrame;
        DeleteMainWindow(win);
        DestroyWindow(hwnd);
    }

    if (lastWindow && quitIfLast) {
        int nWindows = len(gWindows);
        logf("Calling PostQuitMessage() in CloseWindow() because closing lastWindow, nWindows: %d\n", nWindows);
        ReportDebugIf(nWindows != 0);
        PostQuitMessage(0);
    }
}

static bool SaveDocAs(MainWindow* win, Str dstPath);

static void SaveCurrentFileAs(MainWindow* win) {
    if (!CanAccessDisk()) {
        return;
    }
    if (!win->IsDocLoaded()) {
        return;
    }

    auto* ctrl = win->ctrl;
    TempStr srcFileName = ctrl->GetFilePath();
    if (gPluginMode) {
        // fall back to a generic "filename" instead of the more confusing temporary filename
        srcFileName = StrL("filename");
        TempStr urlName = url::GetFileNameTemp(gPluginURL);
        if (urlName) {
            srcFileName = urlName;
        }
    }

    if (len(srcFileName) == 0) {
        ShowTemporaryNotification(win, Tr("File path not available"), kNotif5SecsTimeOut);
        return;
    }

    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;
    if (EngineHasUnsavedAnnotations(engine)) {
        SaveAnnotationsToMaybeNewPdfFile(win->CurrentTab());
        return;
    }

    auto defExt = ctrl->GetDefaultFileExt();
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
    Str fileFilterStr = ToStr(fileFilter);
    str::TransCharsInPlace(fileFilterStr, StrL("\1"), StrL("\0"));

    WCHAR dstFileName[MAX_PATH];
    TempStr baseName = path::GetBaseNameTemp(srcFileName);
    str::BufSet(dstFileName, dimof(dstFileName), baseName);
    if (wstr::ContainsChar(WStr(dstFileName), L':')) {
        // handle embed-marks (for embedded PDF documents):
        // remove the container document's extension and include
        // the embedding reference in the suggested filename
        WStr colon = wstr::SliceFromChar(WStr(dstFileName), L':');
        wstr::TransCharsInPlace(colon, WStrL(L":"), WStrL(L"_"));
        int colonOff = (int)(colon.s - dstFileName);
        int extOff = colonOff;
        while (extOff > 0 && dstFileName[extOff] != L'.') {
            extOff--;
        }
        if (extOff == 0 && dstFileName[0] != L'.') {
            extOff = colonOff;
        }
        memmove(dstFileName + extOff, colon.s, (len(colon) + 1) * sizeof(WCHAR));
    } else if (wstr::EndsWithI(dstFileName, ToWStrTemp(defExt))) {
        // Remove the extension so that it can be re-added depending on the chosen filter
        int idx = len(dstFileName) - len(defExt);
        dstFileName[idx] = '\0';
    }

    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = win->hwndFrame;
    ofn.lpstrFile = dstFileName;
    ofn.nMaxFile = dimof(dstFileName);
    ofn.lpstrFilter = CWStrTemp(fileFilterStr);
    ofn.nFilterIndex = 1;
    // defExt can be null, we want to skip '.'
    Str defExtNoDot = defExt;
    if (len(defExtNoDot) > 0 && defExtNoDot.s[0] == '.') {
        defExtNoDot = Str(defExtNoDot.s + 1, defExtNoDot.len - 1);
    }
    ofn.lpstrDefExt = CWStrTemp(defExtNoDot);
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    // note: explicitly not setting lpstrInitialDir so that the OS
    // picks a reasonable default (in particular, we don't want this
    // in plugin mode, which is likely the main reason for saving as...)

    bool ok = (TakeTestSaveFileName(&ofn) || GetSaveFileNameW(&ofn));
    if (!ok) {
        // GetSaveFileNameW() returns FALSE both on user cancellation (extended
        // error == 0) and on an actual failure such as a path that is too long
        // (FNERR_BUFFERTOOSMALL). Only the latter deserves a warning (issue #1016).
        DWORD cdErr = CommDlgExtendedError();
        if (cdErr != 0) {
            logf("GetSaveFileNameW() failed, CommDlgExtendedError() = 0x%x\n", (uint)cdErr);
            MessageBoxWarning(win->hwndFrame, Tr("Failed to save a file"));
        }
        return;
    }

    // GetSaveFileNameW() runs a modal dialog that pumps messages.
    // During the dialog, a file watcher notification can trigger ReloadDocument(),
    // destroying the old engine and invalidating srcFileName, defExt, engine pointers.
    // Re-acquire everything from the (potentially new) controller.
    if (!win->IsDocLoaded()) {
        return;
    }
    SaveDocAs(win, ToUtf8Temp(dstFileName));
}

// Writes the open document to dstPath. A PostScript document saved as .pdf gets
// the PDF Ghostscript produced; anything else is a copy of the source file.
static bool SaveDocAs(MainWindow* win, Str dstPath) {
    auto* ctrl = win->ctrl;
    TempStr srcFileName = ctrl->GetFilePath();
    if (gPluginMode) {
        srcFileName = StrL("filename");
        TempStr urlName = url::GetFileNameTemp(gPluginURL);
        if (urlName) {
            srcFileName = urlName;
        }
    }
    if (len(srcFileName) == 0) {
        ShowTemporaryNotification(win, Tr("File path not available"), kNotif5SecsTimeOut);
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    EngineBase* engine = dm ? dm->GetEngine() : nullptr;

    TempStr realDstFileName = str::DupTemp(dstPath);
    bool convertedAsPdf =
        engine && str::EndsWithI(realDstFileName, StrL(".pdf")) &&
        (engine->kind == kindEnginePostScript || engine->kind == kindEngineDvi || engine->kind == kindEngineCaj);

    // Make sure that the file has a valid extension
    Str defExt = ctrl->GetDefaultFileExt();
    if (!convertedAsPdf && !str::EndsWithI(realDstFileName, defExt)) {
        realDstFileName = str::JoinTemp(realDstFileName, defExt);
    }

    logf("Saving '%s' to '%s'\n", srcFileName, realDstFileName);

    // TODO: engine->SaveFileA() is stupid
    // Replace with EngineGetDocumentData() and save that if not empty
    bool ok = true;
    TempStr errorMsg;
    if (convertedAsPdf || (!file::Exists(srcFileName) && engine)) {
        // Recreate nonexistent files from memory...
        logf("calling engine->SaveFileAs(%s)\n", realDstFileName);
        ok = engine->SaveFileAs(realDstFileName);
    } else if (!path::IsSame(srcFileName, realDstFileName)) {
        ok = file::Copy(realDstFileName, srcFileName, false);
        if (ok) {
            // Make sure that the copy isn't write-locked or hidden
            const DWORD attributesToDrop = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
            DWORD attributes = file::GetAttributes(realDstFileName);
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & attributesToDrop)) {
                file::SetAttributes(realDstFileName, attributes & ~attributesToDrop);
            }
        } else {
            DWORD err = 0;
            TempStr s = GetLastErrorStrTemp(err);
            if (len(s) > 0) {
                errorMsg = fmt("%s\n\n%s", Tr("Failed to save a file"), s);
            }
        }
    }
    // Belt-and-suspenders: some failure modes (e.g. a destination path longer
    // than MAX_PATH) can report success while nothing was actually written, so
    // the user has no way to tell the save silently failed (issue #1016).
    if (ok && !file::Exists(realDstFileName)) {
        logf("SaveDocAs(): '%s' doesn't exist after a reportedly successful save\n", realDstFileName);
        ok = false;
    }
    if (!ok) {
        TempStr msg = errorMsg ? errorMsg : Str(Tr("Failed to save a file"));
        logf("SaveDocAs() failed with '%s'\n", msg);
        MessageBoxWarning(win->hwndFrame, msg);
        return false;
    }

    auto path = ctrl->GetFilePath();
    if (IsUntrustedFile(path, gPluginURL)) {
        file::SetZoneIdentifier(realDstFileName);
    }
    return true;
}

// -dbg-control TestSaveFileAs: Save As without the dialog
TempStr SaveFileAsResultTemp(Str dstPath, int* exitCodeOut) {
    *exitCodeOut = 1;
    if (len(gWindows) == 0 || !gWindows[0] || !gWindows[0]->IsDocLoaded()) {
        return StrL("NOTREADY no-document");
    }
    if (!SaveDocAs(gWindows[0], dstPath)) {
        return StrL("FAIL save");
    }
    *exitCodeOut = 0;
    return StrL("OK");
}

// Show in folder: Explorer (and select the file) unless File / Open / Use SumatraPDF
// file picker is on, in which case open Navigate Files in Folder on that dir.
void ShowFileInFolder(MainWindow* win, Str path) {
    if (!win || len(path) == 0) {
        return;
    }
    if (gPluginMode || !CanAccessDisk()) {
        return;
    }
    if (FilePickerIsSumatraPDF()) {
        ShowNavFilesInFolder(win, path);
        return;
    }
    OpenPathInDefaultFileManager(path);
}

static void ShowCurrentFileInFolder(MainWindow* win) {
    if (!win->IsDocLoaded()) {
        return;
    }
    ShowFileInFolder(win, win->ctrl->GetFilePath());
}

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
    if (model && model->currentPageUrl) {
        html = model->GetDataForUrl(model->currentPageUrl);
    } else {
        Str markdown = file::ReadFile(path);
        if (markdown) {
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
    bool ok = tempPath && file::Rename(htmlPath, tempPath) && file::WriteFile(htmlPath, html);
    if (ownsHtml) {
        str::Free(html);
    }
    if (!ok) {
        file::Delete(tempPath);
        file::Delete(htmlPath);
        logf("ShowGeneratedMarkdownHtml: failed to create temporary HTML file\n");
        return;
    }

    WCHAR systemDir[MAX_PATH]{};
    UINT systemDirLen = GetSystemDirectoryW(systemDir, dimof(systemDir));
    if (systemDirLen == 0 || systemDirLen >= dimof(systemDir)) {
        logf("ShowGeneratedMarkdownHtml: failed to find the Windows system directory\n");
        return;
    }

    TempStr notepadPath = path::JoinTemp(ToUtf8Temp(systemDir), StrL("notepad.exe"));
    TempStr args = QuoteCmdLineArgTemp(htmlPath);
    AutoCloseHandle process(LaunchProcessWithCmdLine(notepadPath, args));
    if (!process) {
        logf("ShowGeneratedMarkdownHtml: failed to launch Notepad for '%s'\n", htmlPath);
    }
}

// the tab for `path`, only if it lives in `win`
WindowTab* FindTabInWindow(Str path, MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return nullptr;
    }
    WindowTab* t = FindTabByFilePath(path, win);
    if (!t || t->win != win) {
        return nullptr;
    }
    return t;
}

static void DeleteCurrentFile(MainWindow* win) {
    if (!CanAccessDisk()) {
        return;
    }
    if (!win->IsDocLoaded()) {
        return;
    }
    if (gPluginMode) {
        return;
    }
    auto* ctrl = win->ctrl;
    TempStr path = str::DupTemp(ctrl->GetFilePath());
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

static bool RenameCurrentFileTo(MainWindow* win, Str dstFilePath);

Kind kNotifTemporaryFile = "notifTemporaryFile";

// TemporaryFileShowNotification: say the document is from a temporary folder
// and offer to copy it to a permanent one, once per file (#6437)
static void MaybeShowTemporaryFileNotification(MainWindow* win, WindowTab* tab) {
    if (!gSettings->temporaryFileShowNotification || gPluginMode || !CanAccessDisk() || !tab) {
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
}

static TempStr KnownFolderTemp(const KNOWNFOLDERID& id) {
    PWSTR pathW = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &pathW)) || !pathW) {
        return {};
    }
    TempStr res = ToUtf8Temp(pathW);
    CoTaskMemFree(pathW);
    return res;
}

// the folder picker, starting in startDir; {} when cancelled
TempStr AskForFolderTemp(HWND owner, Str title, Str startDir) {
    AutoReleaseComPtr<IFileOpenDialog> dlg;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) {
        logf("AskForFolderTemp: CoCreateInstance(CLSID_FileOpenDialog) failed: 0x%x\n", (uint)hr);
        return {};
    }
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(CWStrTemp(title));
    AutoReleaseComPtr<IShellItem> startItem;
    if (len(startDir) > 0 &&
        SUCCEEDED(SHCreateItemFromParsingName(CWStrTemp(startDir), nullptr, IID_PPV_ARGS(&startItem)))) {
        dlg->SetFolder(startItem);
    }
    hr = dlg->Show(owner);
    if (FAILED(hr)) {
        return {};
    }
    AutoReleaseComPtr<IShellItem> result;
    PWSTR pathW = nullptr;
    if (FAILED(dlg->GetResult(&result)) || !result || FAILED(result->GetDisplayName(SIGDN_FILESYSPATH, &pathW))) {
        return {};
    }
    TempStr res = ToUtf8Temp(pathW);
    CoTaskMemFree(pathW);
    return res;
}

// asks for the folder temporary files are copied to, starting in Downloads
// (or Documents)
static TempStr AskTemporaryFileDestDirTemp(MainWindow* win) {
    TempStr startDir = KnownFolderTemp(FOLDERID_Downloads);
    if (!dir::Exists(startDir)) {
        startDir = KnownFolderTemp(FOLDERID_Documents);
    }
    return AskForFolderTemp(win->hwndFrame, Tr("Copy temporary files to"), startDir);
}

// CmdCopyTemporaryFileToNonTemporary: copies the document from a temporary
// folder to TemporaryFileDestDir (asked for when not set) and re-opens it from
// there; its history entry moves along (#6437)
static void CopyTemporaryFileToPermanent(MainWindow* win) {
    if (!CanAccessDisk() || gPluginMode || !win->IsDocLoaded()) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    TempStr srcPath = str::DupTemp(tab->filePath);
    if (!IsTemporaryFile(srcPath) || !file::Exists(srcPath)) {
        return;
    }
    TempStr dir = TemporaryFileDestDirTemp();
    if (len(dir) == 0) {
        dir = AskTemporaryFileDestDirTemp(win);
        if (len(dir) == 0) {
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
    LoadArgs args(dstPath, win);
    args.forceReuse = true;
    LoadDocument(&args);
    ShowPlainNotification(win, fmt("%s %s", Tr("Copied to"), dstPath), kNotif5SecsTimeOut);
}

// Open from URL...: the download finished (OpenFromUrlCommon.cpp)
void OpenDownloadedFile(MainWindow* win, Str path) {
    LoadArgs args(path, win);
    LoadDocument(&args);
}

static void RenameCurrentFile(MainWindow* win) {
    if (!CanAccessDisk()) {
        return;
    }
    if (!win->IsDocLoaded()) {
        return;
    }
    if (gPluginMode) {
        return;
    }

    auto* ctrl = win->ctrl;
    TempStr srcPath = str::DupTemp(ctrl->GetFilePath());
    // this happens e.g. for embedded documents and directories
    if (!file::Exists(srcPath)) {
        return;
    }

    // Prepare the file filters (use \1 instead of \0 so that the
    // double-zero terminated string isn't cut by the string handling
    // methods too early on)
    Str defExt = ctrl->GetDefaultFileExt();
    TempWStr defExtW = ToWStrTemp(defExt);
    str::Builder fileFilter;
    fileFilter.Reserve(256);
    bool ok = AppendFileFilterForDoc(ctrl, fileFilter);
    ReportIf(!ok);
    fileFilter.Append(fmt("\1*%s\1", defExt));
    Str fileFilterStr = ToStr(fileFilter);
    str::TransCharsInPlace(fileFilterStr, StrL("\1"), StrL("\0"));

    WCHAR dstFilePathW[MAX_PATH];
    auto baseName = path::GetBaseNameTemp(srcPath);
    str::BufSet(dstFilePathW, dimof(dstFilePathW), baseName);
    // Remove the extension so that it can be re-added depending on the chosen filter
    if (wstr::EndsWithI(dstFilePathW, defExtW)) {
        int idx = len(dstFilePathW) - len(defExtW);
        dstFilePathW[idx] = '\0';
    }

    TempWStr srcPathW = ToWStrTemp(srcPath);
    TempWStr initDir = path::GetDirTemp(srcPathW);

    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = win->hwndFrame;
    ofn.lpstrFile = dstFilePathW;
    ofn.nMaxFile = dimof(dstFilePathW);
    ofn.lpstrFilter = CWStrTemp(fileFilterStr);
    ofn.nFilterIndex = 1;
    // note: the other two dialogs are named "Open" and "Save As"
    auto s = Tr("Rename To");
    ofn.lpstrTitle = CWStrTemp(s);
    ofn.lpstrInitialDir = initDir.s;
    // without the leading dot; nullptr when there is no extension
    ofn.lpstrDefExt = len(defExtW) > 1 ? defExtW.s + 1 : nullptr;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    ok = (TakeTestSaveFileName(&ofn) || GetSaveFileNameW(&ofn));
    if (!ok) {
        return;
    }
    RenameCurrentFileTo(win, ToUtf8Temp(dstFilePathW));
}

// the work half of Rename File: moves the open document to dstFilePath and
// reloads it from there. false when the move failed
static bool RenameCurrentFileTo(MainWindow* win, Str dstFilePath) {
    TempStr srcPath = str::DupTemp(win->ctrl->GetFilePath());
    TempStr dstPathNormalized = path::NormalizeTemp(dstFilePath);
    TempStr srcPathNormalized = path::NormalizeTemp(srcPath);
    if (path::IsSame(srcPathNormalized, dstPathNormalized)) {
        return true;
    }

    UpdateTabFileDisplayStateForTab(win->CurrentTab());
    CloseDocumentInCurrentTab(win, true, true);
    HwndSetFocus(win->hwndFrame);

    DWORD flags = MOVEFILE_COPY_ALLOWED | MOVEFILE_REPLACE_EXISTING;
    BOOL moveOk = MoveFileExW(CWStrTemp(srcPath), CWStrTemp(dstFilePath), flags);
    if (!moveOk) {
        LogLastError();
        LoadArgs args(srcPath, win);
        args.forceReuse = true;
        LoadDocument(&args);
        NotificationCreateArgs nargs;
        nargs.win = win;
        nargs.msg = Tr("Failed to rename the file!");
        nargs.warning = true;
        nargs.timeoutMs = 0;
        ShowNotification(nargs);
        return false;
    }
    RenameFileInHistory(srcPath, dstPathNormalized);

    LoadArgs args(dstPathNormalized, win);
    args.forceReuse = true;
    LoadDocument(&args);

    // LoadDocument is async; forceReuse already updates tab path/title when the
    // load is queued. Repaint tabs/frame now so the new name is visible without
    // waiting for hover or load finish (#5863).
    if (IsMainWindowValidAndNotClosing(win) && win->CurrentTab()) {
        WindowTab* tab = win->CurrentTab();
        TabsOnChangedDoc(win);
        SetFrameTitleForTab(tab, false);
        HwndSetText(win->hwndFrame, tab->frameTitle);
        if (win->tabsCtrl && win->tabsCtrl->hwnd) {
            HwndRepaintNow(win->tabsCtrl->hwnd);
        }
        // tabs-in-titlebar draws into the frame non-client area
        RedrawWindow(win->hwndFrame, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
    }
    return true;
}

// -dbg-control TestRenameFile: Rename File without its dialog
TempStr RenameFileResultTemp(Str dstPath, int* exitCodeOut) {
    *exitCodeOut = 1;
    if (len(gWindows) == 0 || !gWindows[0] || !gWindows[0]->IsDocLoaded()) {
        return StrL("NOTREADY no-document");
    }
    if (!RenameCurrentFileTo(gWindows[0], dstPath)) {
        return StrL("FAIL rename");
    }
    *exitCodeOut = 0;
    return StrL("OK");
}

static void CreateLnkShortcut(MainWindow* win) {
    if (!CanAccessDisk() || gPluginMode) {
        return;
    }
    if (!win->IsDocLoaded()) {
        return;
    }

    auto* ctrl = win->ctrl;
    Str path = ctrl->GetFilePath();

    const TempWStr defExt = ToWStrTemp(ctrl->GetDefaultFileExt());

    WCHAR dstFileName[MAX_PATH] = {};
    // Remove the extension so that it can be replaced with .lnk
    auto name = path::GetBaseNameTemp(path);
    str::BufSet(dstFileName, dimof(dstFileName), name);
    WStr dstName(dstFileName);
    wstr::TransCharsInPlace(dstName, WStrL(L":"), WStrL(L"_"));
    if (wstr::EndsWithI(dstFileName, defExt)) {
        int idx = len(dstFileName) - len(defExt);
        dstFileName[idx] = '\0';
    }

    // Prepare the file filters (use \1 instead of \0 so that the
    // double-zero terminated string isn't cut by the string handling
    // methods too early on)
    str::Builder fileFilter;
    fileFilter.Append(fmt("%s\1*.lnk\1", Tr("Bookmark Shortcuts")));
    Str fileFilterStr = ToStr(fileFilter);
    str::TransCharsInPlace(fileFilterStr, StrL("\1"), StrL("\0"));
    WCHAR* fileFilterW = CWStrTemp(fileFilterStr);

    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = win->hwndFrame;
    ofn.lpstrFile = dstFileName;
    ofn.nMaxFile = dimof(dstFileName);
    ofn.lpstrFilter = fileFilterW;
    ofn.nFilterIndex = 1;
    ofn.lpstrDefExt = L"lnk";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;

    if (!(TakeTestSaveFileName(&ofn) || GetSaveFileNameW(&ofn))) {
        return;
    }
    // the dialog runs a message loop: DDE or a reload can close or replace
    // the document meanwhile, freeing ctrl and path
    if (!IsMainWindowValidAndNotClosing(win) || win->ctrl != ctrl) {
        return;
    }

    TempStr fileName = ToUtf8Temp(dstFileName);
    if (!str::EndsWithI(fileName, StrL(".lnk"))) {
        fileName = str::JoinTemp(fileName, StrL(".lnk"));
    }

    ScrollState ss(win->ctrl->CurrentPageNo(), 0, 0);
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
    } else if (kZoomFitVisible == ctrl->GetZoomVirtual()) {
        zoomVirtual = StrL("fitvisible");
    }

    TempStr args = fmt("\"%s\" -page %d -view \"%s\" -zoom %s -scroll %d,%d", path, ss.page, viewMode, zoomVirtual,
                       (int)ss.x, (int)ss.y);
    TempStr label = ctrl->GetPageLabelTemp(ss.page);
    TempStr desc = fmt(Tr("Bookmark shortcut to page %s of %s").s, label, path);
    auto exePath = GetSelfExePathTemp();
    CreateShortcut(fileName, exePath, args, desc, 1);
}

// Copies the view of a duplicated tab onto the tab its load created. A failed
// load leaves some other tab current (the error tab, or one already open), so
// only the tab showing this load's controller gets the state. Right-to-left
// isn't in TabState: the load takes it from file history, which may be stale.
static void ApplyDuplicatedTabState(MainWindow* loadedWin, const LoadArgs& args, TabState* state, bool r2l) {
    if (!state || !args.ctrl || !IsMainWindowValidAndNotClosing(loadedWin)) {
        return;
    }
    WindowTab* newTab = loadedWin->CurrentTab();
    if (!newTab || newTab->ctrl != args.ctrl) {
        return;
    }
    if (DisplayModel* dm = newTab->AsFixed()) {
        dm->SetDisplayR2L(r2l);
    }
    SetTabState(newTab, state);
}

static bool TabDisplayR2L(WindowTab* tab) {
    DisplayModel* dm = tab ? tab->AsFixed() : nullptr;
    return dm && dm->GetDisplayR2L();
}

void DuplicateTabInNewWindow(WindowTab* tab) {
    if (!tab || tab->IsAboutTab()) {
        return;
    }

    Str path = tab->filePath;
    ReportIf(len(path) == 0);
    if (len(path) == 0) {
        return;
    }
    TabState* state = NewTabStateFromTab(tab);

    MainWindow* newWin = CreateAndShowMainWindow(nullptr);
    if (!newWin) {
        DeleteTabState(state);
        return;
    }

    bool r2l = TabDisplayR2L(tab);
    LoadArgs args(path, newWin);
    args.showWin = true;
    args.noPlaceWindow = true;
    MainWindow* loadedWin = LoadDocument(&args);
    ApplyDuplicatedTabState(loadedWin, args, state, r2l);
    DeleteTabState(state);
}

// create a new window and load currently shown document into it
// meant to make it easy to compare 2 documents
static void DuplicateInNewWindow(MainWindow* win) {
    if (win->IsCurrentTabAbout()) {
        return;
    }
    if (!win->IsDocLoaded()) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    DuplicateTabInNewWindow(tab);
}

// like a browser, the duplicate goes right after its source (not at the end of
// the strip) and into the source's tab group (#6708)
static void PlaceDuplicateNextTo(MainWindow* win, WindowTab* src) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->tabsCtrl) {
        return;
    }
    WindowTab* dup = win->CurrentTab();
    int from = win->GetTabIdx(dup);
    int srcIdx = win->GetTabIdx(src);
    if (dup == src || from < 0 || srcIdx < 0) {
        return;
    }
    StripGroupDropTab(win, from, srcIdx + 1, src->stripGroupId);
}

// open the tab's document in a new tab of its window, at the same view
void DuplicateTabInNewTab(WindowTab* tab) {
    if (!tab || tab->IsAboutTab() || len(tab->filePath) == 0) {
        return;
    }
    MainWindow* win = tab->win;
    Str path = tab->filePath;
    TabState* state = NewTabStateFromTab(tab);
    bool r2l = TabDisplayR2L(tab);

    LoadArgs args(path, win);
    args.showWin = true;
    args.noPlaceWindow = true;
    args.forceReuse = false; // Force creation of new tab instead of reusing current
    MainWindow* loadedWin = LoadDocument(&args);
    ApplyDuplicatedTabState(loadedWin, args, state, r2l);
    DeleteTabState(state);
    PlaceDuplicateNextTo(loadedWin, tab);
}

// Standard Windows IFileOpenDialog multi-select open.
static void OpenFileWithOSFilePicker(MainWindow* win, bool skipHistory = false) {
    if (!CanAccessDisk()) {
        return;
    }

    // don't allow opening different files in plugin mode
    if (gPluginMode) {
        return;
    }

    AutoReleaseComPtr<IFileOpenDialog> dlg;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) {
        logf("OpenFileWithOSFilePicker: CoCreateInstance(CLSID_FileOpenDialog) failed: 0x%x\n", (uint)hr);
        return;
    }

    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST | FOS_ALLOWMULTISELECT);

    OpenFileFilterList filters;
    BuildOpenFileFilters(filters);
    ReportIf(len(filters.specs) == 0);
    dlg->SetFileTypes((UINT)len(filters.specs), VecData(filters.specs));
    dlg->SetFileTypeIndex(1); // "All supported documents" (1-based)

    hr = dlg->Show(win->hwndFrame);
    if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return;
    }
    if (FAILED(hr)) {
        logf("OpenFileWithOSFilePicker: IFileOpenDialog::Show failed: 0x%x\n", (uint)hr);
        return;
    }

    AutoReleaseComPtr<IShellItemArray> results;
    hr = dlg->GetResults(&results);
    if (FAILED(hr) || !results) {
        return;
    }

    DWORD count = 0;
    hr = results->GetCount(&count);
    if (FAILED(hr) || count == 0) {
        return;
    }

    StrVec paths;
    for (DWORD i = 0; i < count; i++) {
        AutoReleaseComPtr<IShellItem> item;
        hr = results->GetItemAt(i, &item);
        if (FAILED(hr) || !item) {
            continue;
        }
        PWSTR pathW = nullptr;
        hr = item->GetDisplayName(SIGDN_FILESYSPATH, &pathW);
        if (FAILED(hr) || !pathW) {
            continue;
        }
        TempStr path = ToUtf8Temp(WStr(pathW));
        CoTaskMemFree(pathW);
        if (len(path) == 0) {
            continue;
        }
        paths.Append(path);
    }
    StartLoadDocuments(paths, win, skipHistory);
}

static void ToggleFilePicker() {
    if (FilePickerIsSumatraPDF()) {
        str::ReplaceWithCopy(&gSettings->filePicker, StrL("os"));
    } else {
        // empty or "os" (or anything else) → sumatrapdf
        str::ReplaceWithCopy(&gSettings->filePicker, StrL("sumatrapdf"));
    }
    ScheduleSaveSettings();
}

static void OpenFile(MainWindow* win, bool skipHistory = false) {
    if (!CanAccessDisk() || gPluginMode) {
        return;
    }

    if (FilePickerIsSumatraPDF()) {
        ShowNavFilesInFolder(win, {}, skipHistory);
        return;
    }
    // empty, "os", or unrecognized: Windows file picker
    OpenFileWithOSFilePicker(win, skipHistory);
}

void RemoveFailedFiles(StrVec& files) {
    StrNode* curr = gFilesFailedToOpen;
    while (curr) {
        int idx = files.Find(curr->s);
        if (idx >= 0) {
            files.RemoveAt(idx);
        }
        curr = curr->next;
    }
}

static void MaybeShowNextFileScrollHint(MainWindow* win);

struct NextPrevDirScanReq {
    int gen = 0;
    Str dir; // owned
    StrVec extraFromHistory;
    ~NextPrevDirScanReq() { str::Free(dir); }
};

struct NextPrevDirScanResult {
    int gen = 0;
    Str dir; // owned
    StrVec files;
    int nRaw = 0;
    double dirIterMs = 0;
    double extraMs = 0;
    double sortMs = 0;
    double totalMs = 0;
    ~NextPrevDirScanResult() { str::Free(dir); }
};

static void FinishNextPrevDirScan(NextPrevDirScanResult* r) {
    AutoDelete del(r);
    if (r->gen != gNextPrevDirScanGen) {
        logf("NextPrevDirScan: drop stale gen %d (current %d), %d files\n", r->gen, gNextPrevDirScanGen, len(r->files));
        return;
    }
    logf("NextPrevDirScan: apply %d files for %s (dirIter=%.1fms extra=%.1fms sort=%.1fms total=%.1fms UI thread=%d)\n",
         len(r->files), r->dir, r->dirIterMs, r->extraMs, r->sortMs, r->totalMs, (int)uitask::IsMainUIThread());
    StealStrVec(gNextPrevDirCache, r->files);
    RemoveFailedFiles(gNextPrevDirCache);
    gNextPrevDirReady = true;
    gNextPrevDirScanning = false;

    ReplayPendingNextPrevNav();

    for (MainWindow* w : gWindows) {
        if (!IsMainWindowValidAndNotClosing(w) || !w->IsDocLoaded()) {
            continue;
        }
        WindowTab* tab = w->CurrentTab();
        if (!tab || len(tab->filePath) == 0) {
            continue;
        }
        TempStr dir = path::GetDirTemp(tab->filePath);
        if (!str::EqI(dir, gNextPrevDir)) {
            continue;
        }
        if (IsAtDocumentBottom(w)) {
            MaybeShowNextFileScrollHint(w);
        }
    }
}

static void NextPrevDirScanThread(NextPrevDirScanReq* req) {
    AutoDelete delReq(req);
    auto tAll = TimeGet();
    auto* r = new NextPrevDirScanResult;
    r->gen = req->gen;
    r->dir = str::Dup(req->dir);

    auto t = TimeGet();
    DirIter di{req->dir};
    for (DirIterEntry* de : di) {
        r->nRaw++;
        if (IsOpenableNextPrevFile(de->filePath)) {
            r->files.Append(de->filePath);
        }
    }
    r->dirIterMs = TimeSinceInMs(t);

    t = TimeGet();
    for (int i = 0; i < len(req->extraFromHistory); i++) {
        AppendIfNotExists(&r->files, req->extraFromHistory[i]);
    }
    r->extraMs = TimeSinceInMs(t);

    t = TimeGet();
    SortNatural(&r->files);
    r->sortMs = TimeSinceInMs(t);
    r->totalMs = TimeSinceInMs(tAll);

    logf(
        "NextPrevDirScan: thread done dir=%s nRaw=%d nKept=%d dirIter=%.1fms extra=%.1fms sort=%.1fms total=%.1fms UI "
        "thread=%d\n",
        r->dir, r->nRaw, len(r->files), r->dirIterMs, r->extraMs, r->sortMs, r->totalMs, (int)uitask::IsMainUIThread());

    auto fn = MkFunc0(FinishNextPrevDirScan, r);
    uitask::Post(fn, "FinishNextPrevDirScan");
}

void StartNextPrevDirScan(Str dir) {
    gNextPrevDirScanGen++;
    gNextPrevDirReady = false;
    gNextPrevDirScanning = true;
    gNextPrevDirCache.Reset();
    str::ReplaceWithCopy(&gNextPrevDir, dir);

    auto* req = new NextPrevDirScanReq;
    req->gen = gNextPrevDirScanGen;
    req->dir = str::Dup(dir);
    CollectHistoryFilesInDir(dir, req->extraFromHistory);

    logf("NextPrevDirScan: start %s gen=%d extraFromHistory=%d (UI thread=%d)\n", dir, req->gen,
         len(req->extraFromHistory), (int)uitask::IsMainUIThread());
    auto fn = MkFunc0(NextPrevDirScanThread, req);
    RunAsync(fn, StrL("NextPrevDirScan"));
}

// at folder ends: forward = last file (next), !forward = first file (prev)
static void ShowNoFileToOpenNotif(MainWindow* win, bool forward) {
    NotificationCreateArgs nargs;
    nargs.win = win;
    nargs.timeoutMs = kNotifDefaultTimeOut;
    nargs.corner = NotifCorner::BottomRight;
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
    // the navigate-files dialog (see ParseTip for (Kbd/)/(Key/) markup).
    // The file name comes from the file system, so it can't go through ParseTip
    // (a "](CmdExec ...)" in it would break out of the link and run a program -
    // GHSA-2wv2-qm2f-vmxh). Build the run instead: only our markup is parsed and
    // the name is added as plain words that happen to be a link.
    auto* rich = new VirtRichText();
    ParseTipInto(rich, fmt("(Kbd/(Key/CmdOpenNextFileInFolder)) %s", Tr("open")));
    rich->AddPlainLink(name, StrL("CmdOpenNextFileInFolder"));
    // leading space so the "·" doesn't abut the file name
    ParseTipInto(rich, fmt(" · %d/%d · [%s](CmdNavigateFilesInFolder)", n, m, Tr("browse")));
    NotificationCreateArgs args;
    args.win = win;
    args.groupId = kNotifNextFileHint;
    args.corner = NotifCorner::BottomRight;
    args.timeoutMs = kNotifNoTimeout;
    args.tab = win->CurrentTab();
    args.richMsg = rich;
    args.onClosed = MkFunc1Void(OnNextFileHintClosed);
    // what the window text (and thus NotificationGetMessageTemp) reports
    args.msg = fmt("%s %s · %d/%d · %s", Tr("open"), name, n, m, Tr("browse"));
    ShowNotification(args);
}

// scroll-down at document end: show open-next-file tip; scroll-up: dismiss.
// Called after vertical scroll / page-change intents.
// vertical scroll intent for discoverability of "open next file in folder":
// scroll-down at document end may show a next-file hint; scroll-up dismisses it
void OnDocumentVerticalScrollIntent(MainWindow* win, bool down) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (!down) {
        DismissNextFileScrollHint(win);
        return;
    }
    MaybeShowNextFileScrollHint(win);
}

struct NextPrevFileInFolderData {
    MainWindow* win = nullptr;
    WindowTab* tab = nullptr;
    u64 tabId = 0;
    bool forward = true;
    Str path;         // the file we tried to load; owned
    Str pathToDelete; // deleted only after another document loads; owned
    ~NextPrevFileInFolderData() {
        str::Free(path);
        str::Free(pathToDelete);
    }
};

static void OpenNextPrevFrom(MainWindow* win, bool forward, Str pathToDelete, Str fromPath);

static void OnNextPrevFileInFolderLoaded(NextPrevFileInFolderData* d, LoadResult result) {
    AutoDelete delData(d);
    if (result == LoadResult::Canceled) {
        return;
    }
    if (result == LoadResult::Failed) {
        MarkFileFailedToOpen(d->path);
    }
    MainWindow* win = d->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || tab != d->tab || tab->lifetimeId != d->tabId) {
        return;
    }
    if (result == LoadResult::Loaded) {
        if (d->pathToDelete) {
            DeleteFileFromDiskAndHistory(d->pathToDelete);
        }
        HwndRepaintNow(win->tabsCtrl->hwnd);
        return;
    }
    OpenNextPrevFrom(win, d->forward, d->pathToDelete, d->path);
}

static void ShowFolderLoadError(WindowTab* tab, Str path) {
    MainWindow* win = tab->win;
    LoadArgs args(path, win);
    u64 tabId = tab->lifetimeId;
    if (!MaybeSaveAnnotations(tab) || !IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab) ||
        tab->lifetimeId != tabId || tab->pendingFolderLoad) {
        return;
    }
    UpdateTabFileDisplayStateForTab(tab);
    DeleteOldSelectionInfo(win, true);
    CloseDocumentInCurrentTab(win, true, true);
    if (!IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab) || tab->lifetimeId != tabId) {
        return;
    }
    tab->skipHistory = false;
    tab->SetFilePath(args.FilePath());
    tab->SetDisplayName({});
    args.targetTab = tab;
    ShowLoadErrorInTab(win, &args, args.FilePath());
    if (IsMainWindowValidAndNotClosing(win) && IsCurrentTab(win, tab)) {
        UpdateUiForCurrentTab(win);
        TabsOnChangedDoc(win);
    }
}

// .md / .html open in a browser view whose "pages" are the sibling files in the
// folder - the same set next/prev walks. When the target is one of them, going
// to that page shows it right away; loading it as a document would re-scan the
// folder and rebuild the whole TOC to arrive at the same place (#5918).
// PageNoChanged() syncs the tab path and title, and the browser records the
// move, so Back still returns to the file we came from.
static bool GoToFileInBrowserView(MainWindow* win, Str path) {
    MarkdownModel* md = win->ctrl ? win->ctrl->AsMarkdown() : nullptr;
    if (!md) {
        return false;
    }
    for (int i = 0; i < len(md->pages); i++) {
        if (path::IsSame(md->pages[i], path)) {
            md->GoToPage(i + 1, true);
            return true;
        }
    }
    return false;
}

void OpenNextPrevFileInFolder(MainWindow* win, bool forward, Str pathToDelete) {
    OpenNextPrevFrom(win, forward, pathToDelete, {});
}

static void OpenNextPrevFrom(MainWindow* win, bool forward, Str pathToDelete, Str fromPath) {
    ReportIf(win->IsCurrentTabAbout());
    if (win->IsCurrentTabAbout()) {
        return;
    }
    if (!CanAccessDisk() || gPluginMode) {
        return;
    }

    // dismiss document error notifications from the previous document
    RemoveNotificationsForGroup(win, kNotifDocErrors);
    DismissNextFileScrollHint(win);

    WindowTab* tab = win->CurrentTab();
    Str path = fromPath;
    if (len(path) == 0) {
        path = tab->pendingFolderLoad ? tab->pendingFolderLoad->FilePath() : tab->filePath;
    }
    StrVec* files = GetNextPrevFilesReady(path);
    if (!files) {
        DeferNextPrevNav(win, tab, forward, pathToDelete);
        logf("OpenNextPrevFileInFolder: folder scan in progress, deferring (UI thread=%d)\n",
             (int)uitask::IsMainUIThread());
        return;
    }
    int nFiles = len(*files);
    int idx = files->Find(path);
    // do not wrap around at the ends of the folder; skip files that vanished
    int step = forward ? 1 : -1;
    int next = idx + step;
    Str chosen = {};
    while (idx >= 0 && next >= 0 && next < nFiles) {
        Str cand = files->At(next);
        if (file::Exists(cand)) {
            chosen = cand;
            break;
        }
        next += step;
    }
    if (len(chosen) == 0) {
        // Keep an error page for the last failed file so the user can act on it.
        if (fromPath && tab->AsFixed() && !path::IsSame(tab->filePath, fromPath)) {
            ShowFolderLoadError(tab, fromPath);
        }
        if (!IsMainWindowValidAndNotClosing(win)) {
            return;
        }
        ShowNoFileToOpenNotif(win, forward);
        return;
    }
    path = chosen;

    if (tab->pendingFolderLoad && path::IsSame(path, tab->filePath)) {
        tab->ClearPendingFolderLoad();
        tab->askedToSaveAnnotations = false;
        HwndInvalidate(win->hwndCanvas);
        return;
    }

    // with pathToDelete the caller wants the old file deleted once the new one
    // loaded, which only the load path does
    if (len(pathToDelete) == 0 && GoToFileInBrowserView(win, path)) {
        return;
    }

    LoadArgs args(path, win);
    u64 tabId = tab->lifetimeId;
    if (!MaybeSaveAnnotations(tab)) {
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab) || tab->lifetimeId != tabId) {
        return;
    }
    args.forceReuse = true;
    args.deferLoadingUi = len(pathToDelete) == 0 && !tab->askedToSaveAnnotations && tab->AsFixed() &&
                          tab->loadState == WindowTab::LoadState::None && !RequiresUiThreadForLoad(args.FilePath());
    if (!args.deferLoadingUi) {
        tab->askedToSaveAnnotations = false;
        UpdateTabFileDisplayStateForTab(tab);
    }
    // load on a background thread; if the file fails to load, the
    // callback marks it as failed and advances to the next/prev file
    auto* d = new NextPrevFileInFolderData;
    d->win = win;
    d->tab = tab;
    d->tabId = tabId;
    d->forward = forward;
    d->path = str::Dup(args.FilePath());
    d->pathToDelete = str::Dup(pathToDelete);
    args.onFinished = MkFunc1<NextPrevFileInFolderData, LoadResult>(OnNextPrevFileInFolderLoaded, d);
    StartLoadDocument(&args);
}

constexpr int kFrameBorderSize = 1;
// size (DIP) of the min/max/restore/close caption glyphs
constexpr int kCaptionGlyphDip = 10;

using UILayout = MainWindow::UIState::Layout;

static bool IsUiLayoutEq(UILayout* s1, UILayout* s2) {
    return s1->rc == s2->rc && s1->windowMode == s2->windowMode && s1->tabsInTitlebar == s2->tabsInTitlebar &&
           s1->tabsVisible == s2->tabsVisible && s1->isToolbarVisible == s2->isToolbarVisible &&
           s1->isToolbarOverlay == s2->isToolbarOverlay && s1->sidebarTopVisible == s2->sidebarTopVisible &&
           s1->sidebarBottomVisible == s2->sidebarBottomVisible &&
           s1->sidebarMiddleVisible == s2->sidebarMiddleVisible && s1->favoritesAsTab == s2->favoritesAsTab &&
           s1->sigBarVisible == s2->sigBarVisible && s1->pageInfoBar == s2->pageInfoBar &&
           s1->showMenuBarRebar == s2->showMenuBarRebar && s1->aiChatVisible == s2->aiChatVisible &&
           s1->aiChatDx == s2->aiChatDx && s1->sidebarOnRight == s2->sidebarOnRight &&
           s1->sidebarAutoHide == s2->sidebarAutoHide;
}

// Favorites-only must not reserve a tab row (issue #5861)
static bool WinHasFileTabs(MainWindow* win) {
    for (WindowTab* tab : win->Tabs()) {
        if (!tab->IsNonDocumentTab() || tab->IsHexTab()) {
            return true;
        }
    }
    return false;
}

static void BindSlot(HwndSlot* slot, HWND hwnd, DeferWinPosHelper* dh, bool move) {
    slot->hwnd = move ? hwnd : nullptr;
    slot->winPos = dh;
}

static void ClearSlotDefer(HwndSlot* slot) {
    slot->winPos = nullptr;
}

// Keep x/width, apply the layout's y/height. Used on a live frame resize so
// the sidebar is not nudged 1px when the caption-border inset changes.
// A right sidebar follows the frame's right edge, so it takes x too (#6203).
static void StretchHwndHeight(DeferWinPosHelper& dh, HWND hwnd, const Rect& want) {
    if (!hwnd) {
        return;
    }
    Rect cur = ChildPosWithinParent(hwnd);
    Rect next{cur.x, want.y, cur.dx, want.dy};
    if (SidebarOnRightLayout()) {
        next.x = want.x;
    }
    if (next != cur) {
        dh.MoveWindow(hwnd, next);
    }
}

// Keep x/y/height, apply a new width. Used on a live sidebar-splitter drag so
// the TOC (label, filter, tree) is not nudged 1-2px; only the right edge moves.
// A right sidebar's left edge is the one that moves (#6203).
static void StretchHwndWidth(DeferWinPosHelper& dh, HWND hwnd, const Rect& want) {
    if (!hwnd) {
        return;
    }
    Rect cur = ChildPosWithinParent(hwnd);
    Rect next{cur.x, cur.y, want.dx, cur.dy};
    if (SidebarOnRightLayout()) {
        next.x = want.x;
    }
    if (next != cur) {
        dh.MoveWindow(hwnd, next);
    }
}

// sizes and shows the caption-tree children for the current mode (single row
// vs. menu-bar + tabs). RelayoutFrame measures the tree after this; the
// buttons' lastBounds become captionBtn[].rect
static void SyncCaptionLayout(MainWindow* win) {
    if (!win->captionLayout) {
        return;
    }
    bool maximized = IsZoomed(win->hwndFrame);
    bool twoRow = IsShowingMenuBarRebar(win);
    bool isRtl = IsUIRtl();
    bool win11 = ThemeIsWin11();
    bool needPad = !maximized && !twoRow;
    int tabHeight = GetTabbarHeight(win->hwndFrame);
    // Win11 titlebar/tab strip: generous vertical breathing room (40-42 DIPs
    // restored, 38-40 DIPs maximized), matching Edge / Terminal / Explorer.
    int pad = win11 ? (twoRow ? 0 : (maximized ? DpiScale(6) : DpiScale(8))) : (needPad ? kCaptionTopPadding : 0);
    int menuBarDy = twoRow ? GetMenuBarRebarHeight(win) : 0;
    bool hasFileTabs = WinHasFileTabs(win);

    win->captionRow1->rtl = isRtl;
    win->captionRow2->rtl = isRtl;

    int winBtn = twoRow ? menuBarDy : (pad + tabHeight + (win11 ? DpiScale(2) : 2));
    int winBtnDx = (!twoRow && win11) ? DpiScale(46) : winBtn;
    // hamburger / app icon match the tab band; min/max/close span the pad too
    int tabBtn = twoRow ? menuBarDy : tabHeight;
    int tabBtnDx = tabBtn;
    if (!twoRow && win11) {
        // as tall as the tabs' row: the row is aligned at the bottom and the
        // tabs are at its top, so a shorter button centers its glyph 2 DIP below
        // the tabs' titles and ✕
        tabBtn = tabHeight + DpiScale(2);
        tabBtnDx = DpiScale(36);
    }

    auto setBtn = [&](int id, bool vis, int dx, int dy) {
        win->capBtn[id]->idealSize = {dx, dy};
        SetVis(win->capBtn[id], vis);
        win->captionBtn[id].id = id;
        win->captionBtn[id].visible = vis;
    };
    setBtn(CB_SYSTEM_MENU, true, tabBtnDx, tabBtn);
    setBtn(CB_MENU, !twoRow, tabBtnDx, tabBtn);
    setBtn(CB_MINIMIZE, true, winBtnDx, winBtn);
    setBtn(CB_MAXIMIZE, !maximized, winBtnDx, winBtn);
    setBtn(CB_RESTORE, maximized, winBtnDx, winBtn);
    setBtn(CB_CLOSE, true, winBtnDx, winBtn);

    SetVis(win->capMenuSlot, twoRow);
    SetVis(win->capTabsRow1, !twoRow);
    SetVis(win->capDrag1, twoRow);
    SetVis(win->capGap, !twoRow);
    SetVis(win->captionRow2, twoRow && hasFileTabs);
    SetVis(win->capTabsRow2, twoRow && hasFileTabs);
    SetVis(win->capRow2Lead, twoRow && hasFileTabs && isRtl);
    SetVis(win->capRow2Trail, twoRow && hasFileTabs);

    win->capGap->dx = kTabsButtonGapX;
    win->capTabsRow1->dy = tabHeight + 2;
    win->capTabsRow2->dy = tabHeight;

    if (twoRow) {
        win->capMenuSlot->dy = menuBarDy;
        int rowDx = win->captionRect.dx;
        if (rowDx <= 0) {
            rowDx = HwndClientRect(win->hwndFrame).dx;
        }
        int menuMax = std::max(rowDx - (4 * winBtn), 0);
        int natural = menuMax;
        if (win->hwndMenuToolbar) {
            int btnCount = TbGetButtonCount(win->hwndMenuToolbar);
            if (btnCount > 0) {
                Rect lastBtn = TbGetItemRect(win->hwndMenuToolbar, btnCount - 1);
                natural = lastBtn.x + lastBtn.dx + (DpiGetSystemMetrics(SM_CXBORDER) * 2);
            }
        }
        win->capMenuSlot->dx = std::min(natural, menuMax);
        win->capRow2Lead->dx = winBtn;
        win->capRow2Trail->dx = 3 * winBtn;
        if (win->tabsCtrl) {
            bool showTabs = hasFileTabs && !win->isQuickLook;
            win->tabsVisible = showTabs;
            win->tabsCtrl->SetIsVisible(showTabs);
        }
    }
}

enum class CaptionUpdate {
    Layout,
    Mouse
};

static void UpdateCaptionOverlay(MainWindow* win, CaptionUpdate update);

// SidebarAutoHide: a shown sidebar floats over the canvas instead of taking
// its own column (#5819). Not over a Favorites tab, nor in presentation.
static bool SidebarFloats(MainWindow* win) {
    if (!gSettings->sidebarAutoHide || win->InPresentation()) {
        return false;
    }
    WindowTab* tab = win->CurrentTab();
    if (tab && tab->IsFavoritesTab()) {
        return false;
    }
    return win->uiState.sidebarTopVisible || win->uiState.sidebarBottomVisible;
}

static bool RelayoutFrame(MainWindow* win, bool updateToolbars, int sidebarDx) {
    DpiSetFromHwnd(win->hwndFrame);
    Rect rc = HwndClientRect(win->hwndFrame);
    // don't relayout while the window is minimized
    if (rc.IsEmpty()) {
        return false;
    }
    // build a snapshot of all state that affects layout
    UILayout curState;
    curState.rc = rc;
    curState.windowMode = win->windowMode;
    curState.tabsInTitlebar = win->tabsInTitlebar;
    curState.tabsVisible = win->tabsVisible;
    curState.isToolbarVisible = win->isToolbarVisible;
    curState.isToolbarOverlay = win->isToolbarOverlay;
    curState.sidebarTopVisible = win->uiState.sidebarTopVisible;
    curState.sidebarMiddleVisible = win->uiState.sidebarMiddleVisible;
    bool favAsTabNow = win->CurrentTab() && win->CurrentTab()->IsFavoritesTab();
    // favoritesAsTab must differ so switching to and from the Favorites tab never
    // skips RelayoutFrame (otherwise the canvas stays hidden until another tab switch)
    curState.sidebarBottomVisible = win->uiState.sidebarBottomVisible || favAsTabNow;
    curState.favoritesAsTab = favAsTabNow;
    curState.sigBarVisible = !favAsTabNow && SigBarWanted(win);
    if (!favAsTabNow && PageInfoBarShown(win)) {
        curState.pageInfoBar = 1 + (int)GetPageInfoBarMode();
    }
    curState.showMenuBarRebar = IsShowingMenuBarRebar(win);
    curState.aiChatVisible = win->uiState.aiChatVisible;
    curState.aiChatDx = win->aiChatDx;
    curState.sidebarOnRight = SidebarOnRightLayout();
    curState.sidebarAutoHide = SidebarFloats(win);

    // A top-level size change is already a live, batched sibling resize.
    // Toggling WM_SETREDRAW on the frame for every step makes Windows discard
    // the visible TOC and repaint the whole tree instead of preserving its
    // unchanged rows, which visibly flashes while dragging the window border.
    bool isFrameResize = !win->uiState.lastFrameRc.IsEmpty() && !(curState.rc == win->uiState.lastFrameRc);
    win->uiState.lastFrameRc = curState.rc;
    const auto& prevLayout = win->uiState.layout;
    bool prevSidebar = prevLayout.sidebarTopVisible || (prevLayout.sidebarBottomVisible && !prevLayout.favoritesAsTab);

    // skip redundant relayouts when all layout-affecting state is unchanged
    if (IsUiLayoutEq(&curState, &win->uiState.layout) && updateToolbars && sidebarDx == -1) {
        return false;
    }
    // live splitter drag: same width again (WM_SETCURSOR / synthetic
    // WM_MOUSEMOVE) must not re-run layout — that repaints both panes and
    // looks like a 1px shimmer. Fav-splitter calls pass sidebarDx == -1.
    if (sidebarDx > 0 && sidebarDx == win->sidebarDx && !updateToolbars) {
        return false;
    }
    // only cache for default calls; non-default calls (sidebar dragging etc.)
    // must not prevent a subsequent default call from running. A hidden
    // frame's layout must not skip the post-show RelayoutFrame (bookmarks
    // TreeView items inserted while hidden stay blank until rebuilt).
    if (updateToolbars && sidebarDx == -1 && HwndIsVisible(win->hwndFrame)) {
        win->uiState.layout = curState;
    } else {
        win->uiState.layout = {};
    }

    // apply the desired visibility of the sidebar / AI chat panels (no-ops
    // when unchanged). All the inputs are part of the layout snapshot, so a
    // skipped relayout means the windows are already in the desired state.
    {
        const MainWindow::UIState& ui = win->uiState;
        WindowTab* cur = win->CurrentTab();
        bool favAsTab = cur && cur->IsFavoritesTab();
        bool topVis = !favAsTab && ui.sidebarTopVisible;
        bool middleVis = !favAsTab && ui.sidebarMiddleVisible;
        bool bottomVis = !favAsTab && ui.sidebarBottomVisible;
        bool aiVis = !favAsTab && ui.aiChatVisible;
        // a floating sidebar has no splitters and shows only when revealed
        bool floats = SidebarFloats(win);
        bool panelsShown = !floats || win->sidebarOverlayShown;
        win->sidebarSplitter->SetIsVisible((topVis || bottomVis) && !floats);
        HwndSetVisible(win->sidebarTop->hwnd, topVis && panelsShown);
        win->sidebarPanelsSplitter->SetIsVisible(topVis && bottomVis && !floats);
        HwndSetVisible(win->sidebarMiddle->hwnd, middleVis && panelsShown);
        win->sidebarMiddleSplitter->SetIsVisible(middleVis && !floats);
        HwndSetVisible(win->sidebarBottom->hwnd, bottomVis && panelsShown);
        HwndSetVisible(win->favoritesTabPanel->hwnd, favAsTab);
        // canvas stays sized under a Favorites tab (only hidden) so switching
        // back does not SetViewPortSize with a 0x0 canvas
        HwndSetVisible(win->hwndCanvas, !favAsTab);
        if (win->hwndAiChatBox) {
            HwndSetVisible(win->hwndAiChatBox, aiVis);
            win->aiChatSplitter->SetIsVisible(aiVis);
        }
    }

    if (gRedrawLog) {
        RECT r = ToRECT(rc);
        LogRedraw(StrL("RelayoutFrame"), win->hwndFrame, &r);
    }

    if (win->InBlankPresentation()) {
        SigBarSetVisible(win, false);
        PageInfoBarSetVisible(win, false);
        // make the black/white canvas cover the entire window
        HwndMoveWindow(win->hwndCanvas, &rc);
        gAfterLayout.Call(win);
        return true;
    }

    // inset by border for resize hit-testing (only with custom caption, not when maximized/fullscreen)
    if (win->tabsInTitlebar && !IsZoomed(win->hwndFrame) && !win->IsFullScreenOrPresentation()) {
        rc.x += kFrameBorderSize;
        rc.y += kFrameBorderSize;
        rc.dx -= 2 * kFrameBorderSize;
        rc.dy -= 2 * kFrameBorderSize;
    }

    // hide overlay scrollbars before relayout so they don't appear at
    // stale positions while child windows are being repositioned
    OverlayScrollbarHide(win->overlayScrollV);
    OverlayScrollbarHide(win->overlayScrollH);

    // Never send WM_SETREDRAW to a hidden frame: nothing paints while hidden
    // so there's nothing to suppress, and DefWindowProc's WM_SETREDRAW TRUE
    // handling *shows* the window, which would flash a normal-size standard-
    // caption window during startup, before ShowMainWindow / LoadDocument
    // show it with the intended state.
    // splitter drag (sidebarDx >= 0) is a live sibling resize: WM_SETREDRAW
    // would hide the frame on every mouse move and flash the TOC through the
    // transparent WebView2 in the strip the canvas just inherited
    bool isSplitterDrag = sidebarDx != -1;
    // dragging the splitter between the sidebar panels is just as live
    bool isLiveDrag = isSplitterDrag || win->uiState.panelsDrag;
    // Fullscreen changes both the canvas origin and size while frame redraw is
    // disabled. Preserving its old screen bits copies the normal-window tabs,
    // toolbar, and document into the fullscreen surface until a later paint.
    // At startup the restored-size canvas never painted: its bits are garbage.
    bool discardCanvasBits =
        gIsStartup || win->suppressFrameRedraw || (isSplitterDrag && IsBrowserDocController(win->ctrl));
    bool suppressIntermediateRedraws =
        !isLiveDrag && !isFrameResize && !win->suppressFrameRedraw && HwndIsVisible(win->hwndFrame);
    if (suppressIntermediateRedraws) {
        // suppress intermediate repaints during relayout
        SendMessageW(win->hwndFrame, WM_SETREDRAW, FALSE, 0);
    }

    DeferWinPosHelper dh;

    // the splitters are positioned into this window's coordinates
    if (win->frameRoot) {
        win->frameRoot->SetBounds(HwndClientRect(win->hwndFrame));
    }

    WindowTab* curTab = win->CurrentTab();
    bool favAsTab = curTab && curTab->IsFavoritesTab();
    bool topVisible = !favAsTab && win->uiState.sidebarTopVisible;
    bool middleVisible = !favAsTab && win->uiState.sidebarMiddleVisible;
    bool bottomVisible = !favAsTab && win->uiState.sidebarBottomVisible;
    bool sidebarVisible = topVisible || bottomVisible;
    bool sidebarFloats = sidebarVisible && SidebarFloats(win);
    // what takes a column in the layout; a floating sidebar is placed over the canvas
    bool layTop = topVisible && !sidebarFloats;
    bool layMiddle = middleVisible && !sidebarFloats;
    bool layBottom = bottomVisible && !sidebarFloats;
    bool laySidebar = sidebarVisible && !sidebarFloats;
    bool aiChatVisible = !favAsTab && win->uiState.aiChatVisible && win->hwndAiChatBox;
    bool showCaption = !win->IsFullScreenOrPresentation() && win->tabsInTitlebar && gSettings->showCaption;
    bool showingMenuBar = IsShowingMenuBarRebar(win);
    bool showTabsBar = !win->IsFullScreenOrPresentation() && !win->tabsInTitlebar && win->tabsVisible;
    bool showMenuRebar = showingMenuBar && (!win->tabsInTitlebar || win->IsFullScreen());
    bool showToolbar = win->isToolbarVisible;
    bool toolbarBottom = showToolbar && ToolbarAtBottom();

    int tabHeight = GetTabbarHeight(win->hwndFrame);
    if (showCaption) {
        SyncCaptionLayout(win);
    }
    int captionHeight = showCaption ? win->captionLayout->Layout(ExpandInf()).dy : 0;
    win->captionDyForMica = captionHeight;
    UpdateFrameMica(win);
    // UpdateFrameMica may toggle WS_CAPTION + SWP_FRAMECHANGED, updating the client rect
    if (win->frameRoot) {
        win->frameRoot->SetBounds(HwndClientRect(win->hwndFrame));
    }
    int menuBarDy = showMenuRebar ? GetMenuBarRebarHeight(win) : 0;
    int rebarDy = 0;
    if (showToolbar && win->hwndToolbar) {
        rebarDy = ToolbarDyForWidth(win, HwndClientRect(win->hwndFrame).dx);
    }

    SetVis(win->captionLayout, showCaption);
    SetVis(win->tabsSlot, showTabsBar);
    SetVis(win->menuSlot, showMenuRebar);
    SetVis(win->toolbarTopSlot, showToolbar && !toolbarBottom);
    SetVis(win->toolbarBottomSlot, showToolbar && toolbarBottom);
    win->tabsSlot->dy = tabHeight;
    win->menuSlot->dy = menuBarDy;
    win->toolbarTopSlot->dy = rebarDy;
    win->toolbarBottomSlot->dy = rebarDy;
    bool showSigBar = !favAsTab && SigBarWanted(win);
    HWND hwndSigBar = showSigBar ? SigBarEnsure(win) : nullptr;
    showSigBar = hwndSigBar != nullptr;
    int sigBarDy = showSigBar ? SigBarDy(win) : 0;
    SetVis(win->sigBarSlot, showSigBar);
    win->sigBarSlot->dy = sigBarDy;
    // the page info bar: a row of its own, or over the bottom of the canvas
    bool infoBarRow = !favAsTab && PageInfoBarTakesRow(win);
    bool infoBarOverlay = !favAsTab && PageInfoBarOverlays(win);
    HWND hwndInfoBar = (infoBarRow || infoBarOverlay) ? PageInfoBarEnsure(win) : nullptr;
    infoBarRow = infoBarRow && hwndInfoBar;
    infoBarOverlay = infoBarOverlay && hwndInfoBar;
    int infoBarDy = infoBarRow ? PageInfoBarDy(win) : 0;
    SetVis(win->pageInfoBarSlot, infoBarRow);
    win->pageInfoBarSlot->dy = infoBarDy;

    // leave at least this much canvas for the document when sidebar is open
    constexpr int kMinDocCanvasDx = 200;
    int sidebarDxApplied = 0;
    if (sidebarVisible) {
        if (sidebarDx > 0) {
            win->sidebarDx = sidebarDx; // splitter drag
        }
        sidebarDxApplied = win->sidebarDx;
        if (0 == sidebarDxApplied) {
            // not laid out yet: width the panels were created with
            // (gSettings->sidebarDx, see CreateSidebarPanel)
            sidebarDxApplied = HwndClientRect(win->sidebarTop->hwnd).dx;
        }
        if (0 == sidebarDxApplied) {
            sidebarDxApplied = rc.dx / 4;
        }
        // never too narrow; max leaves kMinDocCanvasDx for the document
        // (was hard-capped at half the frame, which cut long favorite names)
        int maxSidebarDx = std::max(kSidebarMinDx, rc.dx - kMinDocCanvasDx);
        sidebarDxApplied = limitValue(sidebarDxApplied, kSidebarMinDx, maxSidebarDx);
        win->sidebarDx = sidebarDxApplied; // remember what's applied
    }

    // A live frame or splitter resize must not nudge the sidebar origin. The
    // 1px caption-border inset can disagree with the HWND's x. Only pin when
    // the sidebar is on the left: on the right, side.x is the right pane and
    // using it as rc.x stacked fav+canvas at the same x (issue-2165).
    if ((isFrameResize || isSplitterDrag) && laySidebar && prevSidebar && !prevLayout.sidebarAutoHide &&
        !SidebarOnRightLayout()) {
        HWND sideHwnd = topVisible ? win->sidebarTop->hwnd : win->sidebarBottom->hwnd;
        if (sideHwnd) {
            Rect side = ChildPosWithinParent(sideHwnd);
            if (!side.IsEmpty()) {
                int right = rc.x + rc.dx;
                rc.x = side.x;
                rc.dx = std::max(0, right - rc.x);
                if (isFrameResize) {
                    sidebarDxApplied = side.dx;
                    win->sidebarDx = side.dx;
                }
            }
        }
    }

    int chromeDy = captionHeight + (showTabsBar ? tabHeight : 0) + menuBarDy + rebarDy + sigBarDy + infoBarDy;
    int contentDy = std::max(rc.dy - chromeDy, 0);

    // the bottom panel takes what the top and middle ones leave
    int nPanels = middleVisible ? 3 : 2;
    int tocDy = 0;
    if (topVisible) {
        if (!bottomVisible) {
            tocDy = contentDy;
        } else {
            tocDy = gSettings->tocDy;
            if (tocDy > 0) {
                tocDy = limitValue(gSettings->tocDy, 0, contentDy);
            } else {
                tocDy = contentDy / nPanels;
            }
            tocDy = limitValue(tocDy, kTocMinDy, contentDy - (nPanels - 1) * kTocMinDy);
        }
    }
    int middleDy = 0;
    if (middleVisible) {
        int restDy = contentDy - tocDy - kSplitterDy;
        middleDy = gSettings->sidebarMiddleDy > 0 ? gSettings->sidebarMiddleDy : restDy / 2;
        middleDy = limitValue(middleDy, kTocMinDy, std::max(kTocMinDy, restDy - kTocMinDy));
    }

    int aiChatDx = 0;
    if (aiChatVisible) {
        aiChatDx = win->aiChatDx;
        if (aiChatDx <= 0) {
            aiChatDx = rc.dx * 3 / 8;
        }
        int availDx = rc.dx - (laySidebar ? sidebarDxApplied + kSplitterDx : 0);
        aiChatDx = limitValue(aiChatDx, kSidebarMinDx, availDx / 2);
        win->aiChatDx = aiChatDx;
    }

    SetVis(win->sidebarTopSlot, layTop);
    SetVis(win->sidebarMiddleSlot, layMiddle);
    SetVis(win->sidebarMiddleSplitter, layMiddle);
    SetVis(win->sidebarBottomSlot, layBottom);
    SetVis(win->favoritesTabSlot, favAsTab);
    SetVis(win->sidebarPanelsSplitter, layTop && layBottom);
    SetVis(win->sidebarSplitter, laySidebar);
    SetVis(win->aiChatSplitter, aiChatVisible);
    SetVis(win->aiChatSlot, aiChatVisible);

    win->sidebarTopSlot->dx = sidebarDxApplied;
    win->sidebarTopSlot->dy = tocDy;
    win->sidebarMiddleSlot->dx = sidebarDxApplied;
    win->sidebarMiddleSlot->dy = middleDy;
    win->sidebarBottomSlot->dx = sidebarDxApplied;
    win->aiChatSlot->dx = aiChatDx;
    if (win->frameLayout) {
        win->frameLayout->rtl = SidebarOnRightLayout();
    }
    // the hairline goes on the document side of the bar: the side pane's color
    // then stops at it instead of showing on both sides
    if (win->sidebarSplitter) {
        win->sidebarSplitter->lineSide = SidebarOnRightLayout() ? -1 : 1;
    }
    if (win->aiChatSplitter) {
        win->aiChatSplitter->lineSide = SidebarOnRightLayout() ? 1 : -1;
    }

    // chrome HWNDs only move when updateToolbars (splitter drag skips them)
    bool capTwoRow = showCaption && showingMenuBar;
    bool capHasFileTabs = showCaption && WinHasFileTabs(win);
    BindSlot(win->tabsSlot, win->tabsCtrl ? win->tabsCtrl->hwnd : nullptr, &dh, updateToolbars && showTabsBar);
    BindSlot(win->menuSlot, win->hwndMenuReBar, &dh, updateToolbars && showMenuRebar);
    BindSlot(win->capMenuSlot, win->hwndMenuReBar, &dh, updateToolbars && capTwoRow);
    BindSlot(win->capTabsRow1, win->tabsCtrl ? win->tabsCtrl->hwnd : nullptr, &dh,
             updateToolbars && showCaption && !capTwoRow);
    BindSlot(win->capTabsRow2, win->tabsCtrl ? win->tabsCtrl->hwnd : nullptr, &dh,
             updateToolbars && capTwoRow && capHasFileTabs);
    BindSlot(win->toolbarTopSlot, win->hwndToolbar, &dh, updateToolbars && showToolbar && !toolbarBottom);
    BindSlot(win->toolbarBottomSlot, win->hwndToolbar, &dh, updateToolbars && showToolbar && toolbarBottom);
    BindSlot(win->sigBarSlot, hwndSigBar, &dh, showSigBar);
    BindSlot(win->pageInfoBarSlot, hwndInfoBar, &dh, infoBarRow);
    HWND topHwnd = win->sidebarTop->hwnd;
    HWND middleHwnd = win->sidebarMiddle->hwnd;
    HWND bottomHwnd = win->sidebarBottom->hwnd;
    BindSlot(win->sidebarTopSlot, topHwnd, &dh, layTop && !isFrameResize && !isSplitterDrag);
    BindSlot(win->sidebarMiddleSlot, middleHwnd, &dh, layMiddle && !isFrameResize && !isSplitterDrag);
    BindSlot(win->sidebarBottomSlot, bottomHwnd, &dh, layBottom && !isFrameResize && !isSplitterDrag);
    BindSlot(win->favoritesTabSlot, win->favoritesTabPanel->hwnd, &dh, favAsTab);
    BindSlot(win->canvasSlot, win->hwndCanvas, &dh, !discardCanvasBits);
    BindSlot(win->aiChatSlot, win->hwndAiChatBox, &dh, aiChatVisible);

    win->chromeLayout->Layout(Tight({rc.dx, rc.dy}));
    win->chromeLayout->SetBounds(rc);
    if (discardCanvasBits) {
        dh.MoveWindowNoCopyBits(win->hwndCanvas, win->canvasSlot->lastBounds);
    }
    // Frame resize: keep the sidebar's x/width, only stretch its height.
    // Splitter drag: keep x/y/height, only stretch its width.
    if (isFrameResize) {
        if (layTop) {
            StretchHwndHeight(dh, topHwnd, win->sidebarTopSlot->lastBounds);
        }
        if (layMiddle) {
            StretchHwndHeight(dh, middleHwnd, win->sidebarMiddleSlot->lastBounds);
        }
        if (layBottom) {
            StretchHwndHeight(dh, bottomHwnd, win->sidebarBottomSlot->lastBounds);
        }
    } else if (isSplitterDrag) {
        if (layTop) {
            StretchHwndWidth(dh, topHwnd, win->sidebarTopSlot->lastBounds);
        }
        if (layMiddle) {
            StretchHwndWidth(dh, middleHwnd, win->sidebarMiddleSlot->lastBounds);
        }
        if (layBottom) {
            StretchHwndWidth(dh, bottomHwnd, win->sidebarBottomSlot->lastBounds);
        }
    }

    HwndSlot* chromeSlots[] = {
        win->tabsSlot,         win->menuSlot,    win->toolbarTopSlot, win->toolbarBottomSlot, win->capMenuSlot,
        win->capTabsRow1,      win->capTabsRow2, win->sidebarTopSlot, win->sidebarMiddleSlot, win->sidebarBottomSlot,
        win->favoritesTabSlot, win->canvasSlot,  win->aiChatSlot,     win->sigBarSlot,        win->pageInfoBarSlot};
    for (HwndSlot* s : chromeSlots) {
        ClearSlotDefer(s);
    }

    if (showCaption) {
        win->captionRect = win->captionLayout->lastBounds;
        if (updateToolbars) {
            RelayoutCaption(win);
        }
    }

    // in overlay mode the toolbar floats over the canvas and is positioned
    // separately (see PositionOverlayToolbar below); don't touch its visibility
    // here so a relayout doesn't flash it on/off
    if (updateToolbars && !win->isToolbarOverlay) {
        ShowWindow(win->hwndToolbar, win->isToolbarVisible ? SW_SHOW : SW_HIDE);
    }

    dh.End();
    SigBarSetVisible(win, showSigBar);
    if (showSigBar) {
        SigBarUpdate(win);
    }
    PageInfoBarSetVisible(win, infoBarRow || infoBarOverlay);
    PageInfoBarPlaceOverlay(win);
    PageInfoBarUpdate(win);
    UpdateCaptionOverlay(win, CaptionUpdate::Layout);

    // the floating sidebar's column: the canvas edge on the sidebar's side
    if (sidebarFloats) {
        Rect canvasRc = win->canvasSlot->lastBounds;
        int dx = std::min(sidebarDxApplied, canvasRc.dx);
        int x = SidebarOnRightLayout() ? canvasRc.x + canvasRc.dx - dx : canvasRc.x;
        win->sidebarOverlayRc = {x, canvasRc.y, dx, canvasRc.dy};
        win->sidebarOverlayTopDy = bottomVisible ? tocDy : canvasRc.dy;
        win->sidebarOverlayMiddleDy = middleDy;
    }
    UpdateSidebarOverlay(win, SidebarOverlayUpdate::Layout);

    if (isSplitterDrag) {
        if (discardCanvasBits) {
            FillCanvasThemeBackground(win->hwndCanvas);
        }
    }

    if (favAsTab) {
        // above the hidden canvas so mouse hits the tree
        HWND tabHwnd = win->favoritesTabPanel->hwnd;
        SetWindowPos(tabHwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        LayoutSidebarPanel(win->favoritesTabPanel);
    }

    // Canvas size/position may have changed (e.g. first open shows the ToC via
    // deferred ScheduleUiUpdate after "Errors in document" was created against
    // the full-width canvas). Re-anchor notifications now; UpdateCanvasSize may
    // not run if only position changed, and first-open layout used to skip
    // IsWindowVisible notifs while parents were mid-show.
    RelayoutNotifications(win->hwndCanvas);

    if (suppressIntermediateRedraws) {
        // re-enable redraw and invalidate once
        SendMessageW(win->hwndFrame, WM_SETREDRAW, TRUE, 0);
        // RDW_ALLCHILDREN ensures notification windows (children of canvas) also repaint.
        // RDW_FRAME repaints the canvas's non-client area, i.e. the window scrollbars:
        // WM_SETREDRAW FALSE clears WS_VISIBLE on the frame, so the SetScrollInfo /
        // ShowScrollBar done by the UpdateScrollbars that this relayout triggers has
        // nothing to paint on, and the bar was left a blank strip (issue #5850).
        // The frame's own RDW_FRAME below does not reach child windows.
        RedrawWindow(win->hwndCanvas, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
        // RDW_ALLCHILDREN for the frame too: WM_SETREDRAW FALSE above discards update
        // regions that were already pending on the tab bar and toolbar, and without it
        // nothing invalidates them again, so they kept whatever pixels were on screen —
        // the document showing through the caption row after leaving full screen
        // (issue #5866). Matches EndFrameRedrawSuppression, which has always done this.
        RedrawWindow(win->hwndFrame, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
    }
    if (win->uiState.aiChatVisible && win->hwndAiChatBox) {
        RelayoutAIChatPanel(win);
    }
    // A frame-size drag does not move the splitter; invalidating it paints a
    // 1-2px strip against the TOC and looks like the tree is shimmering.
    if (!isFrameResize) {
        if (laySidebar) {
            win->sidebarSplitter->Invalidate();
        }
        if (layTop && layBottom) {
            win->sidebarPanelsSplitter->Invalidate();
        }
        if (layMiddle) {
            win->sidebarMiddleSplitter->Invalidate();
        }
    }
    if (updateToolbars && win->isToolbarVisible) {
        RedrawWindow(win->hwndToolbar, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    // during a live splitter drag we must paint synchronously: WM_PAINT is
    // starved by the stream of WM_MOUSEMOVE messages
    if (win->uiState.panelsDrag && bottomVisible) {
        // the bottom panel moved: its children (filter box) aren't invalidated by that
        RedrawWindow(bottomHwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }
    if (isLiveDrag) {
        RedrawWindow(win->hwndFrame, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
    }
    if (updateToolbars && win->tabsInTitlebar && !win->IsFullScreen()) {
        HwndInvalidateRect(win->hwndFrame, win->captionRect, true);
        if (win->hwndMenuReBar && HwndIsVisible(win->hwndMenuReBar)) {
            RedrawWindow(win->hwndMenuReBar, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        if (win->tabsCtrl && win->tabsCtrl->IsVisible()) {
            RedrawWindow(win->tabsCtrl->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE);
        }
    }

    // TODO: if a document with ToC and a broken document are loaded
    //       and the first document is closed with the ToC still visible,
    //       we have the bookmarks visible but !win->ctrl
    // SetSidebarVisibility relies on this for initialization. A live window
    // resize must not: SelectItem redraws the tree and shimmers the rows.
    if (IsSidebarViewShown(win, SidebarView::Bookmarks) && win->ctrl && !isFrameResize) {
        UpdateTocSelection(win, win->ctrl->CurrentPageNo());
    }

    // reposition overlay scrollbars after relayout (they were hidden at the
    // start to prevent stale positioning); skip during fullscreen transitions
    // where EndFrameRedrawSuppression handles this
    if (!win->suppressFrameRedraw) {
        UpdateOverlayScrollbarPositions(win);
    }

    // float the toolbar over the canvas last, after the canvas/frame repaints
    // above, so they don't paint over it; visibility is driven by mouse
    // proximity, not by relayout
    if (win->isToolbarOverlay && updateToolbars) {
        PositionOverlayToolbar(win);
        if (win->toolbarOverlayShown) {
            RedrawWindow(win->hwndToolbar, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
    }
    // HDWP can deliver a 0x0 WM_SIZE before the canvas's final size; LoadDocument
    // Relayout then left pendingRelayout. The HWND is placed now — finish layout.
    FinishPendingDocumentRelayout(win);
    gAfterLayout.Call(win);
    return true;
}

static void BeginFrameRedrawSuppression(MainWindow* win) {
    if (win->suppressFrameRedraw) {
        return;
    }
    win->suppressFrameRedraw = true;
    // only send WM_SETREDRAW to a visible frame: for a hidden one there's
    // nothing to suppress and re-enabling would show the window (DefWindowProc
    // implements WM_SETREDRAW TRUE by showing it)
    win->frameRedrawSuppressSent = HwndIsVisible(win->hwndFrame);
    if (win->frameRedrawSuppressSent) {
        SendMessageW(win->hwndFrame, WM_SETREDRAW, FALSE, 0);
    }
}

static void EndFrameRedrawSuppression(MainWindow* win) {
    if (!win->suppressFrameRedraw) {
        return;
    }
    win->suppressFrameRedraw = false;
    if (win->frameRedrawSuppressSent) {
        SendMessageW(win->hwndFrame, WM_SETREDRAW, TRUE, 0);
        win->frameRedrawSuppressSent = false;
    }
    HwndInvalidate(win->hwndCanvas);
    // Finish the transition with real pixels before returning to the message
    // loop. RedrawWindow dispatches WM_PAINT synchronously, but GDI and DWM can
    // still defer the result and briefly present the copied pre-transition surface.
    RedrawWindow(win->hwndFrame, nullptr, nullptr,
                 RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
    GdiFlush();
    DwmFlush();
}

static void UpdateOverlayScrollbarPositions(MainWindow* win) {
    if (win->overlayScrollV) {
        OverlayScrollbarUpdatePos(win->overlayScrollV);
    }
    if (win->overlayScrollH) {
        OverlayScrollbarUpdatePos(win->overlayScrollH);
    }
}

// perform all UI work requested via ScheduleUiUpdate since the last update
static void FrameUpdateUi(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    MainWindow::UIState& ui = win->uiState;
    ui.updatePending = false;
    bool updateToolbars = ui.updateToolbars;
    int sidebarDx = ui.sidebarDx;
    ui.updateToolbars = false;
    ui.sidebarDx = -1;
    // RelayoutFrame skips when nothing layout-affecting changed (a force is
    // requested by clearing win->uiState.layout)
    bool didLayout = RelayoutFrame(win, updateToolbars, sidebarDx);
    ui.panelsDrag = false;
    if (!didLayout) {
        // layout snapshot unchanged, so RelayoutFrame returned early; still
        // finish a LoadDocument Relayout that was waiting for the canvas
        FinishPendingDocumentRelayout(win);
    }
    if (didLayout) {
        // maximize/restore toggles DWM border (hide when maximized; issue #5851)
        UpdateWindowFrameBorderColor(win);
        // re-anchor the floating find bar over the (possibly moved) search icon
        FindBarReposition(win);
        RepositionSelectionToolbar(win);
        RepositionAnnotEditToolbar(win);
        if (win->IsFullScreenOrPresentation()) {
            Rect fullscreen = HwndGetFullscreenRect(win->hwndFrame);
            Rect rect = HwndWindowRect(win->hwndFrame);
            // Windows can alter the frame size on its own (display rotation,
            // XP-era quirks). MoveWindow is a no-op while WS_MAXIMIZE is set
            // (EnterFullScreen adds it), so use SetWindowPos (issue #1106).
            if (rect != fullscreen && rect != GetVirtualScreenRect()) {
                uint flags = SWP_NOACTIVATE | SWP_NOZORDER;
                SetWindowPos(win->hwndFrame, nullptr, fullscreen.x, fullscreen.y, fullscreen.dx, fullscreen.dy, flags);
                RepositionAnnotEditToolbar(win);
            }
        }
    }
    if (ui.toolbarDirty) {
        ui.toolbarDirty = false;
        if (win->hwndToolbar) {
            RedrawWindow(win->hwndToolbar, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
    }
    if (ui.tabsDirty) {
        ui.tabsDirty = false;
        if (win->tabsCtrl && win->tabsCtrl->IsVisible()) {
            RedrawWindow(win->tabsCtrl->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE);
        }
    }
    if (ui.sidebarDirty) {
        ui.sidebarDirty = false;
        bool topVisible = ui.sidebarTopVisible;
        bool bottomVisible = ui.sidebarBottomVisible;
        if (topVisible) {
            RedrawWindow(win->sidebarTop->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        if (ui.sidebarMiddleVisible) {
            RedrawWindow(win->sidebarMiddle->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
            win->sidebarMiddleSplitter->Invalidate();
        }
        if (bottomVisible) {
            RedrawWindow(win->sidebarBottom->hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
        if (topVisible || bottomVisible) {
            win->sidebarSplitter->Invalidate();
        }
        if (topVisible && bottomVisible) {
            win->sidebarPanelsSplitter->Invalidate();
        }
    }
}

// Request an async, coalesced UI update: records what needs to happen and
// posts one uitask; any further requests before it's handled are folded
// into the same pass. Prefer this over direct relayout/RedrawWindow calls
// to avoid excessive repaints. sidebarDx >= 0 relayouts with a new sidebar
// width (splitter dragging).
void ScheduleUiUpdate(MainWindow* win, u32 flags, int sidebarDx) {
    if (!win || !win->hwndFrame) {
        return;
    }
    MainWindow::UIState& ui = win->uiState;
    if (flags & kUiForceRelayout) {
        ui.layout = {};
    }
    if (!(flags & kUiNoToolbars)) {
        ui.updateToolbars = true;
    }
    if (sidebarDx >= 0) {
        ui.sidebarDx = sidebarDx; // last request wins
    }
    if (flags & kUiToolbarDirty) {
        ui.toolbarDirty = true;
    }
    if (flags & kUiTabsDirty) {
        ui.tabsDirty = true;
    }
    if (flags & kUiSidebarDirty) {
        ui.sidebarDirty = true;
    }
    if (flags & kUiPanelsDrag) {
        ui.panelsDrag = true;
    }
    if (ui.updatePending) {
        return; // one FrameUpdateUi is already queued; it'll pick this up
    }
    ui.updatePending = true;
    PostForWindow(win, FrameUpdateUi, "FrameUpdateUi");
}

// Apply TOC/favorites fonts and TreeView row height for an explicit DPI
// (WM_DPICHANGED wParam; may differ from GetDpiForWindow during drag).
static void ApplySidebarDpiFonts(MainWindow* win, int dpi) {
    if (!win || dpi <= 0) {
        return;
    }
    PlatformFont* treeFont = GetAppTreeFontForDpi(dpi);
    PlatformFont* appFont = GetAppFontForDpi(dpi);

    if (win->tocTreeView && win->tocTreeView->hwnd) {
        HwndSetTreeFontForDpi(win->tocTreeView->hwnd, treeFont->GetHFont(), dpi);
    }
    if (win->favTreeView && win->favTreeView->hwnd) {
        HwndSetTreeFontForDpi(win->favTreeView->hwnd, treeFont->GetHFont(), dpi);
    }
    // the panel headers' icons and ✕; forces a layout even if a panel's size in
    // pixels is unchanged
    UpdateSidebarPanelsDpi(win, dpi);
    if (win->pageThumbs) {
        win->pageThumbs->font = appFont;
        win->pageThumbs->dpi = dpi;
        SidebarPagesChanged(win);
    }
    SignaturesCtrlColorsAndDpi(win, dpi);
    LayersCtrlColorsAndDpi(win, dpi);
    SigBarUpdate(win);
    if (win->tocFilterEdit) {
        win->tocFilterEdit->SetFont(appFont);
    }
    if (win->favFilterEdit) {
        win->favFilterEdit->SetFont(appFont);
    }
    // the room for the favorites' row icons and the rows follow the DPI
    UpdateFavTreeIcons(win);
    UpdateTreeRowHeight(win->tocTreeView);
    UpdateTreeRowHeight(win->favTreeView);
    // re-layout the panels
    SidebarPanel* panels[] = {win->sidebarTop, win->sidebarMiddle, win->sidebarBottom, win->favoritesTabPanel};
    for (SidebarPanel* p : panels) {
        if (p) {
            SendMessageW(p->hwnd, WM_SIZE, 0, 0);
        }
    }
}

// Full chrome refresh after a DPI change (or when drag settles). Ported from
// sumatrapdf-plus multi-monitor DPI handling: rebuild toolbar/menu fonts and
// icons, re-apply sidebar tree metrics, relayout caption/tabs/frame.
// Posted from WM_DPICHANGED so a nested DPI message cannot run this on the
// same stack (DameWare / RDP 96 vs 120 used to heap-corrupt RecreateFindBar).
static void ApplyMainWindowDpiChromeRefresh(MainWindow* win, HWND hwnd) {
    int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGetForHwnd(hwnd);
    win->frameDpi = dpi;
    logf("ApplyMainWindowDpiChromeRefresh: dpi=%d\n", dpi);

    HideSelectionToolbar(win);
    HideAnnotationHoverOverlay(win);
    // the icon pixmaps are cached per size, so everything holding one has to
    // re-fetch it at the new DPI
    HomePageInvalidateLayoutCache();
    // Rebind every cached pixmap before anything below can paint. FindBar
    // layout (and a nested WM_PAINT) used to hit the toolbar of `win` while it
    // still held pixmaps of the old size; ReCreateToolbar is too late for that.
    for (MainWindow* w : gWindows) {
        DpiScope dpiScope(w->hwndFrame);
        UpdateToolbarAfterThemeChange(w);
        RefreshSelectionToolbarIcons(w);
        RefreshAnnotEditToolbar(w);
        RefreshAnnotationHoverOverlay(w);
    }
    for (MainWindow* w : gWindows) {
        DpiScope dpiScope(w->hwndFrame);
        FindBarUpdateDpi(w);
        UpdateFindWindowTheme(w);
    }

    bool menuRebarVisible = IsShowingMenuBarRebar(win);
    if (menuRebarVisible) {
        DestroyMenuBarRebar(win);
    }

    RebuildMenuBarForWindow(win);
    ReCreateToolbar(win);

    if (menuRebarVisible && IsMenubarVisible()) {
        CreateMenuBarRebar(win);
        ShowMenuBarRebar(win);
    }

    if (win->tabsCtrl) {
        win->tabsCtrl->SetFont(GetAppFontForDpi(dpi));
        UpdateTabWidth(win);
    }
    ApplySidebarDpiFonts(win, dpi);
    HomePageOnDpiChanged(win, dpi);
    UpdateAIChatDpi(win, dpi);

    // window margin / page spacing are dpi-scaled, so they change too
    DisplayModel* dm = win->AsFixed();
    if (dm) {
        dm->SetUiDpi(dpi);
    }

    win->uiState.layout = {};
    RelayoutFrame(win, true, -1);
    RelayoutCaption(win);
    UpdateOverlayScrollbarPositions(win);
    FindBarReposition(win);
    RepositionSelectionToolbar(win);
    RepositionAnnotEditToolbar(win);

    MainWindowRerender(win, true);
    uint flags = RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN | RDW_UPDATENOW;
    RedrawWindow(hwnd, nullptr, nullptr, flags);
    if (win->tabsInTitlebar && !win->captionRect.IsEmpty()) {
        RECT r = ToRECT(win->captionRect);
        RedrawWindow(hwnd, &r, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW);
    }
}

static void RunPostedDpiChromeRefresh(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->hwndFrame) {
        return;
    }
    // clear first so a WM_DPICHANGED during Apply can queue a follow-up
    win->dpiChromeRefreshPosted = false;
    ApplyMainWindowDpiChromeRefresh(win, win->hwndFrame);
}

static void ScheduleDpiChromeRefresh(MainWindow* win) {
    if (!win || !win->hwndFrame || win->dpiChromeRefreshPosted) {
        return;
    }
    win->dpiChromeRefreshPosted = true;
    // Defer the refresh so it does not re-enter WM_DPICHANGED.
    PostForWindow(win, RunPostedDpiChromeRefresh, "DpiChromeRefresh");
}

// WM_DPICHANGED: frame moved to a different DPI (or scaling changed).
// explicitDpi: LOWORD(wParam) from WM_DPICHANGED — trust it during cross-monitor
// drag when GetDpiForWindow can lag (sumatrapdf-plus / issue #5827).
// force: full refresh even when deferring (used after drag settles).
static void OnDpiChanged(MainWindow* win, RECT* suggested, int explicitDpi, bool force) {
    if (!win || !win->hwndFrame) {
        return;
    }
    HWND hwnd = win->hwndFrame;
    int dpi;
    if (explicitDpi > 0) {
        dpi = RoundUp(explicitDpi, 4);
    } else {
        dpi = RoundUp(DpiGetForHwnd(hwnd), 4);
    }
    if (dpi <= 0) {
        dpi = 96;
    }
    DpiSet(dpi, dpi);

    if (suggested) {
        int dx = suggested->right - suggested->left;
        int dy = suggested->bottom - suggested->top;
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, dx, dy, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    bool dpiChanged = dpi != win->frameDpi;
    win->frameDpi = dpi;
    logf("OnDpiChanged: dpi=%d force=%d defer=%d dpiChanged=%d\n", dpi, (int)force, (int)win->deferDpiChromeRefresh,
         (int)dpiChanged);
    // Suggested rect is already applied. A same-DPI WM_DPICHANGED (DameWare
    // floods these) must not rebuild chrome — that was RecreateFindBar in a loop.
    if (!force && !dpiChanged) {
        return;
    }

    if (win->deferDpiChromeRefresh && !force) {
        win->dpiChromeRefreshPending = true;
        if (dpiChanged) {
            ScheduleDpiChromeRefresh(win);
        }
        return;
    }
    ScheduleDpiChromeRefresh(win);
}

// RDP connect/disconnect and some display-mode changes update the session DPI
// without sending WM_DPICHANGED (issue #4581). Re-query each frame and run the
// same chrome refresh as a real DPI change when it moved.
static void MaybeRefreshAllWindowsDpi() {
    for (MainWindow* w : gWindows) {
        if (!IsMainWindowValidAndNotClosing(w) || !w->hwndFrame) {
            continue;
        }
        int dpi = RoundUp(DpiGetForHwnd(w->hwndFrame), 4);
        if (dpi <= 0 || dpi == w->frameDpi) {
            continue;
        }
        logf("MaybeRefreshAllWindowsDpi: hwnd=0x%p old=%d new=%d\n", w->hwndFrame, w->frameDpi, dpi);
        OnDpiChanged(w, nullptr, dpi, true);
    }
}

static bool gDpiDisplayChangePosted = false;

static void MaybeRefreshAllWindowsDpiLater() {
    gDpiDisplayChangePosted = false;
    MaybeRefreshAllWindowsDpi();
}

// Immediate check plus one queued re-check: GetDpiForWindow can still report
// the pre-RDP value when WM_DISPLAYCHANGE first arrives.
static void ScheduleDpiRefreshAfterDisplayChange() {
    MaybeRefreshAllWindowsDpi();
    if (gDpiDisplayChangePosted) {
        return;
    }
    gDpiDisplayChangePosted = true;
    uitask::Post(MkFunc0Void(MaybeRefreshAllWindowsDpiLater), "DpiAfterDisplayChange");
}

struct CollectTopWindowsCtx {
    Vec<HWND>* hwnds;
};

static BOOL CALLBACK CollectTopWindowsProc(HWND hwnd, LPARAM lp) {
    auto* ctx = (CollectTopWindowsCtx*)lp;
    if (HwndIsVisible(hwnd)) {
        VecAppend(*ctx->hwnds, hwnd);
    }
    return TRUE;
}

// Debug: pretend the app moved to a monitor with a different scaling. Cycles
// DPI override 0 (system) -> 125% -> 150% -> 75% and sends every top-level
// window a WM_DPICHANGED with a suggested rect scaled the way Windows would, so
// DPI change handling can be exercised without a second monitor. 75% is there
// because the interesting bugs are in the direction where the window's DPI is
// *below* the system DPI (code that floors a per-window size with a system-DPI
// one only breaks that way).
// Debug builds only (gCommandsDebugOnly hides it from the palette elsewhere;
// this also covers a Shortcuts entry naming the command directly).
static void ToggleDpiOverride() {
    if (!gIsDebugBuild) {
        return;
    }
    int next = 125;
    int current = GetDpiOverride();
    if (current == 125) {
        next = 150;
    } else if (current == 150) {
        next = 75;
    } else if (current == 75) {
        next = 0;
    }

    Vec<HWND> hwnds;
    CollectTopWindowsCtx ctx{&hwnds};
    EnumThreadWindows(GetCurrentThreadId(), CollectTopWindowsProc, (LPARAM)&ctx);
    int n = len(hwnds);

    // snapshot geometry and DPI before switching: the suggested rect scales by
    // the ratio of the old to the new DPI
    Vec<Rect> rects;
    Vec<int> dpis;
    for (HWND hwnd : hwnds) {
        VecAppend(rects, HwndWindowRect(hwnd));
        VecAppend(dpis, DpiGetForHwnd(hwnd));
    }

    SetDpiOverride(next);
    // not DpiGetForHwnd(HWND_DESKTOP): the override deliberately doesn't apply there,
    // so that still reports the (unchanged) system DPI
    int newDpi = n > 0 ? DpiGetForHwnd(hwnds[0]) : DpiGetForHwnd(HWND_DESKTOP);
    logf("ToggleDpiOverride: gDpiOverride=%d, windowDpi=%d systemDpi=%d\n", next, newDpi, DpiGetForHwnd(HWND_DESKTOP));

    for (int i = 0; i < n; i++) {
        int oldDpi = dpis[i] > 0 ? dpis[i] : 96;
        Rect r = rects[i];
        RECT suggested;
        suggested.left = r.x;
        suggested.top = r.y;
        suggested.right = r.x + MulDiv(r.dx, newDpi, oldDpi);
        suggested.bottom = r.y + MulDiv(r.dy, newDpi, oldDpi);
        SendMessageW(hwnds[i], WM_DPICHANGED, MAKEWPARAM(newDpi, newDpi), (LPARAM)&suggested);
    }
}

static void FinishDeferredMainWindowDpiRefresh(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    win->deferDpiChromeRefresh = false;
    if (!win->dpiChromeRefreshPending) {
        return;
    }
    win->dpiChromeRefreshPending = false;
    // Keep the DPI from the last WM_DPICHANGED; do not re-query the monitor.
    int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGetForHwnd(win->hwndFrame);
    OnDpiChanged(win, nullptr, dpi, true);
}

void SetCurrentLanguageAndRefreshUI(Str langCode) {
    if (len(langCode) == 0 || str::Eq(langCode, trans::GetCurrentLangCode())) {
        return;
    }
    SetCurrentLang(langCode);

    for (MainWindow* win : gWindows) {
        RebuildMenuBarForWindow(win);
        UpdateToolbarSidebarText(win);
        AIChatLanguageChanged(win);
        UpdateWindowRtlLayout(win);
    }

    ScheduleSaveSettings();
}

// cycle the toolbar mode show -> overlay -> hide -> show
// (fullscreen uses Fullscreen.Toolbar; home page overlay has no effect, so only
// toggle show <-> hide there)
void ToolbarModeApplied(MainWindow*) {}

static void SetToolbarModeAndApply(int mode) {
    SetToolbarMode(mode);
    for (MainWindow* w : gWindows) {
        ShowOrHideToolbar(w);
    }
}

void MaybeRedrawHomePage() {
    for (MainWindow* w : gWindows) {
        if (w && w->IsCurrentTabAbout()) {
            HomePageRelayout(w);
            w->RedrawAll(true);
        }
    }
}

static void ToggleUniformPageWidth(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetUniformPageWidth(!dm->GetUniformPageWidth());
    dm->Relayout(dm->GetZoomVirtual(), dm->GetRotation());
    dm->SetScrollState(state);
}

static void ToggleTrimEmptyMargins(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetTrimEmptyMargins(!dm->GetTrimEmptyMargins());
    dm->SetScrollState(state);
}

static void ToggleTrimTopBottom(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetTrimTopBottom(!dm->GetTrimTopBottom());
    dm->SetScrollState(state);
}

static void ToggleTrimHeadersFooters(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetTrimHeadersFooters(!dm->GetTrimHeadersFooters());
    dm->SetScrollState(state);
}

static void ToggleFreePan(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    ScrollState state = dm->GetScrollState();
    dm->SetFreePan(!dm->GetFreePan());
    dm->SetScrollState(state);
}

static Point GetSelectionCenter(MainWindow* win) {
    bool hasSelection = win->showSelection && win->CurrentTab()->selectionOnPage;
    if (!hasSelection) {
        return {};
    }
    DisplayModel* dm = win->AsFixed();
    Rect selRect;
    for (SelectionOnPage& sel : *win->CurrentTab()->selectionOnPage) {
        selRect = selRect.Union(sel.GetRect(dm));
    }

    Rect rc = HwndClientRect(win->hwndCanvas);
    Point pt;
    pt.x = (2 * selRect.x) + selRect.dx - (rc.dx / 2);
    pt.y = (2 * selRect.y) + selRect.dy - (rc.dy / 2);
    pt.x = limitValue(pt.x, selRect.x, selRect.x + selRect.dx);
    pt.y = limitValue(pt.y, selRect.y, selRect.y + selRect.dy);
    return pt;
}

static Point GetFirstVisiblePageTopLeft(MainWindow* win) {
    DisplayModel* dm = win->AsFixed();
    int page = dm->FirstVisiblePageNo();
    PageInfo* pageInfo = dm->GetPageInfo(page);
    if (!pageInfo) {
        return {};
    }
    Rect visible = pageInfo->pageOnScreen.Intersect(win->canvasRc);
    return visible.TL();
}

static Point GetCanvasCenter(MainWindow* win) {
    Rect rc = HwndClientRect(win->hwndCanvas);
    auto x = rc.x + (rc.dx / 2);
    auto y = rc.y + (rc.dy / 2);
    return {x, y};
}

static bool IsPointOnPage(DisplayModel* dm, Point& pt) {
    if (!dm) {
        return false;
    }
    if (pt.IsEmpty()) {
        return false;
    }
    int pageNo = dm->GetPageNoByPoint(pt);
    if (!dm->ValidPageNo(pageNo)) {
        return false;
    }
    if (!dm->PageVisible(pageNo)) {
        return false;
    }
    return true;
}

static bool gZoomAroundCenterCanvas = true;

static Point GetSmartZoomPos(MainWindow* win, Point suggestdPoint) {
    // zoom around current selection takes precedence
    DisplayModel* dm = win->AsFixed();
    Point pt = GetSelectionCenter(win);
    if (IsPointOnPage(dm, pt)) {
        return pt;
    }
    // suggestedPoint is typically a current mouse position
    if (IsPointOnPage(dm, suggestdPoint)) {
        return suggestdPoint;
    }
    // or towards the top-left-most part of the first visible page
    // TODO: something better, like center of the screen?
    if (gZoomAroundCenterCanvas) {
        pt = GetCanvasCenter(win);
    } else {
        pt = GetFirstVisiblePageTopLeft(win);
    }
    if (IsPointOnPage(dm, pt)) {
        return pt;
    }
    return {};
}

// if suggestedPoint is provided, it's position on canvas and we'll try to preserve that point after zoom
// if suggestedPoint is nullptr we'll try to pick a smart point to zoom around if smartZoom is true
void SmartZoom(MainWindow* win, float factor, Point* pt, bool smartZoom) {
    if (!win->IsDocLoaded()) {
        return;
    }

    Point ptSmart;
    if (smartZoom) {
        ptSmart = GetSmartZoomPos(win, pt ? *pt : Point{});
        if (!ptSmart.IsEmpty()) {
            pt = &ptSmart;
        }
    }
    if (factor < 0) {
        // if factor is one of kZoomFit* constants, we don't do smartZoom
        // TODO: shouldn't happen if !smartZoom
        pt = nullptr;
    }

    win->ctrl->SetZoomVirtual(factor, pt);
    UpdateToolbarState(win);
    ShowZoomNotification(win, factor);
}

/* Zoom document in window 'hwnd' to zoom level 'zoom'.
   'zoom' is given as a floating-point number, 1.0 is 100%, 2.0 is 200% etc.
*/

static void ChangeZoomLevel(MainWindow* win, float newZoom, bool pagesContinuously) {
    if (!win->IsDocLoaded()) {
        return;
    }

    float zoom = win->ctrl->GetZoomVirtual();
    DisplayMode mode = win->ctrl->GetDisplayMode();
    DisplayMode newMode = pagesContinuously ? DisplayMode::Continuous : DisplayMode::SinglePage;

    if (mode != newMode || zoom != newZoom) {
        float prevZoom = win->CurrentTab()->prevZoomVirtual;
        DisplayMode prevMode = win->CurrentTab()->prevDisplayMode;

        if (mode != newMode) {
            SwitchToDisplayMode(win, newMode);
        }
        OnMenuZoom(win, CmdIdFromVirtualZoom(newZoom));

        // remember the previous values for when the toolbar button is unchecked
        if (kInvalidZoom == prevZoom) {
            win->CurrentTab()->prevZoomVirtual = zoom;
            win->CurrentTab()->prevDisplayMode = mode;
        } else {
            // keep the rememberd values when toggling between the two toolbar buttons
            win->CurrentTab()->prevZoomVirtual = prevZoom;
            win->CurrentTab()->prevDisplayMode = prevMode;
        }
    } else if (win->CurrentTab()->prevZoomVirtual != kInvalidZoom) {
        float prevZoom = win->CurrentTab()->prevZoomVirtual;
        SwitchToDisplayMode(win, win->CurrentTab()->prevDisplayMode);
        SmartZoom(win, prevZoom, nullptr, true);
    }
}

static void FocusPageNoEdit(HWND hwndPageEdit) {
    if (HwndIsFocused(hwndPageEdit)) {
        SendMessageW(hwndPageEdit, WM_SETFOCUS, 0, 0);
    } else {
        HwndSetFocus(hwndPageEdit);
    }
}

static void OnMenuGoToPage(MainWindow* win) {
    if (!win->IsDocLoaded()) {
        return;
    }

    // Don't show a dialog if we don't have to - use the Toolbar instead.
    // In overlay mode the toolbar is only visible while revealed, so reveal it
    // first; focusing the hidden page box did nothing at all (#5916).
    // chaptered docs start at the chapter box, the natural first field
    bool hasChapters = ShowChapterUi(win->ctrl);
    Edit* target = (hasChapters && win->chapterEdit) ? win->chapterEdit : win->pageEdit;
    if (target && !win->InPresentation()) {
        if (win->isToolbarOverlay) {
            RevealOverlayToolbar(win);
            FocusPageNoEdit(target->hwnd);
            return;
        }
        if (win->isToolbarVisible) {
            FocusPageNoEdit(target->hwnd);
            return;
        }
    }

    ShowGoToPageDialog(win);
}

void EnterFullScreen(MainWindow* win, bool presentation) {
    if (!HasPermission(Perm::FullscreenAccess) || gPluginMode) {
        return;
    }

    if (!HwndIsVisible(win->hwndFrame)) {
        return;
    }

    // callers exit one mode before entering the other. Entering on top of it
    // saved the stripped style as the one to restore, leaving a captionless window
    if (win->IsFullScreenOrPresentation()) {
        return;
    }

    if (presentation) {
        ReportIf(!win->ctrl);
        if (!win->IsDocLoaded()) {
            return;
        }

        if (IsZoomed(win->hwndFrame)) {
            win->windowStateBeforePresentation = WIN_STATE_MAXIMIZED;
        } else {
            win->windowStateBeforePresentation = WIN_STATE_NORMAL;
        }
        win->windowMode = WindowMode::Presentation;
        win->hideCursorOnNextMove = true;
    } else {
        win->windowMode = WindowMode::FullScreen;
    }

    // Save window style and rect before hiding anything, since
    // SetMenu(nullptr) can alter the window style bits.
    long ws = GetWindowLong(win->hwndFrame, GWL_STYLE);
    if (!presentation || !win->IsFullScreen()) {
        win->nonFullScreenWindowStyle = ws;
    }
    win->nonFullScreenFrameRect = HwndWindowRect(win->hwndFrame);

    // Hide sidebar before suppressing redraws so the hide takes
    // visual effect immediately, preventing a flash of sidebar at
    // fullscreen size during the transition.
    // TODO: make showFavorites a per-window pref
    bool showFavoritesTmp = gSettings->showFavorites;
    if (presentation && (win->uiState.sidebarTopVisible || gSettings->showFavorites)) {
        SetSidebarVisibility(win, false, false);
    }

    // Set state flags; RelayoutFrame (triggered by SetWindowPos/WM_SIZE)
    // will handle the actual showing/hiding of toolbar and tabs.
    // Fullscreen.Toolbar mode (show / hide / overlay); presentation never has a toolbar.
    bool showMenubarInFS = !presentation && gSettings->fullscreen.showMenubar;
    win->isToolbarVisible = !presentation && ShouldShowToolbar(win);
    win->isToolbarOverlay = !presentation && ShouldOverlayToolbar(win);
    win->toolbarOverlayShown = false;
    win->tabsCtrl->SetIsVisible(false);

    // suppress redraws before any operations that trigger WM_SIZE
    // (SetMenu, SetWindowLong, SetWindowPos all change non-client area)
    BeginFrameRedrawSuppression(win);

    // always remove native menu in fullscreen (WS_CAPTION is stripped, so SetMenu won't work)
    SetMenu(win->hwndFrame, nullptr);
    if (showMenubarInFS) {
        // use rebar-based menu bar which renders in the client area
        CreateMenuBarRebar(win);
    } else {
        DestroyMenuBarRebar(win);
    }

    // remove window styles that add to non-client area
    ws &= ~(WS_CAPTION | WS_THICKFRAME);
    ws |= WS_MAXIMIZE;
    Rect rect = HwndGetFullscreenRect(win->hwndFrame);

    UpdateWindowFrameBorderColor(win);
    // disable DWM rounded corners and border for true edge-to-edge fullscreen
    SetWindowRoundedCorners(win->hwndFrame, false);

    SetWindowLong(win->hwndFrame, GWL_STYLE, ws);
    uint flags = SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER;
    SetWindowPos(win->hwndFrame, nullptr, rect.x, rect.y, rect.dx, rect.dy, flags);

    if (presentation) {
        win->ctrl->SetInPresentation(true);
    } else if (DisplayModel* dm = win->AsFixed()) {
        dm->ApplyFullscreenDisplayMode(true);
        UpdateToolbarState(win);
    }

    // Make sure that no toolbar/sidebar keeps the focus
    HwndSetFocus(win->hwndFrame);
    // restore gSettings->showFavorites changed by SetSidebarVisibility()
    gSettings->showFavorites = showFavoritesTmp;
    // ensure layout is correct after fullscreen transition
    RelayoutFrame(win);
    RepositionAnnotEditToolbar(win);
    // show menu bar rebar after layout positions it correctly
    ShowMenuBarRebar(win);
    if (win->AsBrowser()) {
        BrowserViewRefreshSurface(win->AsBrowser()->docView);
    }
    EndFrameRedrawSuppression(win);

    if (gSettings->preventSleepInFullscreen) {
        SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
    }
}

// After display geometry changes (tablet rotation, resolution change), keep a
// fullscreen/presentation window covering the current monitor and refresh the
// saved restore rect so ExitFullScreen does not restore pre-rotation size.
// (The old code called EnterFullScreen again, but that early-returns when
// already in fullscreen — so rotation left a wrongly sized frame; issue #1106.)
static void ResizeFullScreenToCurrentDisplay(MainWindow* win) {
    if (!win || (!win->IsFullScreenOrPresentation())) {
        return;
    }

    HWND hwnd = win->hwndFrame;
    Rect fsRect = HwndGetFullscreenRect(hwnd);
    Rect cur = HwndWindowRect(hwnd);
    bool wasMaximized = (win->nonFullScreenWindowStyle & WS_MAXIMIZE) != 0;
    if (win->InPresentation() && win->windowStateBeforePresentation == WIN_STATE_MAXIMIZED) {
        wasMaximized = true;
    }

    // Keep the non-fullscreen restore geometry valid for the new orientation.
    if (wasMaximized) {
        // ExitFullScreen re-maximizes; store the current work area as a
        // fallback if something still uses nonFullScreenFrameRect.
        win->nonFullScreenFrameRect = GetWorkAreaRect(fsRect, nullptr);
    } else {
        Rect restore = win->nonFullScreenFrameRect;
        Size limited = HwndLimitSizeToScreen(hwnd, {restore.dx, restore.dy});
        restore.dx = limited.dx;
        restore.dy = limited.dy;
        win->nonFullScreenFrameRect = ShiftRectToWorkArea(restore, nullptr, true);
    }

    if (fsRect == cur) {
        return;
    }

    uint flags = SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_NOZORDER;
    SetWindowPos(hwnd, nullptr, fsRect.x, fsRect.y, fsRect.dx, fsRect.dy, flags);
    RelayoutFrame(win);
}

void ExitFullScreen(MainWindow* win) {
    if (!win->IsFullScreenOrPresentation()) {
        return;
    }

    if (gSettings->preventSleepInFullscreen) {
        SetThreadExecutionState(ES_CONTINUOUS);
    }

    bool wasPresentation = win->InPresentation();
    if (wasPresentation) {
        win->windowMode = WindowMode::Normal;
        if (win->IsDocLoaded()) {
            win->ctrl->SetInPresentation(false);
        }
        // re-enable the auto-hidden cursor
        KillTimer(win->hwndCanvas, kHideCursorTimerID);
        SetCursorCached(IDC_ARROW);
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

    BeginFrameRedrawSuppression(win);
    bool tocVisible = win->CurrentTab() && win->CurrentTab()->showToc;
    SetTocVisibility(win, tocVisible);

    if (win->tabsVisible) {
        win->tabsCtrl->SetIsVisible(true);
    }
    win->isToolbarVisible = ShouldShowToolbar(win);
    win->isToolbarOverlay = ShouldOverlayToolbar(win);
    win->toolbarOverlayShown = false;
    if (win->isToolbarVisible) {
        ShowWindow(win->hwndToolbar, SW_SHOW);
    } else if (!win->isToolbarOverlay) {
        ShowWindow(win->hwndToolbar, SW_HIDE);
    }
    // destroy any fullscreen menu rebar before restoring normal menu
    DestroyMenuBarRebar(win);
    if (IsMenubarVisible()) {
        if (win->tabsInTitlebar) {
            CreateMenuBarRebar(win);
        } else {
            SetMenu(win->hwndFrame, win->menu);
        }
    }

    // restore DWM rounded corners and border
    SetWindowRoundedCorners(win->hwndFrame, true);
    UpdateWindowFrameBorderColor(win);

    // If we were maximized before fullscreen, re-maximize against the current
    // work area instead of restoring a stale pre-rotation maximized rect
    // (issue #1106). Same for presentation mode entered from maximized.
    bool wasMaximized = (win->nonFullScreenWindowStyle & WS_MAXIMIZE) != 0;
    if (wasPresentation && win->windowStateBeforePresentation == WIN_STATE_MAXIMIZED) {
        wasMaximized = true;
    }

    Rect cr = HwndClientRect(win->hwndFrame);
    long style = win->nonFullScreenWindowStyle;
    if (wasMaximized) {
        // Clear WS_MAXIMIZE so ShowWindow(SW_MAXIMIZE) applies cleanly.
        style &= ~WS_MAXIMIZE;
    }
    SetWindowLong(win->hwndFrame, GWL_STYLE, style);
    uint flags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOSIZE | SWP_NOMOVE;
    SetWindowPos(win->hwndFrame, nullptr, 0, 0, 0, 0, flags);

    if (wasMaximized) {
        ShowWindow(win->hwndFrame, SW_MAXIMIZE);
    } else {
        // Clamp restore geometry to the current work area (display may have
        // rotated or a monitor may have gone away while we were fullscreen).
        Rect restore = win->nonFullScreenFrameRect;
        Size limited = HwndLimitSizeToScreen(win->hwndFrame, {restore.dx, restore.dy});
        restore.dx = limited.dx;
        restore.dy = limited.dy;
        restore = ShiftRectToWorkArea(restore, nullptr, true);
        HwndMoveWindow(win->hwndFrame, &restore);
    }
    // We have to relayout here, because it isn't done in the SetWindowPos nor MoveWindow,
    // if the client rectangle hasn't changed.
    if (HwndClientRect(win->hwndFrame) == cr) {
        RelayoutFrame(win);
    }
    // show menu bar rebar after layout positions it correctly
    ShowMenuBarRebar(win);
    EndFrameRedrawSuppression(win);
}

void AdvanceFocus(MainWindow* win) {
    // Tab order: Frame -> Chapter -> Page -> Find -> ToC -> Favorites -> Frame -> ...

    bool hasToolbar = !win->IsFullScreenOrPresentation() && gSettings->showToolbar && win->IsDocLoaded();
    int direction = IsShiftPressed() ? -1 : 1;

    constexpr int kMaxWindows = 7;
    HWND tabOrder[kMaxWindows] = {win->hwndFrame};
    int nWindows = 1;
    if (hasToolbar && ShowChapterUi(win->ctrl) && win->chapterEdit) {
        tabOrder[nWindows++] = win->chapterEdit->hwnd;
    }
    if (hasToolbar && win->pageEdit) {
        tabOrder[nWindows++] = win->pageEdit->hwnd;
    }
    // note: the find edit is no longer in the toolbar tab order; it lives in the
    // floating findBar and is reached via Ctrl+F / the search toolbar icon
    // the sidebar panels, top to bottom
    if (win->uiState.sidebarTopVisible) {
        tabOrder[nWindows++] = SidebarPanelFocusHwnd(win->sidebarTop);
    }
    if (win->uiState.sidebarMiddleVisible) {
        tabOrder[nWindows++] = SidebarPanelFocusHwnd(win->sidebarMiddle);
    }
    if (win->uiState.sidebarBottomVisible) {
        tabOrder[nWindows++] = SidebarPanelFocusHwnd(win->sidebarBottom);
    }
    ReportIf(nWindows > kMaxWindows);

    // find the currently focused element
    HWND focused = GetFocus();
    int i = 0;
    while (i < nWindows) {
        if (tabOrder[i] == focused) {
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
    HwndSetFocus(tabOrder[i]);
}

// allow to distinguish a '/' caused by VK_DIVIDE (rotates a document)
// from one typed on the main keyboard (focuses the find textbox)
static bool gIsDivideKeyDown = false;

static bool ChmForwardKey(WPARAM key) {
    if ((VK_LEFT == key) || (VK_RIGHT == key)) {
        return true;
    }
    if ((VK_UP == key) || (VK_DOWN == key)) {
        return true;
    }
    if ((VK_HOME == key) || (VK_END == key)) {
        return true;
    }
    if ((VK_PRIOR == key) || (VK_NEXT == key)) {
        return true;
    }
    if ((VK_MULTIPLY == key) || (VK_DIVIDE == key)) {
        return true;
    }
    return false;
}

static Annotation* GetAnnotionUnderCursor(WindowTab* tab, Annotation* annot, LPARAM lp = 0) {
    DisplayModel* dm = tab->AsFixed();
    if (!dm) return nullptr;
    Point pt = HwndGetCursorPos(tab->win->hwndCanvas);
    if (lp != 0) {
        // sent from the context menu: the right-click position is encoded in lp
        // (the live cursor is now over the menu, not the annotation)
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
    }
    if (pt.IsEmpty()) return nullptr;
    int pageNoUnderCursor = dm->GetPageNoByPoint(pt);
    if (pageNoUnderCursor <= 0) {
        return nullptr;
    }
    annot = dm->GetAnnotationAtPos(pt, annot);
    return annot;
}

// The annotation a command acts on before the selected one: the right-clicked
// one (context menu), the one under the caret in keyboard selection mode
// (#6579), else the one under the mouse.
static Annotation* PointerAnnotation(WindowTab* tab, LPARAM lp) {
    Annotation* annot = lp == 0 ? AnnotationAtCaret(tab->win) : nullptr;
    return annot ? annot : GetAnnotionUnderCursor(tab, nullptr, lp);
}

// Shift+arrows extend an existing text selection instead of scrolling (#5814).
static bool TryExtendTextSelectionFromKey(MainWindow* win, WPARAM key) {
    if (!win || !IsShiftPressed() || IsCtrlPressed() || IsAltPressed()) {
        return false;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSelection || dm->textSelection->result.len <= 0) {
        return false;
    }
    TextSelectUnit unit;
    int delta = 0;
    if (!TextSelectExtendFromVk((int)key, unit, delta)) {
        return false;
    }
    if (!dm->textSelection->ExtendBy(unit, delta)) {
        return true; // handled, nothing more to move
    }
    UpdateTextSelection(win, false);
    ScheduleRepaint(win, 0);
    return true;
}

static bool FrameOnKeydown(MainWindow* win, WPARAM key, LPARAM lp) {
    // TODO: how does this interact with new accelerators?
    if (win->InBlankPresentation()) {
        // black/white screen is disabled on any unmodified key press in FrameOnChar
        return true;
    }

    if (AnnotationPlacementOnKeyDown(win, key)) {
        return true;
    }

    if (win->isQuickLook && !IsCtrlPressed() && !IsShiftPressed() && !IsAltPressed()) {
        if (key == VK_LEFT || key == VK_PRIOR) {
            if (!win->IsCurrentTabAbout()) {
                OpenNextPrevFileInFolder(win, false);
            }
            return true;
        }
        if (key == VK_RIGHT || key == VK_NEXT) {
            if (!win->IsCurrentTabAbout()) {
                OpenNextPrevFileInFolder(win, true);
            }
            return true;
        }
    }

    if (VK_ESCAPE == key) {
        // a hovered comment's card doesn't take the focus, so its Esc is here
        if (IsAnnotationTextPopupFromHover(win)) {
            Annotation* annot = AnnotationTextPopupAnnot(win);
            HideAnnotationTextPopup(win);
            CommentHoverDismissed(win, annot);
            return true;
        }
        CancelDrag(win);
        // and leave a selected annotation's edit mode (issue #5933)
        WindowTab* tabEsc = win->CurrentTab();
        if (tabEsc && tabEsc->selectedAnnotation) {
            SetSelectedAnnotation(tabEsc, nullptr);
        }
        return true;
    }

    bool isCtrl = IsCtrlPressed();
    bool isShift = IsShiftPressed();
    if (!win->IsDocLoaded()) {
        return false;
    }

    DisplayModel* dm = win->AsFixed();

    // some of the chm key bindings are different than the rest and we
    // need to make sure we don't break them
    bool isChm = IsBrowserDocController(win->ctrl);
    // TODO: not sure how this interacts with accelerators
    if (isChm) {
        if (ChmForwardKey(key)) {
            win->AsBrowser()->PassUIMsg(WM_KEYDOWN, key, lp);
            return true;
        }
    }
    // lf("key=%d,%c,shift=%d\n", key, (char)key, (int)WasKeyDown(VK_SHIFT));

    // while the keyboard selection caret is up, movement keys move it instead
    // of scrolling the view
    if (SelectTextWithKeyboardOnKeyDown(win, (int)key)) {
        return true;
    }

    if (TryExtendTextSelectionFromKey(win, key)) {
        return true;
    }

    if (VK_MULTIPLY == key && dm) {
        // logf("VK_MULTIPLY\n");
        dm->RotateBy(90);
    } else if (VK_DIVIDE == key && dm) {
        // logf("VK_DIVIDE\n");
        dm->RotateBy(-90);
        gIsDivideKeyDown = true;
    } else if (VK_DELETE == key && !isCtrl && !isShift) {
        WindowTab* tab = win->CurrentTab();
        if (tab && tab->selectedAnnotation) {
            DeleteAnnotationAndUpdateUI(tab, tab->selectedAnnotation);
        }
    } else {
        return false;
    }

    return true;
}

static WCHAR SingleCharLowerW(WCHAR c) {
    WCHAR buf[2] = {c, 0};
    CharLowerBuffW(buf, 1);
    return buf[0];
}

static void OnFrameKeyEsc(MainWindow* win) {
    if (win->isQuickLook) {
        CloseWindow(win, true, false);
        return;
    }
    if (win->toolbarVirt && win->toolbarVirt->hoverHost) {
        HideToolbarHoverDropdown(win);
        return;
    }
    if (StopKeyboardLinkFollowing(win)) {
        return;
    }
    if (StopSelectTextWithKeyboard(win)) {
        return;
    }
    if (CancelAnnotationPlacement(win)) {
        return;
    }
    if (CancelPlacingSignature(win)) {
        return;
    }
    // Find bar/window are owned popups, so Esc on the frame never reaches
    // FindBarWnd::OnKeyDown (e.g. after closing the F1 help window, which
    // activates the frame instead of the find field).
    if (IsFindUIVisible(win)) {
        HideFindBar(win);
        return;
    }
    if (ReadingAutoScrollIsOn(win)) {
        ReadingAutoScrollStop(win);
        return;
    }
    if (ReadingBarIsOn(win)) {
        ReadingBarHide(win);
        return;
    }
    if (win->measurementToolbar) {
        // the first Esc drops the measurement being clicked, the next closes the tool
        if (!MeasurementCancel(win)) {
            CloseMeasurement(win);
        }
        return;
    }
    if (AbortFinding(win, true)) {
        return;
    }
    if (RemoveNotificationsForGroup(win, kNotifPersistentWarning)) {
        return;
    }
    if (RemoveNotificationsForGroup(win, kNotifPageInfo)) {
        win->pageInfoWanted = false;
        return;
    }
    if (RemoveNotificationsForGroup(win, kNotifCursorPos)) {
        return;
    }
    if (RemoveNotificationsForGroup(win, kNotifZoomOrView)) {
        return;
    }
    if (win->showSelection) {
        // clear the user's text/rect selection (ClearSearchResult only clears
        // find-match highlights since issue #5737, so it can't do this anymore)
        DeleteOldSelectionInfo(win, true);
        ClearSearchResult(win); // repaints; also drops any find-match highlights
        ToolbarUpdateStateForWindow(win, false);
        return;
    }
    // leave presentation / fullscreen before EscToExit quits (issue #6250)
    if (win->IsFullScreenOrPresentation()) {
        ToggleFullScreen(win, win->InPresentation());
        return;
    }
    // Esc is the cancel key while the Edit PDF toolbar is up ("Place text
    // annotation. Esc to cancel"), so it must not also quit: the press after a
    // cancelled placement was closing the document (issue #6118).
    if (!win->pdfAnnotationsToolbarEnabled && gSettings->escToExit && CanCloseWindow(win)) {
        CloseWindow(win, true, false);
        return;
    }
    if (gPluginMode) {
        // We're a child window of a host (Total Commander's Lister, a browser
        // plugin, ...). Closing our own window would leave the host with an
        // empty pane, and escToExit is forced off in plugin mode, so nothing
        // happened at all. Hand the key to the host instead -- Lister's
        // convention is that Esc closes the viewer, like its other plugins.
        HWND hwndParent = GetParent(win->hwndFrame);
        if (hwndParent) {
            PostMessageW(hwndParent, WM_KEYDOWN, VK_ESCAPE, 0);
        }
        return;
    }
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
        args.shrinkLimit = 0.7f;
        args.timeoutMs = 0;
        notif = ShowNotification(args);
        cursorPosUnit = MeasurementUnit::pt;
    } else {
        if (cursorPosUnit == MeasurementUnit::pt) {
            cursorPosUnit = MeasurementUnit::mm;
        } else if (cursorPosUnit == MeasurementUnit::mm) {
            cursorPosUnit = MeasurementUnit::in;
        } else if (cursorPosUnit == MeasurementUnit::in) {
            cursorPosUnit = MeasurementUnit::pt;
            RemoveNotificationsForGroup(win, kNotifCursorPos);
            return;
        } else {
            ReportIf(true);
        }
    }
    Point pt = HwndGetCursorPos(win->hwndCanvas);
    UpdateCursorPositionHelper(win, pt, notif);
}

static void FrameOnChar(MainWindow* win, WPARAM key, LPARAM info = 0) {
    if (win->InBlankPresentation()) {
        win->ChangePresentationMode(WindowMode::Presentation);
        return;
    }

    bool isCtrl = IsCtrlPressed();
    bool isAlt = IsAltPressed();

    if (key >= 0x100 && info && !isCtrl && !isAlt) {
        // determine the intended keypress by scan code for non-Latin keyboard layouts
        uint vk = MapVirtualKeyW((info >> 16) & 0xFF, MAPVK_VSC_TO_VK);
        if ('A' <= vk && vk <= 'Z') {
            key = vk;
        }
    }

    switch (key) {
        case VK_ESCAPE:
            OnFrameKeyEsc(win);
            return;
        case ' ':
            if (win->isQuickLook) {
                CloseWindow(win, true, false);
                return;
            }
            break;
        case VK_TAB:
            AdvanceFocus(win);
            break;
    }

    if (!win->IsDocLoaded()) {
        return;
    }

    // while keyboard link following is on, type a link's letter hint
    if (!isCtrl && !isAlt && KeyboardLinkFollowingOnChar(win, (int)key)) {
        return;
    }

    // while the selection caret is up, 'v' toggles visual mode and 'y' copies
    if (!isCtrl && !isAlt && SelectTextWithKeyboardOnChar(win, (int)key)) {
        return;
    }

    if (IsCharUpperW((WCHAR)key)) {
        key = (WPARAM)SingleCharLowerW((WCHAR)key);
    }

    switch (key) {
        // '+' unshifted, or the two Swiss-layout alternatives.
        // '=' opens the settings palette instead.
        case '+':
        case 0xE0:
        case 0xE4: {
            HwndSendCommand(win->hwndFrame, CmdZoomIn);
        } break;
        case '-': {
            HwndSendCommand(win->hwndFrame, CmdZoomOut);
        } break;
        case '/':
            if (!gIsDivideKeyDown) {
                FindFirst(win);
            }
            gIsDivideKeyDown = false;
            break;
        case 'b':
            OnFrameKeyB(win, IsShiftPressed());
            break;
    }
}

static bool FrameOnSysChar(MainWindow* win, WPARAM key) {
    // use Alt+1 to Alt+8 for selecting the first 8 tabs and Alt+9 for the last tab
    if (SettingsUseTabs() && win->TabCount() > 0 && ('1' <= key && key <= '9')) {
        TabsSelect(win, key < '9' ? (int)(key - '1') : win->TabCount() - 1);
        return true;
    }
    // Alt + Space opens a sys menu
    if (key == ' ') {
        OpenSystemMenu(win);
        return true;
    }
    return false;
}

static void OnSidebarSplitterMove(VirtSplitter::MoveEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->w->GetHwnd());
    if (!win) {
        return;
    }

    Point pcur = HwndGetCursorPos(win->hwndFrame);
    Rect rFrame = HwndClientRect(win->hwndFrame);
    int sidebarDx = pcur.x; // without splitter
    if (SidebarOnRightLayout()) {
        sidebarDx = rFrame.dx - pcur.x;
    }

    // make sure to keep this in sync with the calculations in RelayoutFrame
    // note: without the min/max(..., curDx), the sidebar will be
    //       stuck at its width if it accidentally got too wide or too narrow
    int curDx = win->sidebarDx; // don't read the toc box rect, it can be stale
    int minDx = std::min(kSidebarMinDx, curDx);
    // match RelayoutFrame: allow wider than half window (long Favorites names)
    constexpr int kMinDocCanvasDx = 200;
    int maxDx = std::max(rFrame.dx - kMinDocCanvasDx, curDx);
    if (sidebarDx < minDx || sidebarDx > maxDx) {
        ev->resizeAllowed = false;
        return;
    }
    // SetCursor / a still mouse must not relayout (1px shimmer on both sides)
    if (ev->queryOnly || sidebarDx == win->sidebarDx) {
        return;
    }

    // coalesces a burst of splitter moves into one relayout
    ScheduleUiUpdate(win, kUiRelayout | kUiNoToolbars, sidebarDx);
}

static void OnPanelsSplitterMove(VirtSplitter::MoveEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->w->GetHwnd());
    if (!win) {
        return;
    }

    Point pcur = HwndGetCursorPos(win->hwndCanvas);
    int tocDy = pcur.y; // without splitter

    // make sure to keep this in sync with the calculations in RelayoutFrame.
    // the top panel is visible here (this splitter only exists when both
    // panels are showing), so its rect is current
    Rect rFrame = HwndClientRect(win->hwndFrame);
    Rect rToc = HwndClientRect(win->sidebarTop->hwnd);
    int minDy = std::min(kTocMinDy, rToc.dy);
    int maxDy = std::max(rFrame.dy - kTocMinDy, rToc.dy);
    if (tocDy < minDy || tocDy > maxDy) {
        ev->resizeAllowed = false;
        return;
    }
    if (ev->queryOnly || tocDy == gSettings->tocDy) {
        return;
    }
    gSettings->tocDy = tocDy;
    // the sidebar width is unchanged (win->sidebarDx); kUiNoToolbars makes
    // the relayout run unconditionally
    ScheduleUiUpdate(win, kUiRelayout | kUiNoToolbars | kUiPanelsDrag);
}

// the splitter between the middle and bottom panels sets the middle one's height
static void OnMiddleSplitterMove(VirtSplitter::MoveEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->w->GetHwnd());
    if (!win) {
        return;
    }

    // both panels are visible while this splitter is, so their rects are current
    Rect rTop = HwndClientRect(win->sidebarTop->hwnd);
    Rect rMiddle = HwndClientRect(win->sidebarMiddle->hwnd);
    Rect rBottom = HwndClientRect(win->sidebarBottom->hwnd);
    Point pcur = HwndGetCursorPos(win->hwndCanvas);
    int middleDy = pcur.y - rTop.dy - kSplitterDy;

    int minDy = std::min(kTocMinDy, rMiddle.dy);
    int maxDy = std::max(rMiddle.dy + rBottom.dy - kTocMinDy, rMiddle.dy);
    if (middleDy < minDy || middleDy > maxDy) {
        ev->resizeAllowed = false;
        return;
    }
    if (ev->queryOnly || middleDy == gSettings->sidebarMiddleDy) {
        return;
    }
    gSettings->sidebarMiddleDy = middleDy;
    ScheduleUiUpdate(win, kUiRelayout | kUiNoToolbars | kUiPanelsDrag);
}

// the width the sidebar window has now
int SidebarNativeDx(MainWindow* win) {
    return win->sidebarTop ? HwndClientRect(win->sidebarTop->hwnd).dx : 0;
}

// SidebarWindowSize = grow opts in; by default the window keeps its size (#6205)
static bool FrameCanResizeForSidebar(MainWindow* win) {
    if (!win || !win->hwndFrame || gPluginMode) {
        return false;
    }
    // a floating sidebar takes no space
    if (gSettings->sidebarAutoHide) {
        return false;
    }
    if (!str::EqI(gSettings->sidebarWindowSize, StrL("grow"))) {
        return false;
    }
    if (win->IsFullScreenOrPresentation()) {
        return false;
    }
    if (IsZoomed(win->hwndFrame)) {
        return false;
    }
    if (!HwndIsVisible(win->hwndFrame)) {
        return false;
    }
    return true;
}

static void MoveFrameForSidebar(HWND hwnd, Rect wr) {
    // MoveWindow copies old client bits; a left shift then shows the page on
    // the new right strip until the next full DWM repaint
    SetWindowPos(hwnd, nullptr, wr.x, wr.y, wr.dx, wr.dy, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
    RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

// Grow the frame by sidebar minus unused canvas margin (Fit Width has
// none). Skip if already grown (tab switch). Hide undoes the grow.
static void AdjustFrameForSidebar(MainWindow* win, bool show) {
    if (!FrameCanResizeForSidebar(win)) {
        if (!show) {
            win->sidebarGrewFrameDx = 0;
        }
        return;
    }

    HWND hwnd = win->hwndFrame;
    Rect wr = HwndWindowRect(hwnd);
    Rect work = GetWorkAreaRect(wr, hwnd);
    bool onRight = SidebarOnRightLayout();

    if (show) {
        if (win->sidebarGrewFrameDx > 0) {
            return;
        }
        int extra = SidebarExtraDx(win);
        if (extra <= 0) {
            win->sidebarGrewFrameDx = 0;
            return;
        }
        int unused = 0;
        if (DisplayModel* dm = win->AsFixed()) {
            unused = dm->UnusedCanvasDx();
        }
        int spare = work.dx - wr.dx;
        int grow = ClampI(extra - unused, 0, spare);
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
        MoveFrameForSidebar(hwnd, wr);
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
    MoveFrameForSidebar(hwnd, wr);
}

// Records the desired sidebar visibility in UIState and schedules the
// deferred update, which shows/hides the sidebar windows and relayouts
// (see FrameUpdateUi).
// topVisible: the top panel, per document (WindowTab::showToc); bottomVisible:
// the bottom panel, app-wide (ShowFavorites). A panel whose view the document
// can't show (bookmarks of a PDF without any) stays hidden but remembered
void SetSidebarVisibility(MainWindow* win, bool topVisible, bool bottomVisible, SidebarResizeFrame resizeFrame) {
    if (gPluginMode || !CanAccessDisk()) {
        bottomVisible = false;
    }
    WindowTab* tab = win->CurrentTab();
    ResolveSidebarViews(win);
    SidebarPanel* top = win->sidebarTop;
    SidebarPanel* middle = win->sidebarMiddle;
    SidebarPanel* bottom = win->sidebarBottom;

    bool requestedTop = topVisible;
    bool requestedBottom = bottomVisible;
    EngineBase* engine = tab ? tab->GetEngine() : nullptr;
    bool headingPending = EngineMupdfHeadingTocPending(engine);
    bool topAvailable = IsSidebarViewAvailable(win, top->view);
    topVisible = topVisible && topAvailable;
    bottomVisible = bottomVisible && IsSidebarViewAvailable(win, bottom->view);
    // the middle panel shows only with the other two
    bool middleVisible =
        gSettings->showSidebarMiddle && topVisible && bottomVisible && IsSidebarViewAvailable(win, middle->view);

    if (win->InBlankPresentation()) {
        topVisible = false;
        middleVisible = false;
        bottomVisible = false;
    }

    // the bookmarks tree is loaded when a panel shows it
    bool bookmarks = (topVisible && top->view == SidebarView::Bookmarks) ||
                     (middleVisible && middle->view == SidebarView::Bookmarks) ||
                     (bottomVisible && bottom->view == SidebarView::Bookmarks);
    if (bookmarks) {
        LoadTocTree(win);
        if (!win->tocLoaded) {
            topVisible = topVisible && top->view != SidebarView::Bookmarks;
            middleVisible = middleVisible && middle->view != SidebarView::Bookmarks;
            bottomVisible = bottomVisible && bottom->view != SidebarView::Bookmarks;
        }
    }
    middleVisible = middleVisible && topVisible && bottomVisible;
    bool favorites = (topVisible && top->view == SidebarView::Favorites) ||
                     (middleVisible && middle->view == SidebarView::Favorites) ||
                     (bottomVisible && bottom->view == SidebarView::Favorites);
    if (favorites) {
        PopulateFavTreeIfNeeded(win);
    }

    if (!tab) {
        ReportIf(topVisible);
    } else if (!win->InPresentation()) {
        // remember the request if the document can show the view, so it opens
        // once the bookmarks from headings arrive
        bool pending = top->view == SidebarView::Bookmarks && headingPending;
        tab->showToc = topAvailable || pending ? requestedTop : topVisible;
    } else if (win->windowMode == WindowMode::Presentation) {
        tab->showTocPresentation = topVisible;
    }

    // TODO: make this a per-window setting as well?
    gSettings->showFavorites = requestedBottom;

    if (win->sidebarHidden) {
        topVisible = middleVisible = bottomVisible = false;
    }

    // a panel going away takes the focus with it
    bool topFocused = SidebarPanelHasFocus(top);
    bool middleFocused = SidebarPanelHasFocus(middle);
    bool bottomFocused = SidebarPanelHasFocus(bottom);
    if ((!topVisible && topFocused) || (!middleVisible && middleFocused) || (!bottomVisible && bottomFocused)) {
        HwndSetFocus(win->hwndFrame);
    }

    bool wasSidebar = win->uiState.sidebarTopVisible || win->uiState.sidebarBottomVisible;
    win->uiState.sidebarTopVisible = topVisible;
    win->uiState.sidebarMiddleVisible = middleVisible;
    win->uiState.sidebarBottomVisible = bottomVisible;
    AttachSidebarViews(win);
    bool nowSidebar = topVisible || bottomVisible;
    if (resizeFrame == SidebarResizeFrame::Adjust && wasSidebar != nowSidebar) {
        AdjustFrameForSidebar(win, nowSidebar);
    }
    ScheduleUiUpdate(win, kUiRelayout | kUiNoToolbars | kUiSidebarDirty);
}

// Sets the top panel; the bottom panel (favorites) keeps its app-wide setting.
void SetTocVisibility(MainWindow* win, bool tocVisible, SidebarResizeFrame resizeFrame) {
    SetSidebarVisibility(win, tocVisible, gSettings->showFavorites, resizeFrame);
}

constexpr const char* kUserLangStr = "${userlang}";
constexpr const char* kSelectionStr = "${selection}";
constexpr const char* kSelectionPositionStr = "${selectionposition}";

// https://github.com/sumatrapdfreader/sumatrapdf/issues/4368
// for Google translate tl= arg seems to be ISO-639 lang code
// and we seem to use ISO-3166 country code
// this translates between them but is a heuristic that might be wrong
// https://en.wikipedia.org/wiki/List_of_ISO_3166_country_codes
// https://en.wikipedia.org/wiki/List_of_ISO_639_language_codes

static void LaunchBrowserWithSelection(WindowTab* tab, Str urlPattern) {
    if (!tab || !HasPermission(Perm::InternetAccess) || !HasPermission(Perm::CopySelection)) {
        return;
    }

#if 0 // TODO: get selection from Chm
    if (tab->AsChm()) {
        tab->AsChm()->CopySelection();
    } else if (tab->AsMarkdown()) {
        tab->AsMarkdown()->CopySelection();
        return;
    }
#endif

    bool isTextOnlySelectionOut; // if false, a rectangular selection
    TempStr selText = GetSelectedTextTemp(tab, StrL("\n"), isTextOnlySelectionOut);
    if (len(selText) == 0) {
        return;
    }
    // The budget is for the whole URL, so subtract the pattern around the
    // selection. (There used to be a second, 1024-*byte* cut applied to the raw
    // utf-8 before this, which both shortened the text far more than necessary
    // and could slice a multi-byte character in half.)
    int budget = kMaxUrlEncodedLen - len(urlPattern);
    bool didTruncate = false;
    TempStr encodedSelection = URLEncodeMayTruncateTemp(selText, budget, &didTruncate);
    if (didTruncate) {
        NotifyUrlSelectionTruncated(tab);
    }
    // ${userLang} and and ${selectin} are typed by user in settings file
    // to be shomewhat resilient against typos, we'll accept a different case
    Str lang = trans::GetCurrentLangCode();
    if (str::Eq(lang, StrL("kr"))) {
        lang = StrL("ko");
    }
    TempStr contryCode = GetISO639LangCodeFromLangTemp(lang);
    TempStr uri = str::ReplaceNoCaseTemp(urlPattern, Str(kUserLangStr), contryCode);
    uri = str::ReplaceNoCaseTemp(uri, Str(kSelectionPositionStr), FormatSelectionPositionTemp(tab));
    uri = str::ReplaceNoCaseTemp(uri, Str(kSelectionStr), encodedSelection);
    LaunchBrowser(uri);
}

// Ctrl+C / Ctrl+X / Ctrl+Z are app accelerators, so they fire even while a text
// box has the focus. Hand the message to the edit control instead of taking it.
// The focused window if it is a text box: the page-number box, the annotation
// filter, the property row's Contents box, the in-place free text editor, a
// form field. Their own editing keys win over the document's.
static HWND FocusedEditControl(bool* isComboOut = nullptr) {
    HWND focus = GetFocus();
    if (!focus) {
        return nullptr;
    }
    WCHAR cls[64];
    int n = GetClassNameW(focus, cls, dimof(cls));
    if (n <= 0) {
        return nullptr;
    }
    bool isCombo = wstr::EqI(cls, WC_COMBOBOX);
    if (!wstr::EqI(cls, WC_EDITW) && !isCombo && !wstr::EqI(cls, L"ComboLBox")) {
        return nullptr;
    }
    if (isComboOut) {
        *isComboOut = isCombo;
    }
    return focus;
}

static bool ForwardEditMsgToFocusedEditControl(UINT msg) {
    HWND focus = FocusedEditControl();
    if (!focus) {
        return false;
    }
    SendMessageW(focus, msg, 0, 0);
    return true;
}

// Ctrl+A in a text box selects that box's text, not the page's. There is no
// WM_SELECTALL, so this can't go through ForwardEditMsgToFocusedEditControl().
static bool SelectAllInFocusedEditControl() {
    bool isCombo = false;
    HWND focus = FocusedEditControl(&isCombo);
    if (!focus) {
        return false;
    }
    if (isCombo) {
        SendMessageW(focus, CB_SETEDITSEL, 0, MAKELPARAM(0, -1));
    } else {
        SendMessageW(focus, EM_SETSEL, 0, (LPARAM)-1);
    }
    return true;
}

// Value of GetClipboardSequenceNumber() right after the last CopyAnnotation().
// If it still matches, our annotation is the most recent copy and Ctrl+V should
// paste it; if something else copied since, that wins instead.
static DWORD gAnnotClipboardSeqNo = 0;

// Snapshot the annotation and put its contents on the OS clipboard. `cut` also
// marks it as the one to delete once the copy is pasted.
static bool CopyAnnotationToClipboard(Annotation* annot, bool cut) {
    bool ok = cut ? CutAnnotation(annot) : CopyAnnotation(annot);
    if (!ok) {
        return false;
    }
    Str contents = Contents(annot);
    if (!str::IsEmptyOrWhiteSpace(contents)) {
        CopyTextToClipboard(contents);
    }
    gAnnotClipboardSeqNo = GetClipboardSequenceNumber();
    return true;
}

// true if our copied annotation is newer than whatever is on the OS clipboard
static bool CopiedAnnotationIsFresh() {
    if (!HasCopiedAnnotation()) {
        return false;
    }
    return GetClipboardSequenceNumber() == gAnnotClipboardSeqNo;
}

// Copy or cut the annotation the command targets: the one that was
// right-clicked when it came from the context menu (right-click doesn't
// select), otherwise the selected one.
static bool CopyOrCutAnnotationInTab(WindowTab* tab, LPARAM lp, bool cut) {
    if (!tab || !HasPermission(Perm::CopySelection)) {
        return false;
    }
    Annotation* annot = PointerAnnotation(tab, lp);
    bool ok = CopyAnnotationToClipboard(annot, cut);
    if (!ok) {
        ok = CopyAnnotationToClipboard(tab->selectedAnnotation, cut);
    }
    if (ok && cut && tab->win) {
        // a cut annotation stays on the page until the paste removes it, so
        // without this Ctrl+X looks like it did nothing
        ShowTemporaryNotification(tab->win, Tr("Annotation cut. Paste to move it."), 3000);
    }
    return ok;
}

// TODO: rather arbitrary divide of responsibility between this and CopySelectionToClipboard()
static void CopySelectionInTabToClipboard(WindowTab* tab) {
    // Don't break the shortcut for text boxes
    if (!tab || !tab->win) {
        return;
    }
    if (ForwardEditMsgToFocusedEditControl(WM_COPY)) {
        return;
    }
    if (!HasPermission(Perm::CopySelection)) {
        return;
    }
    if (tab->AsBrowser()) {
        tab->AsBrowser()->CopySelection();
        return;
    }
    if (tab->selectionOnPage) {
        // an explicit text selection wins over the (sticky) annotation selection
        CopySelectionToClipboard(tab->win);
        return;
    }
    if (tab->win->pdfAnnotationsToolbarEnabled && CopyAnnotationToClipboard(tab->selectedAnnotation, false)) {
        return;
    }
    if (tab->AsFixed()) {
        ShowTemporaryNotification(tab->win, Tr("Select content with Ctrl+left mouse button"), 2000);
    }
}

// this is a directory for not important data, like downloaded symbols
// this directory is the same for installed / portable etc. versions
TempStr GetSumatraDataDirTemp() {
    TempStr dir = GetSpecialFolderTemp(CSIDL_LOCAL_APPDATA, false);
    if (len(dir) == 0) {
        return {};
    }
    return path::JoinTemp(dir, StrL("SumatraPDF-data"));
}

// a portable copy keeps the converter and what it produces next to the exe
TempStr GetConverterDataDirTemp() {
    return IsRunningInPortableMode() ? GetAppDataDirTemp() : GetSumatraDataDirTemp();
}

TempStr GetSumatraBuildSpecificDirTemp() {
    TempStr dataDir = GetSumatraDataDirTemp();
    if (len(dataDir) == 0) {
        return {};
    }
    char id[7] = "000000";
    Str buildId = BuildIdOfAppExe();
    if (buildId) {
        str::BufSet(Str(id, dimof(id)), buildId);
    }
    return path::JoinTemp(dataDir, Str(id));
}

static TempStr GetLogFilePathTemp() {
    TempStr buildDir = GetSumatraBuildSpecificDirTemp();
    if (len(buildDir) == 0) {
        return {};
    }
    // TODO: maybe use unique name
    return path::JoinTemp(buildDir, StrL("sumatra-log.txt"));
}

static TempStr GetCrashInfoDirTemp() {
    TempStr buildDir = GetSumatraBuildSpecificDirTemp();
    if (len(buildDir) == 0) {
        return {};
    }
    return path::JoinTemp(buildDir, StrL("crashinfo"));
}

// newest .dmp in dir, empty if none
static TempStr NewestMiniDumpTemp(Str dir) {
    if (!dir::Exists(dir)) {
        return {};
    }
    TempStr newest;
    FILETIME newestTime{};
    DirIter di{dir};
    for (DirIterEntry* de : di) {
        if (!str::EqI(path::GetExtTemp(de->name), StrL(".dmp"))) {
            continue;
        }
        if (newest && CompareFileTime(&de->modificationTime, &newestTime) <= 0) {
            continue;
        }
        newest = str::DupTemp(de->filePath);
        newestTime = de->modificationTime;
    }
    return newest;
}

// Each build has its own crashinfo folder in the data dir: show every one
// that has minidumps, with its newest selected.
static void ShowCrashMiniDumps(MainWindow* win) {
    TempStr dataDir = GetSumatraDataDirTemp();
    int nShown = 0;
    DirIter builds{dataDir};
    builds.includeFiles = false;
    builds.includeDirs = true;
    for (DirIterEntry* de : builds) {
        TempStr dmp = NewestMiniDumpTemp(path::JoinTemp(de->filePath, StrL("crashinfo")));
        if (len(dmp) == 0) {
            continue;
        }
        OpenPathInDefaultFileManager(dmp);
        nShown++;
    }
    if (nShown == 0 && win) {
        ShowTemporaryNotification(win, fmt("No crash minidumps in %s", dataDir), kNotif5SecsTimeOut);
    }
}

static void ShowLogFileSmart() {
    TempStr path = gLogFilePath;
    if (len(path) == 0) {
        path = GetLogFilePathTemp();
    }
    WriteCurrentLogToFile(path);
    LaunchFileIfExists(path);
}

static bool IsChmTab(WindowTab* tab) {
    if (!tab || !tab->IsDocLoaded()) {
        return false;
    }
    if (tab->AsChm()) {
        return true;
    }
    DisplayModel* dm = tab->AsFixed();
    return dm && dm->GetEngineType() == kindEngineChm;
}

// collect file paths from all windows, closing all but the last
// returns the surviving window (with no documents)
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

    // close all windows except the last; use quitIfLast=false to keep it alive
    Vec<MainWindow*> toClose(gWindows);
    for (MainWindow* w : toClose) {
        if (!CanCloseWindow(w)) {
            continue;
        }
        CloseWindow(w, false, false);
    }

    // the last window survives as an empty/about window
    if (len(gWindows) > 0) {
        return gWindows[0];
    }
    return nullptr;
}

// defined below; used by UseTabs transitions
static void ApplyMenuBarVisibility(MainWindow* win);

enum class TitlebarTabs {
    Off,
    On
};

// Switches win between tabs-in-titlebar and classic chrome (menu, toolbar, tabs).
static void ApplyTitlebarChrome(MainWindow* win, TitlebarTabs mode) {
    bool on = mode == TitlebarTabs::On || !gSettings->showCaption;
    if (on) {
        // drop native menu before switching to tabs-in-titlebar (menu becomes rebar)
        SetMenu(win->hwndFrame, nullptr);
    } else {
        DestroyMenuBarRebar(win);
    }
    SetTabsInTitlebar(win, on);
    ApplyMenuBarVisibility(win);
    ShowOrHideToolbar(win);
    ScheduleUiUpdate(win, kUiForceRelayout | kUiToolbarDirty | kUiTabsDirty);
}

static void TransitionToNoTabs() {
    StrVec paths;

    // if no files are open, just relayout each window without tabs
    bool hasFiles = false;
    for (MainWindow* w : gWindows) {
        for (WindowTab* tab : w->Tabs()) {
            if (!tab->IsAboutTab() && tab->filePath) {
                hasFiles = true;
                break;
            }
        }
        if (hasFiles) {
            break;
        }
    }
    if (!hasFiles) {
        for (MainWindow* w : gWindows) {
            ApplyTitlebarChrome(w, TitlebarTabs::Off);
            w->RedrawAllIncludingNonClient();
        }
        return;
    }

    MainWindow* surviving = CollectPathsAndCloseWindows(paths);

    // re-open each file in its own window, reuse the surviving window for the first file
    for (int i = 0; i < len(paths); i++) {
        Str path = paths[i];
        MainWindow* win;
        if (i == 0 && surviving) {
            win = surviving;
            ApplyTitlebarChrome(win, TitlebarTabs::Off);
        } else {
            win = CreateAndShowMainWindow(nullptr);
            if (!win) {
                continue;
            }
        }
        LoadArgs args(path, win);
        args.showWin = true;
        args.forceReuse = true;
        LoadDocument(&args);
        win->RedrawAllIncludingNonClient();
    }
}

static void TransitionToTabs() {
    StrVec paths;

    // if no files are open, just relayout each window with tabs
    bool hasFiles = false;
    for (MainWindow* w : gWindows) {
        for (WindowTab* tab : w->Tabs()) {
            if (!tab->IsAboutTab() && tab->filePath) {
                hasFiles = true;
                break;
            }
        }
        if (hasFiles) {
            break;
        }
    }
    if (!hasFiles) {
        for (MainWindow* w : gWindows) {
            ApplyTitlebarChrome(w, TitlebarTabs::On);
            w->RedrawAllIncludingNonClient();
        }
        return;
    }

    MainWindow* surviving = CollectPathsAndCloseWindows(paths);

    // open all files as tabs in the surviving window
    MainWindow* win = surviving;
    if (!win) {
        win = CreateAndShowMainWindow(nullptr);
        if (!win) {
            return;
        }
    }
    SetMenu(win->hwndFrame, nullptr);
    SetTabsInTitlebar(win, true);
    ApplyMenuBarVisibility(win);
    for (int i = 0; i < len(paths); i++) {
        Str path = paths[i];
        LoadArgs args(path, win);
        args.showWin = true;
        args.forceReuse = (i == 0);
        LoadDocument(&args);
    }
    ScheduleUiUpdate(win, kUiForceRelayout | kUiToolbarDirty | kUiTabsDirty);
    win->RedrawAllIncludingNonClient();
}

// set a window's menu bar visibility to match the current showMenubar pref
// (unlike ToggleMenuBar, which flips the pref). No-op in fullscreen /
// presentation, where the menu bar is governed by that mode.
static void ApplyMenuBarVisibility(MainWindow* win) {
    if (!win->menu || win->IsFullScreenOrPresentation()) {
        return;
    }
    bool visible = IsMenubarVisible();
    if (win->tabsInTitlebar) {
        bool showing = IsShowingMenuBarRebar(win);
        if (visible && !showing) {
            CreateMenuBarRebar(win);
        } else if (!visible && showing) {
            DestroyMenuBarRebar(win);
        }
        ScheduleUiUpdate(win);
        ShowMenuBarRebar(win);
    } else {
        SetMenu(win->hwndFrame, visible ? win->menu : nullptr);
    }
}

// apply settings changes that need explicit handling beyond a settings reload,
// then re-layout all windows. `before` is a snapshot taken before the change.
void ApplyChangedSettingsAndRelayout(const SettingsApplyState& before) {
    Settings* p = gSettings;

    if (before.disableAntiAlias != p->disableAntiAlias) {
        for (MainWindow* w : gWindows) {
            DisplayModel* dm = w->AsFixed();
            if (dm) {
                dm->GetEngine()->disableAntiAlias = p->disableAntiAlias;
            }
        }
        RerenderFixedPage();
    }

    if (before.chmUseFixedPageUI != p->chmUI.useFixedPageUI) {
        for (MainWindow* w : gWindows) {
            if (IsChmTab(w->CurrentTab())) {
                ReloadDocument(w, false);
            }
        }
    }
    ReloadWebDocLayouts(before.markdownLayout, before.htmlLayout);

    bool menubarChanged =
        (before.showMenubar != p->showMenubar) || (before.showMenubarWithTabs != p->showMenubarWithTabs);
    if (menubarChanged) {
        for (MainWindow* w : gWindows) {
            ApplyMenuBarVisibility(w);
        }
    }

    if (before.explorerQuickLook != p->explorerQuickLook) {
        ExplorerQuickLookApplyFromSettings();
    }

    // re-layout so toolbar / menu / findbox changes take effect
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

    // UseTabs converts existing windows <-> tabs (closes and reopens windows);
    // post it so it runs after the settings dialog has been torn down
    if (before.useTabs != p->useTabs) {
        if (p->useTabs) {
            uitask::Post(MkFunc0Void(TransitionToTabs));
        } else {
            uitask::Post(MkFunc0Void(TransitionToNoTabs));
        }
    }
}

struct ListPrintersResult {
    HWND hwndParent = nullptr;
    Str text; // owned; freed in ListPrintersShowResult
};

static void ListPrintersShowResult(ListPrintersResult* d) {
    HWND parent = d->hwndParent;
    Str text = d->text;
    d->text = {};
    d->hwndParent = nullptr;
    delete d;

    RemoveNotificationsForGroup(parent, kNotifActionResponse);
    // ShowTextInWindow copies text into the edit control before returning.
    ShowTextInWindow(StrL("SumatraPDF - Printers"), text);
    str::Free(text);
}

static void ListPrintersThread(HWND* hwndPtr) {
    str::Builder out;
    GetPrintersInfo(out);
    auto* d = new ListPrintersResult;
    d->hwndParent = *hwndPtr;
    d->text = str::Dup(ToStr(out));
    delete hwndPtr;
    uitask::Post(MkFunc0<ListPrintersResult>(ListPrintersShowResult, d));
}

void CopyFilePath(WindowTab* tab) {
    if (!tab) {
        return;
    }
    Str path = tab->filePath;
    CopyTextToClipboard(path);
}

// Copy the current view as the cmd-line args that re-open it:
//   -page 33 -zoom "193%" -scroll 0,0 "C:\dir\file.pdf"
void CopyLocationToClipboard(WindowTab* tab) {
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

    Str path = tab->filePath;
    TempStr loc = fmt("-page %d -zoom \"%s\"%s \"%s\"", pageNo, ZoomArgTemp(ctrl), scrollArg, path);
    CopyTextToClipboard(loc);
}

static Kind kNotifClearHistory = "clearHistry";

struct ClearHistoryData {
    MainWindow* win = nullptr;
    int nFiles = 0;
};

static void ClearHistoryFinish(ClearHistoryData* d) {
    AutoDelete delData(d);
    MainWindow* win = d->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    RemoveNotificationsForGroup(win, kNotifClearHistory);
    HwndRepaintNow(win->hwndCanvas);
    TempStr msg2 = fmt(Tr("Cleared history of %d files, deleted thumbnails.").s, d->nFiles);
    ShowTemporaryNotification(win, msg2, kNotif5SecsTimeOut);
}

static void ClearHistoryAsync(ClearHistoryData* d) {
    EmptyThumbnailCacheDirectory();
    TempStr symDir = GetCrashInfoDirTemp();
    dir::Empty(symDir);
    auto fn = MkFunc0<ClearHistoryData>(ClearHistoryFinish, d);
    uitask::Post(fn, "TaksClearHistoryAsyncPart");
    DestroyTempArena();
}

static void ClearHistory(MainWindow* win) {
    if (!win) {
        // TODO: find current active MainWindow ?
        return;
    }

    // there is no separate storage: FileHistoryStates() *is* gSettings->fileStates.
    // LoadSettings() hands the vector to FileHistorySetStates() and the FileHistory*()
    // functions are just an API over it, so FileHistoryClear() deletes the FileStates
    // and empties that same vector -- gSettings->fileStates ends up empty too.
    // Don't free/replace the vector here: gSettings owns it and the history holds
    // the pointer. gSettings->sessionData is deliberately left alone -- it describes
    // the currently open windows, not history, and SaveSettings() rebuilds it anyway.
    Vec<FileState*>* states = FileHistoryStates();
    int nFiles = states ? len(*states) : 0;
    FileHistoryClear(false);

    ScheduleSaveSettings();

    NotificationCreateArgs args;
    args.groupId = kNotifClearHistory;
    args.win = win;
    args.timeoutMs = kNotif5SecsTimeOut;
    args.msg = Tr("Clearing history...");
    ShowNotification(args);
    auto* data = new ClearHistoryData;
    data->win = win;
    data->nFiles = nFiles;
    auto fn = MkFunc0<ClearHistoryData>(ClearHistoryAsync, data);
    RunAsync(fn, StrL("ClearHistoryAsync"));
}

// CmdDebugCorruptMemory, the only caller, is behind #if IS_DEBUG, so
// defining this in a release build leaves an unreferenced static: C4505, which
// /WX turns into an error
#if IS_DEBUG
#if 1
static void DebugCorruptMemory() {}
#else
// try to trigger a crash due to corrupting allocator
// this is a different kind of a crash than just referencing invalid memory
// as corrupted memory migh prevent crash handler from working
// this can be used to test that crash handler still works
// TODO: maybe corrupt some more
static void DebugCorruptMemory() {
    char* s = (char*)malloc(23);
    char* d = (char*)malloc(34);
    free(s);
    free(d);
    // this triggers ntdll.dll!RtlReportCriticalFailure()
    // cppcheck-suppress doubleFree
    // the double free is deliberate; silence /analyze C6001
    free(s);
}
#endif
#endif

// a VirtImage doesn't own the Pixmap it shows, so a notification that
// generates one needs a wnd that frees it when the tree goes away
struct OwnedPixmapCtrl : VirtImage {
    ~OwnedPixmapCtrl() override { FreePixmap(pixmap); }
};

// a gradient, so that there is something recognizable to look at
static Pixmap* MakeDebugGradientPixmap(int dx, int dy) {
    Pixmap* px = AllocPixmap(dx, dy);
    if (!px) {
        return nullptr;
    }
    px->premultiplied = true;
    for (int y = 0; y < dy; y++) {
        u8* row = px->data + ((size_t)y * (size_t)px->stride);
        for (int x = 0; x < dx; x++) {
            u8* p = row + (x * 4);
            p[0] = (u8)(255 * x / dx);       // B
            p[1] = (u8)(255 * y / dy);       // G
            p[2] = (u8)(255 - 255 * x / dx); // R
            p[3] = 255;                      // A
        }
    }
    return px;
}

// content for a notification, built as a VirtCtrl tree: a generated Pixmap shown
// by a VirtCtrl, with a caption below it
static ILayout* MakeDebugPixmapNotifContent(HWND hwnd) {
    PlatformFont* font = GetAppBiggerFont();
    auto* box = new VBox();
    box->alignCross = CrossAxisAlign::CrossCenter;

    auto* img = new OwnedPixmapCtrl();
    img->pixmap = MakeDebugGradientPixmap(DpiScale(120), DpiScale(40));
    img->fitToBounds = false;
    box->AddChild(img);

    box->AddChild(new Spacer(0, DpiScale(6)));
    box->AddChild(new VirtText(StrL("a VirtCtrl-drawn Pixmap"), font));
    return box;
}

constexpr const WCHAR* kManualVirtualHostW = L"https://sumatrapdf.manual/";

static SimpleBrowserWindow* gManualBrowserWindow = nullptr;
// frame that had focus when the manual opened; used to put find-bar focus
// back after the help window is destroyed (Windows activates the owner frame)
static HWND gManualBrowserParentHwnd = nullptr;

static void RestoreFindFocusAfterHelp() {
    HWND parent = gManualBrowserParentHwnd;
    gManualBrowserParentHwnd = nullptr;
    MainWindow* win = FindMainWindowByHwnd(parent);
    if (!win || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (IsFindUIVisible(win) && win->findEdit) {
        win->findEdit->SetFocus();
    }
}

static HWND ManualBrowserParentFrame() {
    if (MainWindow* win = FindMainWindowByHwnd(GetForegroundWindow())) {
        return win->hwndFrame;
    }
    if (len(gWindows) > 0) {
        return gWindows[0]->hwndFrame;
    }
    return nullptr;
}

// Shrink to the work area if needed (saved size from a bigger monitor, or a
// resolution change) and shift so the window is fully visible.
static Rect ClampHelpWindowRect(Rect r, HWND hwndForMonitor) {
    if (r.dx <= 0 || r.dy <= 0) {
        return r;
    }
    Rect work = GetWorkAreaRect(r, hwndForMonitor);
    if (work.IsEmpty()) {
        return r;
    }
    r.dx = std::min(r.dx, work.dx);
    r.dy = std::min(r.dy, work.dy);
    return ShiftRectToWorkArea(r, hwndForMonitor, true);
}

// First open: upper half of the parent, on the side with more leftover space.
// Wide enough for the manual's table-of-contents sidebar, which the page CSS
// shows only from a 950px viewport (docs/manual.shell.html).
static Rect DefaultHelpWindowRect(HWND parent) {
    int dpi = parent ? DpiGetForHwnd(parent) : DpiGet();
    Size size{DpiScaleByDpi(dpi, 1000), DpiScaleByDpi(dpi, 860)};

    Rect frame;
    if (parent) {
        frame = HwndWindowRect(parent);
    }
    Rect work = GetWorkAreaRect(frame.IsEmpty() ? Rect{} : frame, parent);
    if (work.IsEmpty()) {
        work = {0, 0, std::max(size.dx, 1920), std::max(size.dy, 1080)};
    }
    size.dx = std::min(size.dx, work.dx);
    size.dy = std::min(size.dy, work.dy);

    if (!parent || frame.IsEmpty()) {
        int x = work.x + ((work.dx - size.dx) / 2);
        int y = work.y + ((work.dy - size.dy) / 4);
        return ClampHelpWindowRect({x, y, size.dx, size.dy}, parent);
    }

    int rightSpace = work.Right() - frame.Right();
    int leftSpace = frame.x - work.x;
    int x = (rightSpace >= leftSpace) ? frame.Right() : frame.x - size.dx;
    int y = frame.y;
    return ClampHelpWindowRect({x, y, size.dx, size.dy}, parent);
}

static Rect ManualBrowserPlacementRect(HWND parent) {
    Rect saved = gSettings->helpWindowPos;
    if (!saved.IsEmpty()) {
        // nullptr: nearest monitor to the saved rect (a disconnected display
        // then maps to the nearest remaining one)
        return ClampHelpWindowRect(saved, nullptr);
    }
    return DefaultHelpWindowRect(parent);
}

static void SaveManualBrowserPos(HWND hwnd = nullptr) {
    if (!hwnd && gManualBrowserWindow) {
        hwnd = gManualBrowserWindow->hwnd;
    }
    if (!hwnd || !IsWindow(hwnd) || IsIconic(hwnd)) {
        return;
    }
    Rect r = HwndWindowRect(hwnd);
    if (r.IsEmpty()) {
        return;
    }
    gSettings->helpWindowPos = r;
}

static void SaveManualBrowserPosNow() {
    SaveManualBrowserPos();
}

// WindowBase nulls hwnd before DestroyWindow, so WM_DESTROY cannot read it
// from the object. Save here while the handle is still on SimpleBrowserWindow,
// then let the default close path destroy the window.
static void OnCloseManualBrowserWindow(WindowBase::CloseEvent* ev) {
    SaveManualBrowserPos();
    if (ev && ev->e) {
        ev->e->didHandle = false;
    }
}

static void OnDestroyManualBrowserWindow(WindowBase::DestroyEvent* ev) {
    HWND hwnd = ev && ev->e ? ev->e->hwnd : nullptr;
    SaveManualBrowserPos(hwnd);
    gManualBrowserWindow = nullptr;
    // WM_ACTIVATE on the frame runs after we return from DestroyWindow, so
    // restore find focus on the next ui-task turn, not here
    uitask::Post(MkFunc0Void(RestoreFindFocusAfterHelp), "RestoreFindFocusAfterHelp");
}

static bool IsManualBrowserWindowOpen() {
    return gManualBrowserWindow && gManualBrowserWindow->hwnd && IsWindow(gManualBrowserWindow->hwnd);
}

static void DiscardManualBrowserWindowIfClosed() {
    if (!gManualBrowserWindow) {
        return;
    }
    if (!IsManualBrowserWindowOpen()) {
        delete gManualBrowserWindow;
        gManualBrowserWindow = nullptr;
    }
}

static void DeleteManualBrowserWindow() {
    SaveManualBrowserPos();
    delete gManualBrowserWindow;
    gManualBrowserWindow = nullptr;
}

static TempStr ManualMimeFromPathTemp(Str path) {
    Str ext = str::SliceFromCharLast(path, '.');
    TempStr mime = MimeTypeFromExtTemp(ext);
    if (len(mime) == 0) {
        mime = StrL("text/html");
    }
    return mime;
}

static TempStr ManualArchiveLookupPathTemp(Str path) {
    TempStr lookupPath = str::DupTemp(path);
    // IDR_EMBEDDED_PAK stores names with backslashes (MakeLZSA convention) but WebView
    // requests use URL-style forward slashes.
    str::TransCharsInPlace(lookupPath, StrL("/"), StrL("\\"));
    return lookupPath;
}

static bool ManualGetResource(void* ctx, Str path, WebViewResourceResult* res) {
    auto* archive = (lzma::SimpleArchive*)ctx;
    if (!archive || !res || len(path) == 0) {
        return false;
    }

    Str mimePath = path;
    // Doc pages are rendered on demand from .md sources in WebView2.
    if (IsManualDocHtmlPage(path)) {
        path = StrL("manual.shell.html");
        mimePath = path;
    }

    TempStr lookupPath = ManualArchiveLookupPathTemp(path);
    int idx = lzma::GetIdxFromName(archive, lookupPath);
    if (idx < 0) {
        return false;
    }

    u8* data = lzma::GetFileDataByIdx(archive, idx, nullptr);
    if (!data) {
        return false;
    }

    lzma::FileInfo* fi = &archive->files[idx];
    size_t dataLen = fi->uncompressedSize;
    if (str::EqI(path, StrL("manual.shell.html"))) {
        Str themed = ManualInjectThemeCss(Str((char*)data, (int)dataLen));
        free(data);
        data = (u8*)themed.s;
        dataLen = (size_t)len(themed);
    }
    res->data = data;
    res->dataLen = dataLen;
    res->contentType = str::Dup(ManualMimeFromPathTemp(mimePath));
    res->ownsData = true;
    return true;
}

static WebViewResourceProvider ManualResourceProvider() {
    WebViewResourceProvider provider;
    provider.ctx = GetEmbeddedArchive();
    provider.getResource = ManualGetResource;
    return provider;
}

static bool EnsureManualArchiveLoaded() {
    // Manual assets live in the same LzSA as translations / JS runtimes.
    if (!EnsureEmbeddedArchiveLoaded()) {
        logf("EnsureManualArchiveLoaded(): IDR_EMBEDDED_PAK not loaded\n");
        return false;
    }
    lzma::SimpleArchive* archive = GetEmbeddedArchive();
    if (!archive || archive->filesCount == 0) {
        return false;
    }
    // smoke-check a known manual entry
    if (lzma::GetIdxFromName(archive, StrL("manual.shell.html")) < 0) {
        logf("EnsureManualArchiveLoaded: manual.shell.html missing from IDR_EMBEDDED_PAK\n");
        return false;
    }
    logf("EnsureManualArchiveLoaded(): using IDR_EMBEDDED_PAK, %d files\n", archive->filesCount);
    return true;
}

void LaunchDocumentation(Str docURI) {
    TempStr localUrl = DocURIToLocalManualUrlTemp(docURI);
    TempStr webUrl = DocURIToWebUrlTemp(docURI);

    if (HasWebView() && EnsureManualArchiveLoaded()) {
        DiscardManualBrowserWindowIfClosed();
        if (IsManualBrowserWindowOpen()) {
            gManualBrowserParentHwnd = ManualBrowserParentFrame();
            gManualBrowserWindow->webView->resourceProvider = ManualResourceProvider();
            gManualBrowserWindow->webView->Navigate(localUrl);
            HWND hwnd = gManualBrowserWindow->hwnd;
            ShowWindow(hwnd, SW_SHOW);
            if (IsIconic(hwnd)) {
                ShowWindow(hwnd, SW_RESTORE);
            }
            SetForegroundWindow(hwnd);
            return;
        }

        SimpleBrowserCreateArgs args;
        args.title = StrL("SumatraPDF Documentation");
        args.url = localUrl;
        HWND parentFrame = ManualBrowserParentFrame();
        gManualBrowserParentHwnd = parentFrame;
        args.pos = ManualBrowserPlacementRect(parentFrame);
        args.resourceProvider = ManualResourceProvider();
        args.resourceUriPrefix = kManualVirtualHostW;
        args.backgroundColor = ThemeWindowBackgroundColor();
        gManualBrowserWindow = SimpleBrowserWindowCreate(args);
        if (gManualBrowserWindow != nullptr) {
            // No closeOnEsc, not even with EscToExit: the page uses Esc to
            // dismiss its own UI (Ctrl+K search), and we get the key first, so
            // closing here means that UI can never see it (issues #5942, #6084).
            // F1 opened the window and F1 dismisses it, Ctrl+W too.
            gManualBrowserWindow->closeOnF1 = true;
            gManualBrowserWindow->webView->events.jsNotify = ManualOnJsNotify;
            gManualBrowserWindow->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnCloseManualBrowserWindow);
            gManualBrowserWindow->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroyManualBrowserWindow);
            gManualBrowserWindow->onPosChanged = MkFunc0Void(SaveManualBrowserPosNow);
            return;
        }
        gManualBrowserParentHwnd = nullptr;
    }

    SumatraLaunchBrowser(webUrl);
}

// What F1 does: open the documentation window, or close it if it's already up,
// the way ? toggles the keyboard shortcuts window (issue #6084). Only for the
// F1 / menu entry point -- LaunchDocumentation() itself always navigates,
// since its other callers open a specific page.
static void ToggleDocumentationWindow() {
    DiscardManualBrowserWindowIfClosed();
    if (IsManualBrowserWindowOpen()) {
        gManualBrowserWindow->Close();
        return;
    }
    LaunchDocumentation(StrL("/SumatraPDF-documentation"));
}

// If url is a documentation URL (https://www.sumatrapdfreader.org/docs/<page>),
// open it in the embedded manual browser via LaunchDocumentation (which falls
// back to the external browser when WebView is unavailable) and return true.
// Returns false for non-docs URLs so the caller opens them externally. Used by
// the home-page and notification tip links.
bool MaybeLaunchDocumentation(Str url) {
    Str docsPrefix = StrL("https://www.sumatrapdfreader.org/docs");
    if (!str::TrimPrefix(url, docsPrefix)) {
        return false;
    }
    // remainder is "/<page>" (LaunchDocumentation's docURI convention)
    LaunchDocumentation(url);
    return true;
}

// The tab showing the document that owns `annot`. A cut annotation can live in
// a different tab (or window) than the one being pasted into.
static WindowTab* FindTabForAnnotation(Annotation* annot) {
    if (!annot) {
        return nullptr;
    }
    for (MainWindow* w : gWindows) {
        for (WindowTab* t : w->Tabs()) {
            DisplayModel* dm = t->AsFixed();
            EngineBase* engine = dm ? dm->GetEngine() : nullptr;
            if (EngineOwnsAnnotation(engine, annot)) {
                return t;
            }
        }
    }
    return nullptr;
}

// A cut removes the original only after its copy has landed, so a failed paste
// can't lose the annotation (issue #5222). The annotation is gone already if
// its document was closed in between; TakeCutAnnotation() returns null then.
static void DeleteCutAnnotationAfterPaste() {
    Annotation* cut = TakeCutAnnotation();
    WindowTab* tab = FindTabForAnnotation(cut);
    if (!tab) {
        return;
    }
    DeleteAnnotationAndUpdateUI(tab, cut);
}

static Annotation* TryPasteCopiedAnnotation(MainWindow* win, WindowTab* tab, DisplayModel* dm, LPARAM lp) {
    if (!HasCopiedAnnotation() || !win || !tab || !dm) {
        return nullptr;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return nullptr;
    }
    Point pt = HwndGetCursorPos(win->hwndCanvas);
    if (lp != 0) {
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
    }
    int pageNoUnderCursor = dm->GetPageNoByPoint(pt);
    if (pageNoUnderCursor < 0) {
        if (!SetPointToVisiblePage(dm, pt, pageNoUnderCursor)) {
            return nullptr;
        }
    }
    PointF ptOnPage = dm->CvtFromScreen(pt, pageNoUnderCursor);
    // pasting a cut annotation is a move: the new annotation and the delete of
    // the original make one undo step
    EngineMupdfBeginOperation(engine, "Paste annotation");
    Annotation* pasted = PasteCopiedAnnotation(engine, pageNoUnderCursor, ptOnPage);
    if (pasted) {
        DeleteCutAnnotationAfterPaste();
    }
    EngineMupdfEndOperation(engine);
    return pasted;
}

// Place an image stamp at the canvas click (LPARAM from the context menu) or,
// when invoked from the File menu / palette, near the top of the visible page.
static Annotation* CreateImageStampAnnotation(MainWindow* win, WindowTab* tab, DisplayModel* dm, Pixmap* image,
                                              LPARAM lp) {
    if (!win || !tab || !dm || !image) {
        return nullptr;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine || !EngineSupportsAnnotations(engine)) {
        return nullptr;
    }
    Point pt = HwndGetCursorPos(win->hwndCanvas);
    if (lp != 0) {
        pt.x = GET_X_LPARAM(lp);
        pt.y = GET_Y_LPARAM(lp);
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

static TempStr PickImageFilePathTemp(HWND hwnd) {
    WCHAR pathW[MAX_PATH + 1]{};
    str::Builder fileFilter;
    fileFilter.Reserve(256);
    fileFilter.Append(Tr("Image files"));
    fileFilter.Append(StrL("\1*.png;*.jpg;*.jpeg;*.jfif;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.heic;*.heif;*.ico\1"));
    fileFilter.Append(Tr("All files"));
    fileFilter.Append(StrL("\1*.*\1"));
    Str fileFilterStr = ToStr(fileFilter);
    str::TransCharsInPlace(fileFilterStr, StrL("\1"), StrL("\0"));

    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = pathW;
    ofn.nMaxFile = dimofi(pathW);
    ofn.lpstrFilter = CWStrTemp(fileFilterStr);
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) {
        return {};
    }
    return ToUtf8Temp(pathW);
}

static TempStr PickPdfFilePathTemp(HWND hwnd) {
    WCHAR pathW[MAX_PATH + 1]{};
    TempStr filter = fmt("%s\1*.pdf\1%s\1*.*\1", Tr("PDF documents"), Tr("All files"));
    str::TransCharsInPlace(filter, StrL("\1"), StrL("\0"));
    OPENFILENAME ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFile = pathW;
    ofn.nMaxFile = dimofi(pathW);
    ofn.lpstrFilter = CWStrTemp(filter);
    ofn.nFilterIndex = 1;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) {
        return {};
    }
    return ToUtf8Temp(pathW);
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
        path = PickPdfFilePathTemp(win->hwndFrame);
        // the dialog's message loop can reload or close the document
        if (!IsMainWindowValidAndNotClosing(win) || win->CurrentTab() != tab) {
            return;
        }
    }
    InsertPdfPagesInTab(tab, path);
}

//--- replacing an image embedded in a PDF (the image's context menu)

// Replace Image...: asks for the image file to draw in place of the image
void ReplaceImageFromFile(MainWindow* win, IPageElement* imageEl) {
    int pageNo = 0;
    int imageIdx = 0;
    if (!ImageElementPos(imageEl, &pageNo, &imageIdx) || !CanAccessDisk()) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    TempStr path = PickImageFilePathTemp(win->hwndFrame);
    ReplaceImageFromPath(win, tab, pageNo, imageIdx, path);
}

static void PasteImageFromClipboard(MainWindow* win) {
    if (!OpenClipboard(nullptr)) {
        return;
    }
    HBITMAP hbmp = (HBITMAP)GetClipboardData(CF_BITMAP);
    if (!hbmp) {
        CloseClipboard();
        return;
    }
    // create GDI+ bitmap from clipboard HBITMAP
    Gdiplus::Bitmap gdipBmp(hbmp, nullptr);
    CloseClipboard();

    if (gdipBmp.GetWidth() == 0 || gdipBmp.GetHeight() == 0) {
        return;
    }

    // generate unique path in our data dir: clipboard.png, clipboard.1.png, etc.
    TempStr dataDir = GetAppDataDirTemp();
    dir::CreateAll(dataDir);
    TempStr basePath = path::JoinTemp(dataDir, StrL("clipboard.png"));
    TempStr destPath = MakeUniqueFilePathTemp(basePath);

    // save as PNG
    CLSID pngClsid = GetGdiPlusEncoderClsid(L"image/png");
    WCHAR* destW = CWStrTemp(destPath);
    Gdiplus::Status status = gdipBmp.Save(destW, &pngClsid, nullptr);
    if (status != Gdiplus::Ok) {
        return;
    }
    OptimizePngFileAsync(destPath);

    // load the saved file
    if (win) {
        LoadArgs args(destPath, win);
        StartLoadDocument(&args);
    }
}

// toggle command states that need this app's UI (see ToggleCmdState)
bool AppToggleCmdState(MainWindow* win, int cmdId, bool& on) {
    switch (cmdId) {
        case CmdToggleSidebar:
            on = IsSidebarVisible(win);
            return true;
        case CmdToggleBookmarks:
        case CmdToggleTableOfContents:
            on = IsSidebarViewShown(win, SidebarView::Bookmarks);
            return true;
        case CmdToggleThumbnails:
            on = IsSidebarViewShown(win, SidebarView::Thumbnails);
            return true;
        case CmdToggleLayers:
            on = IsSidebarViewShown(win, SidebarView::Layers);
            return true;
        case CmdFavoriteToggle:
            on = IsSidebarViewShown(win, SidebarView::Favorites);
            return true;
        case CmdToggleMenuBar:
            if (win->IsFullScreen()) {
                on = gSettings->fullscreen.showMenubar;
            } else if (win->tabsInTitlebar) {
                on = IsShowingMenuBarRebar(win);
            } else {
                on = GetMenu(win->hwndFrame) != nullptr;
            }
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
        case CmdTogglePdfPreviewLogging:
            on = IsPdfPreviewLoggingEnabled();
            return true;
        case CmdToggleWindowsPreviewer:
            on = IsPreviewInstalled();
            return true;
        case CmdToggleWindowsSearchFilter:
            on = IsSearchFilterInstalled();
            return true;
    }
    return false;
}

// shows a sidebar view in a panel, or hides the panel showing it
static void ToggleSidebarViewCmd(MainWindow* win, SidebarView v) {
    if (IsSidebarViewShown(win, v)) {
        HideSidebarView(win, v);
        return;
    }
    ShowSidebarView(win, v);
}

// Step the document's edit history. MuPDF restores the objects; every wrapper,
// selection and cached rendering that pointed at the old state has to go.
// orig disables Undo / Redo instead of saying why nothing happens
void UndoRedoUnavailable(MainWindow*, bool) {}

enum class AnnotsView {
    Show,
    Hide
};

// Keeps the tab and its engine in sync; rerenders only on change.
static void SetTabAnnotsView(MainWindow* win, WindowTab* tab, AnnotsView view) {
    bool hide = view == AnnotsView::Hide;
    if (tab->hideAnnotations == hide) {
        return;
    }
    tab->hideAnnotations = hide;
    EngineBase* engine = tab->GetEngine();
    if (engine) {
        engine->hideAnnotations = hide;
    }
    MainWindowRerender(win);
}

static LRESULT FrameOnCommand(MainWindow* win, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    int cmdId = LOWORD(wp);
    int invokedCmdId = cmdId;
    bool isAnnotationPlacementCommit = HIWORD(wp) == kAnnotationPlacementCommandCode;

    if (cmdId >= 0xF000) {
        // handle system menu messages for the Window menu (needed for Tabs in Titlebar)
        return SendMessageW(hwnd, WM_SYSCOMMAND, wp, lp);
    }

    if (win && HandleMenuBarCommand(win, cmdId)) {
        return 0;
    }

    if (win && HandleReadAloudMenuCommand(win, cmdId)) {
        return 0;
    }

    if (!IsMainWindowValidAndNotClosing(win)) {
        return DefWindowProc(hwnd, msg, wp, lp);
    }

    WindowTab* tab = win->CurrentTab();

    // a Shortcuts / toolbar entry is a clone with its own id, so map it back to
    // the command it stands for before anything dispatches on the id (#6184)
    CustomCommand* cmd = FindCustomCommand(cmdId);
    if (cmd != nullptr) {
        cmdId = cmd->origId;
    }
    if (ToggleCmdIsNoOp(win, cmd, cmdId)) {
        return 0;
    }

    // a favorite in the Favorites menu carries its file path and page as arguments
    if (cmdId == CmdFavorite) {
        GoToFavoriteByCmd(win, cmd);
        return 0;
    }

    // a recent file in the File menu carries its path as an argument
    if (cmdId == CmdFileHistory && CanAccessDisk()) {
        Str filePath = GetCommandStringArg(cmd, kCmdArgFilePath, {});
        if (len(filePath) > 0) {
            LoadDocument(win, filePath);
        }
        return 0;
    }

    if (cmdId == CmdInsertPdfPages) {
        InsertPdfPagesCmd(win, cmd);
        return 0;
    }

    if (StripGroupCmd(win, tab, invokedCmdId)) {
        return 0;
    }

    if (!win->IsCurrentTabAbout() && IsOpenWithKnownExternalViewerCmd(cmdId)) {
        ViewWithKnownExternalViewer(tab, cmdId);
        return 0;
    }

    // going on again while the end-of-document hint offers the next file
    if (GoOnToNextFile(win, cmdId)) {
        return 0;
    }

    auto* ctrl = win->ctrl;
    DisplayModel* dm = win->AsFixed();

    Annotation* lastCreatedAnnot = nullptr;

    AnnotationType annotType = CmdIdToAnnotationType(cmdId);
    // Add Comment on a text selection: a highlight with its comment editor,
    // in Edit PDF only while the editor is open
    bool addComment = cmdId == CmdAddComment;
    bool editPdfWasOn = win && win->pdfAnnotationsToolbarEnabled;

    // most of them require a win, the few exceptions are no-ops
    switch (cmdId) {
        case CmdViewWithExternalViewer: {
            Str cmdLine = GetCommandStringArg(cmd, kCmdArgCommandLine, {});
            if (len(cmdLine) == 0 || !CanAccessDisk() || !tab || !file::Exists(tab->filePath)) {
                return 0;
            }
            Str filter = GetCommandStringArg(cmd, kCmdArgFilter, {});
            RunWithExe(tab, cmdLine, filter);
            return 0;
        }

        case CmdSetTheme: {
            auto theme = GetCommandStringArg(cmd, kCmdArgTheme, {});
            if (theme) {
                SetTheme(theme);
                ScheduleSaveSettings();
            }
            return 0;
        }

        case CmdFixDefaultApp: {
            // open OS "Open with" / Default apps UI for this extension
            Str ext = GetCommandStringArg(cmd, kCmdArgExt, {});
            if (len(ext) == 0) {
                return 0;
            }
            LaunchDefaultAppDialogForExtension(win->hwndFrame, ext);
            return 0;
        }

        case CmdSelectionHandler: {
            if (!HasPermission(Perm::CopySelection)) {
                return 0;
            }
            auto exe = GetCommandStringArg(cmd, kCmdArgExe, {});
            if (exe) {
                // ${selectionfile} lets a helper program read arbitrarily long
                // text without going near a command-line length limit
                bool isTextOnly;
                TempStr sel = GetSelectedTextTemp(tab, StrL("\n"), isTextOnly);
                if (len(sel) == 0) {
                    return 0;
                }
                TempStr cmdLine = ExpandSelectionVarsTemp(exe, sel, false, 0, nullptr, tab);
                RunWithExe(tab, cmdLine, {});
                return 0;
            }
            auto url = GetCommandStringArg(cmd, kCmdArgURL, {});
            if (len(url) == 0) {
                return 0;
            }
            // try to auto-fix url
            bool isValidURL = (str::Contains(url, StrL("://")));
            if (!isValidURL) {
                url = str::JoinTemp(StrL("https://"), url);
            }
            auto method = ParseSelectionSendMethod(GetCommandStringArg(cmd, kCmdArgMethod, {}));
            if (method == SelectionSendMethod::Get) {
                LaunchBrowserWithSelection(tab, url);
                return 0;
            }
            if (!HasPermission(Perm::InternetAccess) || !HasPermission(Perm::CopySelection)) {
                return 0;
            }
            bool isTextOnlySelection;
            TempStr selText = GetSelectedTextTemp(tab, StrL("\n"), isTextOnlySelection);
            if (len(selText) == 0) {
                return 0;
            }
            auto body = GetCommandStringArg(cmd, kCmdArgBody, {});
            if (method == SelectionSendMethod::PostViaBrowser) {
                SelectionHandlerPostViaBrowser(tab, url, body, selText);
                return 0;
            }
            auto contentType = GetCommandStringArg(cmd, kCmdArgContentType, {});
            auto headers = GetCommandStringArg(cmd, kCmdArgHeaders, {});
            SelectionHandlerPost(tab, url, body, contentType, headers, selText);
            return 0;
        }

        case CmdExec: {
            auto filter = GetCommandStringArg(cmd, kCmdArgFilter, {});
            auto cmdLine = GetCommandStringArg(cmd, kCmdArgExe, {});
            if (len(cmdLine) == 0 || !CanAccessDisk()) {
                return 0;
            }
            RunWithExe(tab, cmdLine, filter);
            return 0;
        }

        case CmdNewWindow:
            CreateAndShowMainWindow(nullptr);
            break;

        case CmdTabGroupSave:
            ShowSaveTabGroupDialog(win);
            break;

        case CmdTabGroupRestore:
            ShowOpenTabGroupDialog(win);
            break;

        case CmdDuplicateInNewWindow:
            DuplicateInNewWindow(win);
            break;

        case CmdViewAsHex:
            ViewTabAsHex(tab);
            break;

        case CmdDuplicateInNewTab:
            // meant to make it easy to compare 2 parts of a document
            if (!win->IsCurrentTabAbout() && win->IsDocLoaded()) {
                DuplicateTabInNewTab(win->CurrentTab());
            }
            break;

        case CmdOpenFile:
            OpenFile(win);
            break;

        case CmdOpenFileNoHistory:
            OpenFile(win, true);
            break;

        case CmdOpenFileWithOSFilePicker:
            OpenFileWithOSFilePicker(win);
            break;

        case CmdOpenFileWithSumatraFilePicker:
            if (CanAccessDisk() && !gPluginMode) {
                ShowNavFilesInFolder(win);
            }
            break;

        case CmdToggleFilePicker:
            ToggleFilePicker();
            for (MainWindow* w : gWindows) {
                UpdateAppMenu(w, w->menu);
            }
            break;

        case CmdToggleBoolSetting: {
            // e.g. [CmdToggleBoolSetting Fullscreen.ShowMenubar] in Shortcuts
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

        case CmdShowInFolder:
            ShowCurrentFileInFolder(win);
            break;

        case CmdShowGeneratedHTML:
            ShowGeneratedMarkdownHtml(win);
            break;

        case CmdOpenPrevFileInFolder:
        case CmdOpenNextFileInFolder:
            if (!win->IsCurrentTabAbout()) {
                // folder browsing should also work when an error page is displayed,
                // so special-case it before the win->IsDocLoaded() check
                bool forward = cmdId == CmdOpenNextFileInFolder;
                OpenNextPrevFileInFolder(win, forward);
            }
            break;

        case CmdNavigateFilesInFolder:
            // also works on the home page, where it starts in the folder of the
            // most recently opened document
            ShowNavFilesInFolder(win);
            break;

        case CmdRenameFile:
            RenameCurrentFile(win);
            break;

        case CmdCopyTemporaryFileToNonTemporary:
            CopyTemporaryFileToPermanent(win);
            break;

        case CmdOpenFromURL:
            if (CanAccessDisk() && !gPluginMode) {
                ShowOpenFromUrlDialog(win);
            }
            break;

        case CmdDeleteFile:
            DeleteCurrentFile(win);
            break;

        case CmdDeleteFileAndOpenNext:
            DeleteCurrentFileAndOpenNext(win);
            break;

        case CmdSaveAs:
            SaveCurrentFileAs(win);
            break;

        case CmdPrint:
            // not PrintCurrentFile(win): see PrintCurrentFileDeferred
            PostForWindow(win, PrintCurrentFileDeferred, "CmdPrint");
            break;

        case CmdPrintSelection:
            // the print dialog with "Selection" pre-selected; the selection
            // can also be printed via CmdPrint by picking that radio button
            PostForWindow(win, PrintSelectionDeferred, "CmdPrintSelection");
            break;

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

        case CmdCopyFilePath:
            CopyFilePath(tab);
            break;

        case CmdCopyLocationToClipboard:
            CopyLocationToClipboard(tab);
            break;

        case CmdCommandPalette: {
            Str mode = {};
            if (cmd) {
                mode = GetCommandStringArg(cmd, kCmdArgMode, {});
            }
            RunCommandPalette(win, mode, 0);
        } break;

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

        case CmdQuickEditSettings:
            RunCommandPalette(win, Str(kPalettePrefixBoolSettings), 0);
            break;

        case CmdAIChatWithClaudeCode:
            logf("CmdAIChatWithClaudeCode dispatched\n");
            OnAIChatToggle(win, (int)AIChatBackend::Claude);
            break;

        case CmdAIChatWithGrokBuild:
            logf("CmdAIChatWithGrokBuild dispatched\n");
            OnAIChatToggle(win, (int)AIChatBackend::Grok);
            break;

        case CmdAIChatWithOpenAICodex:
            logf("CmdAIChatWithOpenAICodex dispatched\n");
            OnAIChatToggle(win, (int)AIChatBackend::Codex);
            break;

        case CmdAIChatWithCustomAPI:
            OnAIChatToggle(win, (int)AIChatBackend::CustomAPI);
            break;

        case CmdToggleAIChat:
            OnAIChatToggleCurrent(win);
            break;

        case CmdAIChatWithAntiGravity:
            logf("CmdAIChatWithAntiGravity dispatched\n");
            OnAIChatToggle(win, (int)AIChatBackend::AntiGravity);
            break;

        case CmdClearHistory:
            ClearHistory(win);
            break;

        case CmdRemoveDeletedFilesFromHistory:
            RemoveDeletedFilesFromHistory(win);
            break;

        case CmdDeleteCachedFiles:
            DeleteCachedFiles(win);
            break;

        case CmdReopenLastClosedFile:
            ReopenLastClosedFile(win);
            break;

        case CmdShowLog:
            ShowLogFileSmart();
            break;

        case CmdDebugShowCrashMiniDumps:
            ShowCrashMiniDumps(win);
            break;

        case CmdDebugSaveSettings:
            SaveSettingsNow();
            break;

        case CmdDebugShowDownloadedFonts:
            ShowTextInWindow(StrL("SumatraPDF - Fonts"), DownloadedFontsReportTemp());
            break;

        case CmdScreenshot:
            TakeScreenshots(win->hwndFrame);
            break;

        case CmdSetScreenshotHotkey:
            ShowSetScreenshotHotkeyDialog(win->hwndFrame);
            break;

        case CmdSaveImage:
            ShowImageEditWindow(win->hwndFrame, ImageEditMode::Save, CurrentImageTabPathTemp(win));
            break;

        case CmdCropImage:
            ShowImageEditWindow(win->hwndFrame, ImageEditMode::Crop, CurrentImageTabPathTemp(win));
            break;

        case CmdResizeImage:
            ShowImageEditWindow(win->hwndFrame, ImageEditMode::Resize, CurrentImageTabPathTemp(win));
            break;

        case CmdConvertImageToPdf:
            ShowImageEditWindow(win->hwndFrame, ImageEditMode::Save, CurrentImageTabPathTemp(win), nullptr,
                                /* selectPdf */ true);
            break;

        case CmdPasteClipboardImage: {
            // Ctrl+V in a text box is that box's paste
            if (ForwardEditMsgToFocusedEditControl(WM_PASTE)) {
                return 0;
            }
            // Ctrl+V pastes a copied annotation, but only while ours is the most
            // recent copy. An image copied in another app since then wins, or the
            // annotation would hijack Ctrl+V for the rest of the session.
            bool pasteAnnot = win && win->pdfAnnotationsToolbarEnabled &&
                              (CopiedAnnotationIsFresh() || !IsClipboardFormatAvailable(CF_BITMAP));
            if (pasteAnnot) {
                lastCreatedAnnot = TryPasteCopiedAnnotation(win, tab, dm, lp);
                if (lastCreatedAnnot) {
                    break;
                }
            }
            PasteImageFromClipboard(win);
        } break;

        case CmdPasteAnnotation: {
            lastCreatedAnnot = TryPasteCopiedAnnotation(win, tab, dm, lp);
        } break;

        case CmdListPrinters: {
            NotificationCreateArgs nargs;
            nargs.win = win;
            nargs.msg = Tr("Collecting list of printers");
            ShowNotification(nargs);
            auto* data = new HWND(win->hwndCanvas);
            RunAsync(MkFunc0<HWND>(ListPrintersThread, data), StrL("ListPrinters"));
            break;
        }

        case CmdNextTab:
        case CmdPrevTab: {
            bool reverse = cmdId == CmdPrevTab;
            TabsOnCtrlTab(win, reverse);
        } break;

        case CmdNextTabSmart:
        case CmdPrevTabSmart: {
            if (gSettings->ctrlTabSimple) {
                // simple (pre-3.6) behavior: switch tabs immediately, in tab-strip order
                TabsOnCtrlTab(win, cmdId == CmdPrevTabSmart);
                break;
            }
            if (win && win->TabCount() > 1) {
                int advance = cmdId == CmdNextTabSmart ? 1 : -1;
                RunCommandPalette(win, Str(kPalettePrefixTabs), advance);
            }
        } break;

        case CmdMoveTabRight:
        case CmdMoveTabLeft: {
            int dir = (cmdId == CmdMoveTabRight) ? 1 : -1;
            MoveTab(win, dir);
        } break;

        case CmdCloseAllTabs: {
            CloseAllTabs(win);
            break;
        }

        case CmdCloseWindow:
            // what the close button does: asks, then closes all the tabs
            PostMessageW(win->hwndFrame, WM_CLOSE, 0, 0);
            break;
        case CmdCloseMissingTabs:
            CloseMissingFileTabs(win);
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
        } break;

        case CmdExit:
            OnMenuExit();
            break;

        case CmdReloadDocument:
            ReloadDocument(win, false);
            break;

        case CmdCreateShortcutToFile:
            CreateLnkShortcut(win);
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
                return 0;
            }
            float towards = (cmdId == CmdZoomIn) ? kZoomMax : kZoomMin;
            auto zoom = ctrl->GetNextZoomStep(towards);
            Point mousePos = HwndGetCursorPos(win->hwndCanvas);
            SmartZoom(win, zoom, &mousePos, true);
        } break;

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
        case CmdZoomShrinkToFit:
        case CmdZoomActualSize:
            OnMenuZoom(win, cmdId);
            break;

        case CmdZoomCustom: {
            if (cmd && cmd->firstArg) {
                float virtZoom = cmd->firstArg->floatVal;
                SmartZoom(win, virtZoom, nullptr, true);
            } else {
                ShowCustomZoomDialog(win);
            }
        } break;

        case CmdZoomToSelection:
            ZoomToSelection(win);
            break;

        case CmdSinglePageView:
            SwitchToDisplayMode(win, DisplayMode::SinglePage, true);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdFacingView:
            SwitchToDisplayMode(win, DisplayMode::Facing, true);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdBookView:
            SwitchToDisplayMode(win, DisplayMode::BookView, true);
            ShowViewModeNotification(win, cmdId);
            break;

        case CmdToggleContinuousView:
            ToggleContinuousView(win);
            break;

        case CmdToggleMangaMode:
            ToggleMangaMode(win);
            break;

        case CmdToggleAutoRotateWidePages:
            ToggleAutoRotateWidePages();
            break;

        case CmdToggleUniformPageWidth:
            ToggleUniformPageWidth(win);
            break;

        case CmdToggleTrimEmptyMargins:
            ToggleTrimEmptyMargins(win);
            break;

        case CmdToggleTrimTopBottom:
            ToggleTrimTopBottom(win);
            break;

        case CmdToggleTrimHeadersFooters:
            ToggleTrimHeadersFooters(win);
            break;

        case CmdTrimHeadersFootersDialog:
            ShowTrimHeadersFootersDialog(win);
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

        case CmdToggleFreePan:
            ToggleFreePan(win);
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
            ShowWindow(win->hwndFrame, SW_MINIMIZE);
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
                    for (MainWindow* w : gWindows) {
                        ShowOrHideToolbar(w);
                    }
                } else {
                    SetToolbarModeAndApply(mode);
                }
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

        case CmdChangeScrollbar:
            ShowChangeScrollbarDialog(win);
            break;

        case CmdChangeBackgroundColor:
            ShowChangeBackgroundColorDialog(win);
            break;

        case CmdAdjustBrightness:
        case CmdAdjustContrast:
            ShowBrightnessContrastDialog(win);
            break;

        case CmdChangeEbookSettings:
            ShowEbookSettingsDialog(win);
            break;

        case CmdSaveAnnotations: {
            SaveAnnotationsToExistingFile(tab);
            break;
        }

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
            if (!tab) {
                break;
            }
            if (TtsIsSpeaking()) {
                TtsStop();
            }
            // mouse position in canvas coordinates; from the command palette
            // it's encoded in lp (the live cursor is over the palette)
            Point pt = HwndGetCursorPos(win->hwndCanvas);
            if (lp != 0) {
                pt.x = GET_X_LPARAM(lp);
                pt.y = GET_Y_LPARAM(lp);
            }
            ReadAloudFromCursorInTab(tab, pt);
            break;
        }

        case CmdInvokeInverseSearch: {
            InvokeInverseSearch(tab);
            break;
        }

        case CmdSetInverseSearch:
            ShowInverseSearchDialog(win);
            break;

        case CmdSaveAnnotationsNewFile: {
            SaveAnnotationsToMaybeNewPdfFile(tab);
            break;
        }

        case CmdApplyRedactions: {
            ApplyRedactionsInTab(tab);
            break;
        }

        case CmdShowSignatures:
            if (win) {
                ShowSidebarView(win, SidebarView::Signatures);
            }
            break;

        case CmdToggleLayers:
            if (!win) {
                break;
            }
            if (IsSidebarViewShown(win, SidebarView::Layers)) {
                HideSidebarView(win, SidebarView::Layers);
            } else {
                ShowSidebarView(win, SidebarView::Layers);
            }
            break;

        case CmdSignDocument: {
            bool certify = cmd && GetCommandBoolArg(cmd, kCmdArgCertify, false);
            ShowSignDocumentDialog(win, {}, false, certify ? kPdfCertifyNoChanges : 0);
            break;
        }

        case CmdToggleMenuBar:
            ToggleMenuBar(win, false);
            break;

        case CmdToggleWindowsPreviewer: {
            PreviousInstallationInfo info;
            GetPreviousInstallInfo(&info);
            if (info.installationDir) {
                if (IsPreviewInstalled()) {
                    UnRegisterPreviewer();
                } else {
                    RegisterPreviewer(info.allUsers, info.installationDir, {kAllPreviewExts, kAllPreviewExts});
                }
            }
            break;
        }

        case CmdToggleWindowsSearchFilter: {
            PreviousInstallationInfo info;
            GetPreviousInstallInfo(&info);
            if (info.installationDir) {
                if (IsSearchFilterInstalled()) {
                    UnRegisterSearchFilter();
                } else {
                    RegisterSearchFilter(info.allUsers, info.installationDir);
                }
            }
            break;
        }

        case CmdChangeLanguage:
            ShowChangeLanguageDialog(win);
            break;

        case CmdCustomizeToolbar:
            ShowCustomizeToolbarDialog(win);
            break;

        case CmdManageStamps:
            ShowManageStampsDialog(win);
            break;

        case CmdToggleSidebar:
            ToggleSidebar(win);
            break;

        case CmdToggleBookmarks:
        case CmdToggleTableOfContents:
            ToggleSidebarViewCmd(win, SidebarView::Bookmarks);
            break;

        case CmdToggleThumbnails:
            ToggleSidebarViewCmd(win, SidebarView::Thumbnails);
            break;

        case CmdExpandToCurrentPage:
            ExpandTocToCurrentPage(win);
            break;

        case CmdAutoGenerateTOC: {
            DisplayModel* fixed = win->AsFixed();
            if (!fixed) {
                break;
            }
            // shown when the headings arrive (TocChanged), or now if the
            // document already has a TOC
            win->CurrentTab()->showToc = true;
            fixed->StartHeadingToc(HeadingTocStart::Always);
            if (!EngineMupdfHeadingTocPending(fixed->GetEngine())) {
                SetTocVisibility(win, true);
            }
            break;
        }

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

        case CmdToggleReadingBar:
            ReadingBarToggle(win);
            break;

        case CmdToggleReadingBarInvert:
            ReadingBarToggleInvert(win);
            break;

        case CmdScrollUpHalfPage: {
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, SB_PAGEUP);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            int currentPos = PageScrollPos(win);
            SendMessageW(win->hwndCanvas, WM_VSCROLL, kSbHalfPageUp, 0);
            if (PageScrollPos(win) == currentPos) {
                win->ctrl->GoToPrevPage(true);
                OnDocumentVerticalScrollIntent(win, false);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        // TODO: do I need both CmdScrollUpPage and CmdGoToPrevPage
        case CmdScrollUpPage: {
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, SB_PAGEUP);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            int currentPos = PageScrollPos(win);
            if (win->ctrl->GetZoomVirtual() != kZoomFitContent) {
                SendMessageW(win->hwndCanvas, WM_VSCROLL, SB_PAGEUP, 0);
            }
            if (PageScrollPos(win) == currentPos) {
                win->ctrl->GoToPrevPage(true);
                OnDocumentVerticalScrollIntent(win, false);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        case CmdScrollDown:
        case CmdScrollUp: {
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, cmdId == CmdScrollUp ? SB_LINEUP : SB_LINEDOWN);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            if (dm && dm->NeedVScroll() && dm->GetZoomVirtual() != kZoomFitContent) {
                int n = GetCommandIntArg(cmd, kCmdArgN, 1);
                WPARAM dir = (cmdId == CmdScrollUp) ? SB_LINEUP : SB_LINEDOWN;
                for (int i = 0; i < n; i++) {
                    SendMessageW(win->hwndCanvas, WM_VSCROLL, dir, 0);
                }
            } else {
                // in single page view or fit content, scrolls by page
                if (cmdId == CmdScrollUp) {
                    win->ctrl->GoToPrevPage(true);
                } else {
                    win->ctrl->GoToNextPage();
                }
                // VSCROLL path already reports intent; page flips here need it
                OnDocumentVerticalScrollIntent(win, cmdId == CmdScrollDown);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        case CmdGoToPrevPage:
        case CmdGoToNextPage: {
            if (!win->IsDocLoaded()) {
                return 0;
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
            ReadAloudOnUserViewChanged(win);
            break;
        }

        case CmdGoToPrevChapter:
        case CmdGoToNextChapter:
            if (win->IsDocLoaded()) {
                GoToAdjacentChapter(win, cmdId == CmdGoToNextChapter);
            }
            break;

        case CmdScrollDownHalfPage: {
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, SB_PAGEDOWN);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            int currentPos = PageScrollPos(win);
            SendMessageW(win->hwndCanvas, WM_VSCROLL, kSbHalfPageDown, 0);
            if (PageScrollPos(win) == currentPos) {
                win->ctrl->GoToNextPage();
                OnDocumentVerticalScrollIntent(win, true);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        case CmdScrollDownPage: {
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, SB_PAGEDOWN);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            int currentPos = PageScrollPos(win);
            if (win->ctrl->GetZoomVirtual() != kZoomFitContent) {
                SendMessageW(win->hwndCanvas, WM_VSCROLL, SB_PAGEDOWN, 0);
            }
            if (PageScrollPos(win) == currentPos) {
                win->ctrl->GoToNextPage();
                OnDocumentVerticalScrollIntent(win, true);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        // TODO: rename CmdScrollLeftOrPrevPage
        case CmdScrollLeft: {
            if (!win->IsDocLoaded()) {
                return 0;
            }
            if (dm && dm->NeedHScroll()) {
                int n = GetCommandIntArg(cmd, kCmdArgN, 1);
                for (int i = 0; i < n; i++) {
                    SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_LINELEFT, 0);
                }
            } else if (dm) {
                // manga (R2L): Left advances (issue #3964)
                // toRight=false → goNext when R2L (same as GoToPageHorizontal)
                bool goNext = dm->GetDisplayR2L();
                dm->GoToPageHorizontal(false);
                // same next-file tip path as Page Up / Up: leave end dismisses
                OnDocumentVerticalScrollIntent(win, goNext);
            } else {
                win->ctrl->GoToPrevPage();
                OnDocumentVerticalScrollIntent(win, false);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        case CmdScrollLeftPage: {
            SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_PAGELEFT, 0);
        } break;

        case CmdScrollRight: {
            if (!win->IsDocLoaded()) {
                return 0;
            }
            if (dm && dm->NeedHScroll()) {
                int n = GetCommandIntArg(cmd, kCmdArgN, 1);
                for (int i = 0; i < n; i++) {
                    SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_LINERIGHT, 0);
                }
            } else if (dm) {
                // manga (R2L): Right goes back (issue #3964)
                // toRight=true → goNext when LTR
                bool goNext = !dm->GetDisplayR2L();
                dm->GoToPageHorizontal(true);
                OnDocumentVerticalScrollIntent(win, goNext);
            } else {
                win->ctrl->GoToNextPage();
                OnDocumentVerticalScrollIntent(win, true);
            }
            ReadAloudOnUserViewChanged(win);
        } break;

        case CmdScrollRightPage: {
            SendMessageW(win->hwndCanvas, WM_HSCROLL, SB_PAGERIGHT, 0);
        } break;

        case CmdGoToFirstPage:
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, SB_TOP);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            ctrl->GoToFirstPage();
            OnDocumentVerticalScrollIntent(win, false);
            ReadAloudOnUserViewChanged(win);
            break;

        case CmdGoToLastPage:
            if (win->IsCurrentTabAbout()) {
                HomePageOnVScroll(win, SB_BOTTOM);
                return 0;
            }
            if (!win->IsDocLoaded()) {
                return 0;
            }
            if (!ctrl->GoToLastPage()) {
                SendMessageW(win->hwndCanvas, WM_VSCROLL, SB_BOTTOM, 0);
            }
            OnDocumentVerticalScrollIntent(win, true);
            ReadAloudOnUserViewChanged(win);
            break;

        case CmdGoToPage:
            OnMenuGoToPage(win);
            break;

        case CmdTogglePresentationMode:
            TogglePresentationMode(win);
            break;

        case CmdToggleFullscreen:
            ToggleFullScreen(win);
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

        case CmdFindHistory:
        case CmdFindFirst:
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

        case CmdFindNextSel:
            FindSelection(win, TextSearch::Direction::Forward);
            break;

        case CmdFindPrevSel:
            FindSelection(win, TextSearch::Direction::Backward);
            break;

        case CmdHelpVisitWebsite:
            SumatraLaunchBrowser(Str(kWebsiteURL));
            break;
        case CmdReportBug:
        case CmdRequestFeature:
            ShowIssueReportDialog(win, cmdId == CmdReportBug ? IssueReportKind::Bug : IssueReportKind::Feature);
            break;

        case CmdHelpOpenManual:
            ToggleDocumentationWindow();
            break;

        case CmdHelpOpenKeyboardShortcuts:
            LaunchDocumentation(StrL("/Keyboard-shortcuts"));
            break;

        case CmdToggleKeyboardHelp:
            ToggleKeyboardHelp(win);
            break;

        case CmdHelpOpenManualOnWebsite:
            SumatraLaunchBrowser(Str(kManualURL));
            break;

        case CmdContributeTranslation:
            SumatraLaunchBrowser(Str(kContributeTranslationsURL));
            break;

        case CmdHelpAbout:
            ShowAboutWindow(win);
            break;

        case CmdCheckUpdate:
            StartAsyncUpdateCheck(win, UpdateCheck::UserInitiated);
            break;

        case CmdInstallPrereleaseUpdate:
            DownloadAndInstallPendingUpdate(win);
            break;

        case CmdTogglePdfPreviewLogging: {
            bool enabled = !IsPdfPreviewLoggingEnabled();
            SetPdfPreviewLoggingEnabled(enabled);
            TempStr notifMsg;
            if (enabled) {
                TempStr dir = GetPdfPreviewLogDirTemp();
                notifMsg = fmt("PDF preview logging enabled.\nLogs: %s", dir ? dir : StrL("(unknown)"));
            } else {
                notifMsg = str::DupTemp(StrL("PDF preview logging disabled."));
            }
            NotificationCreateArgs nargs;
            nargs.win = win;
            nargs.msg = notifMsg;
            nargs.timeoutMs = 8000;
            ShowNotification(nargs);
        } break;

        case CmdOptions:
            ShowSettingsDialog(win);
            break;

        case CmdAdvancedSettings:
            ShowAdvancedSettingsDialog(win);
            break;

        case CmdInstallPortable:
            if (CanInstallPortable()) {
                OnMenuExit();
                if (len(gWindows) == 0 && !LaunchPortableInstaller()) {
                    MsgBox(nullptr, Tr("The installer could not be started."), Tr("Install SumatraPDF"),
                           MB_OK | MB_ICONERROR);
                }
            }
            break;

        case CmdFileAssociations:
            ShowFileAssociations(win);
            break;

        case CmdRunPDFScript:
            ShowPDFScriptDialog(win);
            break;

        case CmdConfigureRestrictedUse:
            ShowConfigureRestrictedUseDialog(win);
            break;

        case CmdOpenSettingsFile:
            OpenSettingsFileInEditor();
            break;

        case CmdChangeTheme:
            ShowChangeThemeDialog(win);
            break;

        case CmdSendByEmail:
            SendAsEmailAttachment(tab);
            break;

        case CmdProperties: {
            ShowProperties(win->hwndFrame, win->ctrl);
            break;
        }

        case CmdPdfShowInfo: {
            if (tab && tab->filePath && CouldBePDFDoc(tab)) {
                if (tab->hwndPDFInfo && IsWindow(tab->hwndPDFInfo)) {
                    SetForegroundWindow(tab->hwndPDFInfo);
                } else {
                    TempStr info = EngineMupdfGetPdfInfo(tab->filePath,
                                                         EngineMupdfToolPasswordTemp(tab->GetEngine(), tab->filePath));
                    if (info) {
                        tab->hwndPDFInfo = ShowTextInWindow(StrL("PDF Info"), info, &tab->hwndPDFInfo);
                    }
                }
            }
            break;
        }

        case CmdShowErrors: {
            EngineBase* engine = dm ? dm->GetEngine() : nullptr;
            if (engine && engine->HasErrors()) {
                // GetErrorsTextTemp is the engine's internal buffer; ShowTextInWindow
                // copies it before returning, so it must not be kept past this frame.
                TempStr text = engine->GetErrorsTextTemp();
                TextWindowOption opt = DocErrorsWindowOption();
                ShowTextInWindow(StrL("Errors"), text, nullptr, &opt);
            }
            break;
        }

        case CmdDocumentShowOutline: {
            if (tab && tab->ctrl && tab->ctrl->HasToc()) {
                if (tab->hwndPDFOutline && IsWindow(tab->hwndPDFOutline)) {
                    SetForegroundWindow(tab->hwndPDFOutline);
                } else if (tab->filePath && CouldBePDFDoc(tab)) {
                    TempStr outline = EngineMupdfGetPdfOutline(tab->filePath);
                    if (outline) {
                        tab->hwndPDFOutline = ShowTextInWindow(StrL("Document Outline"), outline, &tab->hwndPDFOutline);
                    }
                } else {
                    TocTree* tocTree = tab->ctrl->GetToc();
                    if (tocTree && tocTree->root) {
                        str::Builder s;
                        TocItemToText(s, tocTree->root, 0);
                        tab->hwndPDFOutline =
                            ShowTextInWindow(StrL("Document Outline"), ToStr(s), &tab->hwndPDFOutline);
                    }
                }
            }
            break;
        }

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

        case CmdMergePDF:
            ShowMergePdfDialog(win);
            break;

        case CmdImagesToPdf:
            MakePdfFromImages(win);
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

        case CmdDocumentExtractText:
            ShowPdfExtractTextDialog(win);
            break;

        case CmdExportMarkdown:
            ShowExportMarkdownDialog(win);
            break;

        case CmdExportAnnotations:
            ExportAnnotations(win);
            break;

        case CmdMoveFrameFocus:
            if (!HwndIsFocused(win->hwndFrame)) {
                HwndSetFocus(win->hwndFrame);
            } else if (win->uiState.sidebarTopVisible) {
                FocusSidebarPanel(win->sidebarTop);
            }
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

        case CmdSearchGoogleLens:
            SearchWithGoogleLens(tab);
            break;

        case CmdSearchGoogleLensPage:
            SearchGoogleLensPage(tab, tab && tab->ctrl ? tab->ctrl->CurrentPageNo() : 0);
            break;

        case CmdSearchGoogleLensImage:
            SearchGoogleLensImage(tab, nullptr);
            break;

        case CmdCopySelectionAsImage:
            if (tab && tab->win) {
                CopySelectionAsImageToClipboard(tab->win);
            }
            break;

        case CmdSaveSelectionAsImage:
            ShowSaveSelectionAsImageDialog(win);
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

        case CmdNavigateThumbnail:
            RunCommandPalette(win, Str(kPalettePrefixThumbnails), 0);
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

        case CmdCopySelection: {
            // while the translation tip is up, Ctrl+C copies the translation
            Str tipText;
            Rect tipAnchor;
            if (TranslateTipFor(win, tipText, tipAnchor)) {
                CopyTextToClipboard(tipText);
                break;
            }
            CopySelectionInTabToClipboard(tab);
            break;
        }

        case CmdCopyAnnotation:
            CopyOrCutAnnotationInTab(tab, lp, /* cut */ false);
            break;

        case CmdUndo:
            // Ctrl+Z in a text box is that box's undo, not ours
            if (ForwardEditMsgToFocusedEditControl(WM_UNDO)) {
                return 0;
            }
            UndoRedoInTab(tab, /* redo */ false);
            break;

        case CmdRedo:
            UndoRedoInTab(tab, /* redo */ true);
            break;

        case CmdCutAnnotation:
            // Ctrl+X in a text box is that box's cut, not ours
            if (ForwardEditMsgToFocusedEditControl(WM_CUT)) {
                return 0;
            }
            CopyOrCutAnnotationInTab(tab, lp, /* cut */ true);
            break;

        case CmdSelectAll:
            // Ctrl+A in a text box is that box's select-all, not the page's
            if (SelectAllInFocusedEditControl()) {
                return 0;
            }
            OnSelectAll(win);
            break;

        case CmdSelectCurrentPage:
            OnSelectCurrentPage(win);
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
            if (int fallback = RunCaretCmd(win, cmdId, IsShiftPressed())) {
                HwndSendCommand(win->hwndFrame, fallback);
            }
            break;

        case CmdDebugToggleRtl:
            gForceRtl = !gForceRtl;
            for (auto* w : gWindows) {
                UpdateWindowRtlLayout(w);
            }
            break;

        case CmdDebugToggleDpiOverride:
            ToggleDpiOverride();
            break;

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

        case CmdToggleLinks:
            gSettings->showLinks = !gSettings->showLinks;
            RedrawAllWindows();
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
                    RefHoverHide(w->refHover, w->hwndCanvas);
                    StopKeyboardLinkFollowing(w);
                }
            }
            break;

        case CmdToggleImages:
            // not a setting like showLinks: this is a debug aid, so it lasts
            // for the session and doesn't end up in everyone's settings file
            ToggleShowImageOutlines();
            RedrawAllWindows();
            break;

        case CmdToggleTransparencyGrid:
            ToggleTransparencyGrid();
            // cached tiles were rendered opaque; bump epoch so they are not reused
            if (gRenderCache) {
                gRenderCache->BumpDarkModeEpoch();
            }
            RedrawAllWindows();
            break;

        case CmdTogglePageGrid:
            TogglePageGrid();
            RedrawAllWindows();
            break;

        case CmdMeasure:
            ToggleMeasurement(win);
            break;

        case CmdConfigurePageGrid:
            ShowPageGridDialog(win);
            break;

        case CmdDebugShowFitContentArea:
            // like CmdToggleImages: session-only debug aid, not a setting
            ToggleShowFitContentArea();
            RedrawAllWindows();
            break;

        case CmdToggleShowAnnotations:
            if (tab) {
                SetTabAnnotsView(win, tab, tab->hideAnnotations ? AnnotsView::Show : AnnotsView::Hide);
            }
            break;

        case CmdShowAnnotations:
            if (tab) {
                SetTabAnnotsView(win, tab, AnnotsView::Show);
            }
            break;

        case CmdHideAnnotations:
            if (tab) {
                SetTabAnnotsView(win, tab, AnnotsView::Hide);
            }
            break;

#if IS_DEBUG
        case CmdDebugStartStressTest: {
            if (!win) {
                return 0;
            }

            // TODO: ideally would ask user for the cmd-line args but this will do
            Flags f;
            // f.stressTestPath = str::Dup(StrL("C:\\Users\\kjk\\!sumatra\\all formats"));
            f.stressTestPath = str::Dup(StrL("D:\\sumstress"));
            f.stressRandomizeFiles = true;
            f.stressTestMax = 25;
            StartStressTest(&f, win);
        } break;
#endif

        // the Debug menu is also in pre-release builds
        case CmdDebugShowNotif: {
            {
                NotificationCreateArgs args;
                args.win = win;
                args.groupId = kNotifPersistentWarning;
                args.msg = StrL("This is a second notification\nMy friend.");
                args.warning = false;
                args.timeoutMs = kNotifDefaultTimeOut;
                ShowNotification(args);
            }
            {
                NotificationCreateArgs args;
                args.win = win;
                args.groupId = kNotifAdHoc;
                args.msg = StrL("This is a second notification\nMy friend.");
                args.warning = false;
                args.timeoutMs = 0;
                ShowNotification(args);
            }

            {
                NotificationCreateArgs args;
                args.win = win;
                args.msg = StrL("This is a notification");
                args.groupId = kNotifAdHoc;
                args.warning = true;
                args.timeoutMs = 0;
                ShowNotification(args);
            }

            {
                NotificationCreateArgs args;
                args.win = win;
                args.groupId = kNotifAdHoc;
                args.warning = false;
                args.timeoutMs = 0;
                auto wnd = ShowNotification(args);
                UpdateNotificationProgress(wnd, StrL("Progress"), 50);
            }

            // a notification whose content is a VirtCtrl tree we build here
            ShowCustomNotification(win->hwndCanvas, MakeDebugPixmapNotifContent(win->hwndCanvas));
        } break;

#if IS_DEBUG
        case CmdDebugCrashMe:
            CrashMe();
            break;

        case CmdDebugCorruptMemory:
            DebugCorruptMemory();
            break;
#endif

        case CmdFavoriteAdd:
            AddFavoriteForCurrentPage(win);
            break;

        case CmdFavoriteDel:
            if (win->IsDocLoaded()) {
                auto path = ctrl->GetFilePath();
                DelFavorite(path, win->currPageNo, ctrl);
            }
            break;

        case CmdFavoriteToggle:
            ToggleFavorites(win);
            break;
        case CmdFavoriteShowInTab:
            ToggleFavoritesTab(win);
            break;
        case CmdEditFavorites:
            ShowEditFavoritesDialog(win);
            break;

        case CmdGoToHomePage:
            GoToHomeTab(win);
            break;

        case CmdNewTab:
            AddExtraHomeTab(win);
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

        case CmdTogglePageInfo: {
            // "page info" tip: make figuring out current page and
            // total pages count a one-key action (unless they're already visible)
            TogglePageInfoHelper(win);
        } break;

        case CmdTogglePageBoxes: {
            win->showPageBoxes = !win->showPageBoxes;
            win->RedrawAll(true);
        } break;

        case CmdInvertColors: {
            // swaps the page colors for this session, whatever they are and
            // whatever the theme is. Use CmdSetDocumentColorsFollowTheme to
            // change how (or whether) pages follow the theme (issue #5887)
            SetInvertPageColors(!GetInvertPageColors());
            UpdateDocumentColors();
            break;
        }
        case CmdToggleNightLight:
            gSettings->fixedPageUI.nightLight = !gSettings->fixedPageUI.nightLight;
            UpdateDocumentColors();
            ScheduleSaveSettings();
            break;

        case CmdToggleGrayscale: {
            gSettings->fixedPageUI.grayscale = !gSettings->fixedPageUI.grayscale;
            UpdateDocumentColors();
            ScheduleSaveSettings();
            break;
        }

        case CmdToggleLineWeights:
            ToggleLineWeights();
            break;

        case CmdToggleEngineeringDrawingEnhance: {
            DisplayModel* fixedDm = win->AsFixed();
            if (fixedDm) {
                EngineMupdfToggleCadEnhance(fixedDm->GetEngine());
                MainWindowRerender(win, true);
            }
            break;
        }

        case CmdTogglePreservePdfImages: {
            SetPreservePdfImagesInDarkMode(!GetPreservePdfImagesInDarkMode());
            UpdateDocumentColors();
            break;
        }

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

        case CmdToggleZoom:
            win->ToggleZoom();
            break;

        case CmdToggleCursorPosition:
            ToggleCursorPositionInDoc(win);
            break;

        case CmdToggleKeyboardLinkFollowing:
            ToggleKeyboardLinkFollowing(win);
            break;

        case CmdToggleLaserPointer:
            // the cursor itself is the feedback, so no notification
            ToggleLaserPointer(win);
            break;

        case CmdToggleHoverPreview:
            if (gSettings->citationHoverDelay < 0) {
                gSettings->citationHoverDelay = 300;
            } else {
                gSettings->citationHoverDelay = -1;
                for (MainWindow* w : gWindows) {
                    RefHoverHide(w->refHover, w->hwndCanvas);
                }
            }
            ScheduleSaveSettings();
            break;

        case CmdSelectTextViaKeyboard:
            ToggleSelectTextWithKeyboard(win);
            break;

        case CmdToggleTextSelecting:
            ToggleTextSelecting(win);
            break;

        case CmdPresentationBlackBackground:
            if (win->InPresentation()) {
                // toggle: pressing the key again restores the slide (so a
                // presenter remote bound to '.' can black out and back) (#2820)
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

        case CmdClose: {
            CloseCurrentTab(win, false /* quitIfLast */);
            break;
        }

        case CmdCloseCurrentDocument: {
            gDontSaveSettings = true;
            CloseCurrentTab(win, true /* quitIfLast */);
            gDontSaveSettings = false;
            ScheduleSaveSettings();
            break;
        }

        case CmdEditAnnotationText: {
            // the annotation under the cursor (context menu), else the selected one
            Annotation* annot = tab ? PointerAnnotation(tab, lp) : nullptr;
            if (!annot && tab) {
                annot = tab->selectedAnnotation;
            }
            if (!annot || annot->type == AnnotationType::Widget) {
                return 0;
            }
            // text is edited in Edit PDF, on the selected annotation: free
            // text in place, other annotations in the contents editor
            EnablePdfAnnotationsToolbar(win);
            SetSelectedAnnotation(tab, annot);
            if (annot->type == AnnotationType::FreeText && StartFreeTextInPlaceEdit(win, annot)) {
                return 0;
            }
            PostForWindow(win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
            return 0;
        }

        case CmdDeleteAnnotation: {
            if (!tab) {
                return 0;
            }
            // Ctrl+Delete always removes the annot under the cursor (or the
            // caret), even when the annotation list has a different selection.
            Annotation* annot = PointerAnnotation(tab, lp);
            if (!annot) {
                annot = tab->selectedAnnotation;
            }
            if (!annot) {
                return 0;
            }
            DeleteAnnotationAndUpdateUI(tab, annot);
            return 0;
        } break;

        case CmdDiscardChanges: {
            // revert to the on-disk version, discarding unsaved changes (same as
            // the tab context menu); makes it work from the command palette too
            if (tab && win->IsDocLoaded()) {
                ReloadDocument(win, false);
            }
            return 0;
        }

        case CmdSetTabColor: {
            // lp carries the WindowTab* when forwarded from the tab context menu
            // (Tabs.cpp); the command palette sends 0, so use the current tab
            WindowTab* colorTab = lp ? (WindowTab*)lp : tab;
            ShowSetTabColorDialog(win, colorTab);
            return 0;
        }

        case CmdInkEraser:
            if (win) {
                StartAnnotationPlacement(win, invokedCmdId);
            }
            return 0;

        case CmdInsertBlankPage:
            InsertBlankPageInTab(tab);
            return 0;

        case CmdRotatePdfPageLeft:
            RotatePageInTab(tab, -90);
            return 0;

        case CmdRotatePdfPageRight:
            RotatePageInTab(tab, 90);
            return 0;

        case CmdAnnotationHighlightBrush: {
            // The highlighter is a mode: every text selection finished while
            // it's on is highlighted (the placement commit), until Esc. Text
            // already selected when it's picked is highlighted right away.
            if (!win || !tab) {
                return 0;
            }
            if (isAnnotationPlacementCommit || tab->selectionOnPage) {
                AnnotCreateArgs args{annotType};
                SetAnnotCreateArgs(args, cmd);
                if (MakeAnnotationsFromSelection(tab, &args)) {
                    // not selected: that would take the next press, which is
                    // meant to select more text. A keyboard caret stays put.
                    if (!KeepCaretAfterMarkup(win)) {
                        StopSelectTextWithKeyboard(win);
                        DeleteOldSelectionInfo(win, true);
                    }
                    RefreshAnnotationLists(tab);
                    MainWindowRerender(win);
                    ToolbarUpdateStateForWindow(win, true);
                }
            }
            if (!isAnnotationPlacementCommit) {
                StartAnnotationPlacement(win, invokedCmdId);
            }
            return 0;
        }

        case CmdAddComment: {
            if (!win || !tab) {
                return 0;
            }
            if (!tab->selectionOnPage) {
                AddCommentToAnnotation(win, tab->selectedAnnotation);
                return 0;
            }
            AnnotCreateArgs args{AnnotationType::Highlight};
            SetCommentHighlightArgs(args, cmd);
            lastCreatedAnnot = MakeAnnotationsFromSelection(tab, &args);
        } break;

        case CmdCreateAnnotHighlight:
            [[fallthrough]];
        case CmdCreateAnnotSquiggly:
            [[fallthrough]];
        case CmdCreateAnnotStrikeOut:
            [[fallthrough]];
        case CmdCreateAnnotUnderline: {
            if (!win || !tab) {
                return 0;
            }
            AnnotCreateArgs args{annotType};
            SetAnnotCreateArgs(args, cmd);
            lastCreatedAnnot = MakeAnnotationsFromSelection(tab, &args);
        } break;

            // Note: duplicated in OnWindowContextMenu because slightly different handling
        case CmdCreateAnnotText:
            [[fallthrough]];
        case CmdCreateAnnotFreeText:
            [[fallthrough]];
        case CmdCreateAnnotStamp:
            [[fallthrough]];
        case CmdCreateAnnotCaret:
            [[fallthrough]];
        case CmdCreateAnnotSquare:
            [[fallthrough]];
        case CmdCreateAnnotLine:
            [[fallthrough]];
        case CmdCreateAnnotCircle:
            [[fallthrough]];
        case CmdCreateAnnotPolygon:
            [[fallthrough]];
        case CmdCreateAnnotPolyLine:
            [[fallthrough]];
        case CmdCreateAnnotInk:
            [[fallthrough]];
        case CmdCreateAnnotRedact:
            [[fallthrough]];
        case CmdCreateAnnotFileAttachment: {
            if (cmdId == CmdCreateAnnotRedact && !isAnnotationPlacementCommit) {
                if (win && tab) {
                    AnnotCreateArgs selArgs{annotType};
                    SetAnnotCreateArgs(selArgs, cmd);
                    lastCreatedAnnot = MakeAnnotationsFromSelection(tab, &selArgs);
                    if (lastCreatedAnnot) {
                        break;
                    }
                }
            }
            if (CommandUsesPlacementMode(cmdId) && !isAnnotationPlacementCommit && lp == 0) {
                StartAnnotationPlacement(win, invokedCmdId);
                return 0;
            }
            if (!win || !tab || !dm) {
                return 0;
            }
            EngineBase* engine = dm->GetEngine();
            if (!engine) {
                return 0;
            }
            if (!EngineSupportsAnnotations(engine)) {
                return 0;
            }
            Point pt;
            int pageNoUnderCursor = -1;
            PointF ptOnPage;
            PointF lineEndOnPage;
            AnnotCreateArgs args{annotType};
            SetAnnotCreateArgs(args, cmd);
            if (isAnnotationPlacementCommit) {
                if (!AnnotationPlacementFillCreate(win, annotType, pt, pageNoUnderCursor, ptOnPage, lineEndOnPage,
                                                   args)) {
                    return 0;
                }
            } else {
                pt = HwndGetCursorPos(win->hwndCanvas);
                if (lp != 0) {
                    // when sending from Menu.cpp mouse position is encoded as LPARAM
                    pt.x = GET_X_LPARAM(lp);
                    pt.y = GET_Y_LPARAM(lp);
                }
                pageNoUnderCursor = dm->GetPageNoByPoint(pt);
                if (pageNoUnderCursor < 0) {
                    if (!SetPointToVisiblePage(dm, pt, pageNoUnderCursor)) {
                        return 0;
                    }
                }
                ptOnPage = dm->CvtFromScreen(pt, pageNoUnderCursor);
            }
            lastCreatedAnnot = EngineMupdfCreateAnnotation(engine, pageNoUnderCursor, ptOnPage, &args);
        } break;

        case CmdInsertTextSnippet:
        case CmdInsertTextStamp: {
            // a free text box with the snippet's text, or a custom text stamp,
            // at the context menu point (lp) or else the cursor
            if (!win || !tab || !dm || !cmd) {
                return 0;
            }
            EngineBase* engine = dm->GetEngine();
            if (!engine || !EngineSupportsAnnotations(engine)) {
                return 0;
            }
            Point pt = HwndGetCursorPos(win->hwndCanvas);
            if (lp != 0) {
                pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            }
            int pageNo = dm->GetPageNoByPoint(pt);
            if (pageNo < 0 && !SetPointToVisiblePage(dm, pt, pageNo)) {
                return 0;
            }
            PointF ptOnPage = dm->CvtFromScreen(pt, pageNo);
            AnnotCreateArgs args;
            SetInsertTextCreateArgs(args, cmd);
            if (args.annotType == AnnotationType::FreeText) {
                SizeF sz = FreeTextPlacementPageSize(args);
                args.hasRect = true;
                args.rect = {ptOnPage.x, ptOnPage.y, sz.dx, sz.dy};
            }
            lastCreatedAnnot = EngineMupdfCreateAnnotation(engine, pageNo, ptOnPage, &args);
        } break;

        case CmdCreateAnnotImageFromClipboard: {
            Pixmap* image = GetClipboardImageAsPixmap();
            if (!image) {
                NotificationCreateArgs nargs;
                nargs.hwndParent = win ? win->hwndCanvas : nullptr;
                nargs.timeoutMs = 3000;
                nargs.msg = Tr("No image in the clipboard");
                ShowNotification(nargs);
                return 0;
            }
            lastCreatedAnnot = CreateImageStampAnnotation(win, tab, dm, image, lp);
            FreePixmap(image);
        } break;

        case CmdSignWithImage:
        case CmdInsertImage: {
            // File / document menu: pick a PNG (or other image) and stamp it on
            // the page — the Fill & Sign-style electronic signature (#1744).
            if (!win || !tab || !dm || !CanAccessDisk()) {
                return 0;
            }
            EngineBase* engine = dm->GetEngine();
            if (!engine || !EngineSupportsAnnotations(engine)) {
                return 0;
            }
            // Sign with Image stamps Annotations.SignatureImage without asking
            TempStr path{};
            Str sigPath = gSettings->annotations.signatureImage;
            if (cmdId == CmdSignWithImage && len(sigPath) > 0 && file::Exists(sigPath)) {
                path = str::DupTemp(sigPath);
            }
            if (len(path) == 0) {
                path = PickImageFilePathTemp(win->hwndFrame);
                // the dialog's message loop can reload or close the document
                if (!IsMainWindowValidAndNotClosing(win) || win->CurrentTab() != tab) {
                    return 0;
                }
                dm = win->AsFixed();
            }
            if (len(path) == 0 || !dm) {
                return 0;
            }
            Str data = file::ReadFile(path);
            Pixmap* image = PixmapFromData(data);
            str::Free(data);
            if (!image) {
                NotificationCreateArgs nargs;
                nargs.win = win;
                nargs.timeoutMs = 3000;
                nargs.msg = fmt(Tr("Couldn't load image '%s'").s, path::GetBaseNameTemp(path));
                ShowNotification(nargs);
                return 0;
            }
            lastCreatedAnnot = CreateImageStampAnnotation(win, tab, dm, image, lp);
            FreePixmap(image);
        } break;

        case CmdToggleLightDarkTheme:
            ToggleLightDarkTheme();
            ScheduleSaveSettings();
            break;

        case CmdToggleEditPDF:
            TogglePdfAnnotationsToolbar(win);
            break;

        case CmdToggleEditContent:
            ToggleContentEdit(win);
            break;

        case CmdFindAnnotation:
            // the list belongs with the annotation tools, so bring those up too
            EnablePdfAnnotationsToolbar(win);
            ToggleFloatingAnnotList(win);
            break;

        case CmdToggleInverseSearch:
            // https://github.com/sumatrapdfreader/sumatrapdf/issues/5289
            // allow to temporarily disable invoking tex inverse search
            // with left mouse click
            gDisableInteractiveInverseSearch = !gDisableInteractiveInverseSearch;
            break;

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
    if (!lastCreatedAnnot) {
        return 0;
    }
    bool openEdit = addComment || GetCommandBoolArg(cmd, kCmdArgOpenEdit, false);
    // CmdCreateAnnot* turns on Edit PDF only when the command has `openedit`
    // (Shift+A / Shift+U). Paste and insert-image still enter the mode.
    bool enterEditPdf = true;
    if (cmdId >= CmdCreateAnnotFirst && cmdId <= CmdCreateAnnotLast) {
        enterEditPdf = openEdit;
    }
    if (enterEditPdf) {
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
    // Drop the cached page bitmap. SetSelectedAnnotation only ScheduleRepaint
    // (selection handles); without this the new annot is invisible until a
    // later click re-selects it and forces a re-render (issue #6037).
    MainWindowRerender(win);
    ToolbarUpdateStateForWindow(win, true);

    // in Edit PDF a new annotation is selected, so it can be moved, resized, or
    // edited from the property row; outside it selection is only a blue border
    if (win->pdfAnnotationsToolbarEnabled) {
        SetSelectedAnnotation(tab, lastCreatedAnnot);
    }
    // a new free text annotation is a box of placeholder text: put the caret
    // in it rather than make the user find it again. Not for a paste, which
    // brings the text it was copied from.
    if (cmdId == CmdCreateAnnotFreeText && lastCreatedAnnot->type == AnnotationType::FreeText) {
        StartFreeTextInPlaceEdit(win, lastCreatedAnnot);
    } else if (addComment) {
        PostCommentEdit(win, !editPdfWasOn);
    } else if (openEdit) {
        // in fullscreen too: Contents used to never open there (issue #6111)
        PostForWindow(win, StartSelectedAnnotContentsEdit, "StartAnnotContentsEdit");
    }
    return 0;
}

// minimum size of the window
constexpr LONG kWinMinDx = 500;
constexpr LONG kWinMinDy = 320;

static LRESULT OnFrameGetMinMaxInfo(HWND hwnd, MINMAXINFO* info) {
    // limit windows min width to prevent render loop when siderbar is too big
    info->ptMinTrackSize.x = kWinMinDx - kSidebarMinDx + gSettings->sidebarDx;
    info->ptMinTrackSize.y = kWinMinDy;
    // Stripping WS_CAPTION for Win11 Mica makes DefWindowProc maximize over the
    // full monitor (including the Windows taskbar), leaving an unpainted white
    // non-client strip below WM_NCCALCSIZE's rcWork. Constrain max size to rcWork.
    MainWindow* win = FindMainWindowByHwnd(hwnd);
    if (win && !win->IsFullScreenOrPresentation() &&
        ((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_CAPTION) == 0 || FrameShowsMica(win))) {
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (monitor && GetMonitorInfoW(monitor, &mi)) {
            info->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
            info->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
            info->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
            info->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            if (mi.rcWork.bottom == mi.rcMonitor.bottom && HasBottomAutoHideTaskbar(monitor, mi.rcMonitor)) {
                info->ptMaxSize.y -= 1;
            }
        }
    }
    return 0;
}

// --- Caption code (moved from Caption.cpp) ---

constexpr const WCHAR* kUndocumentedMenuClassName = L"#32768";
constexpr int kDoNotReopenMenuTimerID = 1;
constexpr int kDoNotReopenMenuDelayInMs = 1;
constexpr int kCbsInactive = 5;
constexpr int kNonClientBand = 1;

static HMENU GetUpdatedSystemMenu(HWND hwnd, bool changeDefaultItem) {
    HMENU menu = GetSystemMenu(hwnd, FALSE);
    HwndSetWindowStyle(hwnd, WS_VISIBLE, false);

    bool maximized = IsZoomed(hwnd);
    EnableMenuItem(menu, SC_SIZE, maximized ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(menu, SC_MOVE, maximized ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(menu, SC_MINIMIZE, MF_ENABLED);
    EnableMenuItem(menu, SC_MAXIMIZE, maximized ? MF_GRAYED : MF_ENABLED);
    EnableMenuItem(menu, SC_CLOSE, MF_ENABLED);
    EnableMenuItem(menu, SC_RESTORE, maximized ? MF_ENABLED : MF_GRAYED);
    if (changeDefaultItem) {
        SetMenuDefaultItem(menu, maximized ? SC_RESTORE : SC_MAXIMIZE, FALSE);
    } else {
        SetMenuDefaultItem(menu, SC_CLOSE, FALSE);
    }

    HwndSetWindowStyle(hwnd, WS_VISIBLE, true);
    return menu;
}

static void TrackCaptionPopupMenu(MainWindow* win, HMENU menu, Rect btnRect) {
    Rect rs = HwndMapLtrClientRectToScreen(win->hwndFrame, btnRect);
    TPMPARAMS tpm{};
    tpm.cbSize = sizeof(TPMPARAMS);
    tpm.rcExclude = ToRECT(rs);

    uint flags = TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL;
    int x = rs.x;
    int y = rs.y + rs.dy;
    if (IsUIRtl()) {
        x = rs.x + rs.dx;
        flags = TPM_RIGHTALIGN | TPM_TOPALIGN | TPM_VERTICAL | TPM_LAYOUTRTL;
    }
    TrackPopupMenuEx(menu, flags, x, y, win->hwndFrame, &tpm);
}

void OpenSystemMenu(MainWindow* win) {
    Rect r = win->captionBtn[CB_SYSTEM_MENU].rect;
    HMENU systemMenu = GetUpdatedSystemMenu(win->hwndFrame, false);
    TrackCaptionPopupMenu(win, systemMenu, r);
}

static int CaptionButtonAt(MainWindow* win, Point pt) {
    if (!gSettings->showCaption && !win->captionOverlayShown) {
        return -1;
    }
    UnmirrorRtl(win->hwndFrame, pt);
    for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
        if (win->captionBtn[i].visible && win->captionBtn[i].rect.Contains(pt)) {
            return i;
        }
    }
    return -1;
}

static void RepaintButton(HWND hwnd, int btnIdx, MainWindow* win) {
    if (win->captionOverlayShown) {
        HwndInvalidate(win->hwndCaptionOverlay);
    }
    HwndInvalidate(hwnd);
}

static void ClearCaptionHover(MainWindow* win) {
    // Keep the press until button-up or capture loss. The frame still owns capture when the overlay gets mouse-leave.
    for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
        if (win->captionBtn[i].highlighted) {
            win->captionBtn[i].highlighted = false;
            RepaintButton(win->hwndFrame, i, win);
        }
    }
}

static void MenuBarAsPopupMenu(MainWindow* win, Rect btnRect) {
    int count = GetMenuItemCount(win->menu);
    if (count <= 0) {
        return;
    }
    HMENU popup = CreatePopupMenu();

    MENUITEMINFO mii{};
    mii.cbSize = sizeof(MENUITEMINFO);
    mii.fMask = MIIM_SUBMENU | MIIM_STRING;
    for (int i = 0; i < count; i++) {
        mii.dwTypeData = nullptr;
        GetMenuItemInfo(win->menu, i, TRUE, &mii);
        if (!mii.hSubMenu || !mii.cch) {
            continue;
        }
        mii.cch++;
        WCHAR* subMenuName = AllocArrayTemp<WCHAR>((int)mii.cch);
        mii.dwTypeData = subMenuName;
        GetMenuItemInfo(win->menu, i, TRUE, &mii);
        AppendMenuW(popup, MF_POPUP | MF_STRING, (UINT_PTR)mii.hSubMenu, subMenuName);
    }
    TrackCaptionPopupMenu(win, popup, btnRect);

    while (count > 0) {
        --count;
        RemoveMenu(popup, count, MF_BYPOSITION);
    }
    DestroyMenu(popup);
}

static void HandleCaptionClick(MainWindow* win, int btnIdx) {
    switch (btnIdx) {
        case CB_MINIMIZE:
            PostMessageW(win->hwndFrame, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            break;
        case CB_MAXIMIZE:
            PostMessageW(win->hwndFrame, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
            break;
        case CB_RESTORE:
            PostMessageW(win->hwndFrame, WM_SYSCOMMAND, SC_RESTORE, 0);
            break;
        case CB_CLOSE:
            PostMessageW(win->hwndFrame, WM_SYSCOMMAND, SC_CLOSE, 0);
            break;
        case CB_MENU:
            if (!KillTimer(win->hwndFrame, kDoNotReopenMenuTimerID) && !win->isMenuOpen) {
                Rect r = win->captionBtn[CB_MENU].rect;
                win->isMenuOpen = true;
                RepaintButton(win->hwndFrame, CB_MENU, win);
                MenuBarAsPopupMenu(win, r);
                win->isMenuOpen = false;
                RepaintButton(win->hwndFrame, CB_MENU, win);
                SetTimer(win->hwndFrame, kDoNotReopenMenuTimerID, kDoNotReopenMenuDelayInMs, nullptr);
            }
            HwndSetFocus(win->hwndFrame);
            break;
        case CB_SYSTEM_MENU:
            OpenSystemMenu(win);
            break;
    }
}

void RelayoutCaption(MainWindow* win) {
    if (!win->captionLayout || !win->tabsInTitlebar) {
        return;
    }
    if (!gSettings->showCaption && !win->captionOverlayShown) {
        return;
    }
    DpiSetFromHwnd(win->hwndFrame);
    SyncCaptionLayout(win);
    Rect rc = win->captionRect;
    if (rc.IsEmpty()) {
        return;
    }
    bool twoRow = IsShowingMenuBarRebar(win);
    bool hasFileTabs = WinHasFileTabs(win);
    DeferWinPosHelper dh;
    BindSlot(win->capMenuSlot, win->hwndMenuReBar, &dh, twoRow);
    BindSlot(win->capTabsRow1, win->tabsCtrl ? win->tabsCtrl->hwnd : nullptr, &dh, !twoRow);
    BindSlot(win->capTabsRow2, win->tabsCtrl ? win->tabsCtrl->hwnd : nullptr, &dh, twoRow && hasFileTabs);
    int dy = win->captionLayout->MinIntrinsicHeight(rc.dx);
    if (dy <= 0) {
        dy = rc.dy;
    }
    win->captionLayout->Layout(Tight({rc.dx, dy}));
    win->captionLayout->SetBounds({rc.x, rc.y, rc.dx, dy});
    win->captionRect = {rc.x, rc.y, rc.dx, dy};
    BindSlot(win->capMenuSlot, nullptr, nullptr, false);
    BindSlot(win->capTabsRow1, nullptr, nullptr, false);
    BindSlot(win->capTabsRow2, nullptr, nullptr, false);
    dh.End();
    UpdateTabWidth(win);
}

enum class CaptionSysButtonKind {
    Minimize,
    Maximize,
    Restore,
    Close,
};

// Segoe Fluent Icons (U+E921, U+E922, U+E923, U+E8BB) outline data extracted once
// from SegoeIcons.ttf at 2048 em units. Rendered with GDI+ so caption buttons
// match Win11 rounded style without relying on the system font.

constexpr float kCaptionGlyphEm = 2048.0f;

struct PathBuilder {
    Gdiplus::GraphicsPath* path = nullptr;
    float cx = 0;
    float cy = 0;

    void MoveTo(float x, float y) {
        ReportIf(!path);
        path->StartFigure();
        cx = x;
        cy = y;
    }

    void LineTo(float x, float y) {
        ReportIf(!path);
        path->AddLine(cx, cy, x, y);
        cx = x;
        cy = y;
    }

    void CurveTo(float x1, float y1, float x2, float y2, float x3, float y3) {
        ReportIf(!path);
        path->AddBezier(cx, cy, x1, y1, x2, y2, x3, y3);
        cx = x3;
        cy = y3;
    }

    void ClosePath() {
        ReportIf(!path);
        path->CloseFigure();
    }
};

static void BuildMinimizePath(Gdiplus::GraphicsPath* path) {
    PathBuilder b{path};
    b.MoveTo(102, 1024);
    b.CurveTo(88, 1024, 74.8333f, 1026.67f, 62.5f, 1032);
    b.CurveTo(50.1667f, 1037.33f, 39.3333f, 1044.67f, 30, 1054);
    b.CurveTo(20.6667f, 1063.33f, 13.3333f, 1074.17f, 8, 1086.5f);
    b.CurveTo(2.66667f, 1098.83f, 0, 1112, 0, 1126);
    b.CurveTo(0, 1140, 2.66667f, 1153.17f, 8, 1165.5f);
    b.CurveTo(13.3333f, 1177.83f, 20.6667f, 1188.83f, 30, 1198.5f);
    b.CurveTo(39.3333f, 1208.17f, 50.1667f, 1215.67f, 62.5f, 1221);
    b.CurveTo(74.8333f, 1226.33f, 88, 1229, 102, 1229);
    b.LineTo(1946, 1229);
    b.CurveTo(1960, 1229, 1973.17f, 1226.33f, 1985.5f, 1221);
    b.CurveTo(1997.83f, 1215.67f, 2008.67f, 1208.17f, 2018, 1198.5f);
    b.CurveTo(2027.33f, 1188.83f, 2034.67f, 1177.83f, 2040, 1165.5f);
    b.CurveTo(2045.33f, 1153.17f, 2048, 1140, 2048, 1126);
    b.CurveTo(2048, 1112, 2045.33f, 1098.83f, 2040, 1086.5f);
    b.CurveTo(2034.67f, 1074.17f, 2027.33f, 1063.33f, 2018, 1054);
    b.CurveTo(2008.67f, 1044.67f, 1997.83f, 1037.33f, 1985.5f, 1032);
    b.CurveTo(1973.17f, 1026.67f, 1960, 1024, 1946, 1024);
    b.ClosePath();
}

static void BuildMaximizePath(Gdiplus::GraphicsPath* path) {
    PathBuilder b{path};
    b.MoveTo(302, 0);
    b.CurveTo(262, 0, 223.667f, 8.16667f, 187, 24.5f);
    b.CurveTo(150.333f, 40.8333f, 118.167f, 62.8333f, 90.5f, 90.5f);
    b.CurveTo(62.8333f, 118.167f, 40.8333f, 150.333f, 24.5f, 187);
    b.CurveTo(8.16667f, 223.667f, 0, 262, 0, 302);
    b.LineTo(0, 1746);
    b.CurveTo(0, 1786, 8.16667f, 1824.33f, 24.5f, 1861);
    b.CurveTo(40.8333f, 1897.67f, 62.8333f, 1929.83f, 90.5f, 1957.5f);
    b.CurveTo(118.167f, 1985.17f, 150.333f, 2007.17f, 187, 2023.5f);
    b.CurveTo(223.667f, 2039.83f, 262, 2048, 302, 2048);
    b.LineTo(1746, 2048);
    b.CurveTo(1786, 2048, 1824.33f, 2039.83f, 1861, 2023.5f);
    b.CurveTo(1897.67f, 2007.17f, 1929.83f, 1985.17f, 1957.5f, 1957.5f);
    b.CurveTo(1985.17f, 1929.83f, 2007.17f, 1897.67f, 2023.5f, 1861);
    b.CurveTo(2039.83f, 1824.33f, 2048, 1786, 2048, 1746);
    b.LineTo(2048, 302);
    b.CurveTo(2048, 262, 2039.83f, 223.667f, 2023.5f, 187);
    b.CurveTo(2007.17f, 150.333f, 1985.17f, 118.167f, 1957.5f, 90.5f);
    b.CurveTo(1929.83f, 62.8333f, 1897.67f, 40.8333f, 1861, 24.5f);
    b.CurveTo(1824.33f, 8.16667f, 1786, 0, 1746, 0);
    b.ClosePath();
    b.MoveTo(1741, 205);
    b.CurveTo(1755, 205, 1768.17f, 207.667f, 1780.5f, 213);
    b.CurveTo(1792.83f, 218.333f, 1803.67f, 225.667f, 1813, 235);
    b.CurveTo(1822.33f, 244.333f, 1829.67f, 255.167f, 1835, 267.5f);
    b.CurveTo(1840.33f, 279.833f, 1843, 293, 1843, 307);
    b.LineTo(1843, 1741);
    b.CurveTo(1843, 1755, 1840.33f, 1768.17f, 1835, 1780.5f);
    b.CurveTo(1829.67f, 1792.83f, 1822.33f, 1803.67f, 1813, 1813);
    b.CurveTo(1803.67f, 1822.33f, 1792.83f, 1829.67f, 1780.5f, 1835);
    b.CurveTo(1768.17f, 1840.33f, 1755, 1843, 1741, 1843);
    b.LineTo(307, 1843);
    b.CurveTo(293, 1843, 279.833f, 1840.33f, 267.5f, 1835);
    b.CurveTo(255.167f, 1829.67f, 244.333f, 1822.33f, 235, 1813);
    b.CurveTo(225.667f, 1803.67f, 218.333f, 1792.83f, 213, 1780.5f);
    b.CurveTo(207.667f, 1768.17f, 205, 1755, 205, 1741);
    b.LineTo(205, 307);
    b.CurveTo(205, 293, 207.667f, 279.833f, 213, 267.5f);
    b.CurveTo(218.333f, 255.167f, 225.667f, 244.333f, 235, 235);
    b.CurveTo(244.333f, 225.667f, 255.167f, 218.333f, 267.5f, 213);
    b.CurveTo(279.833f, 207.667f, 293, 205, 307, 205);
    b.ClosePath();
}

static void BuildRestorePath(Gdiplus::GraphicsPath* path) {
    PathBuilder b{path};
    b.MoveTo(1843, 1441);
    b.CurveTo(1843, 1496.33f, 1832, 1548.5f, 1810, 1597.5f);
    b.CurveTo(1788, 1646.5f, 1758.17f, 1689.17f, 1720.5f, 1725.5f);
    b.CurveTo(1682.83f, 1761.83f, 1639.17f, 1790.5f, 1589.5f, 1811.5f);
    b.CurveTo(1539.83f, 1832.5f, 1487.67f, 1843, 1433, 1843);
    b.LineTo(427, 1843);
    b.CurveTo(437.667f, 1873.67f, 452.667f, 1901.67f, 472, 1927);
    b.CurveTo(491.333f, 1952.33f, 513.667f, 1974, 539, 1992);
    b.CurveTo(564.333f, 2010, 592.167f, 2023.83f, 622.5f, 2033.5f);
    b.CurveTo(652.833f, 2043.17f, 684.333f, 2048, 717, 2048);
    b.LineTo(1433, 2048);
    b.CurveTo(1517.67f, 2048, 1597.33f, 2031.83f, 1672, 1999.5f);
    b.CurveTo(1746.67f, 1967.17f, 1811.83f, 1923.33f, 1867.5f, 1868);
    b.CurveTo(1923.17f, 1812.67f, 1967.17f, 1747.67f, 1999.5f, 1673);
    b.CurveTo(2031.83f, 1598.33f, 2048, 1518.67f, 2048, 1434);
    b.LineTo(2048, 717);
    b.CurveTo(2048, 684.333f, 2043.17f, 652.833f, 2033.5f, 622.5f);
    b.CurveTo(2023.83f, 592.167f, 2010, 564.333f, 1992, 539);
    b.CurveTo(1974, 513.667f, 1952.33f, 491.333f, 1927, 472);
    b.CurveTo(1901.67f, 452.667f, 1873.67f, 437.667f, 1843, 427);
    b.ClosePath();
    b.MoveTo(302, 0);
    b.CurveTo(262, 0, 223.667f, 8.16667f, 187, 24.5f);
    b.CurveTo(150.333f, 40.8333f, 118.167f, 62.8333f, 90.5f, 90.5f);
    b.CurveTo(62.8333f, 118.167f, 40.8333f, 150.333f, 24.5f, 187);
    b.CurveTo(8.16667f, 223.667f, 0, 262, 0, 302);
    b.LineTo(0, 1336);
    b.CurveTo(0, 1376.67f, 8.16667f, 1415.17f, 24.5f, 1451.5f);
    b.CurveTo(40.8333f, 1487.83f, 62.8333f, 1519.83f, 90.5f, 1547.5f);
    b.CurveTo(118.167f, 1575.17f, 150.167f, 1597.17f, 186.5f, 1613.5f);
    b.CurveTo(222.833f, 1629.83f, 261.333f, 1638, 302, 1638);
    b.LineTo(1336, 1638);
    b.CurveTo(1376.67f, 1638, 1415.33f, 1629.83f, 1452, 1613.5f);
    b.CurveTo(1488.67f, 1597.17f, 1520.67f, 1575.33f, 1548, 1548);
    b.CurveTo(1575.33f, 1520.67f, 1597.17f, 1488.67f, 1613.5f, 1452);
    b.CurveTo(1629.83f, 1415.33f, 1638, 1376.67f, 1638, 1336);
    b.LineTo(1638, 302);
    b.CurveTo(1638, 261.333f, 1629.83f, 222.833f, 1613.5f, 186.5f);
    b.CurveTo(1597.17f, 150.167f, 1575.17f, 118.167f, 1547.5f, 90.5f);
    b.CurveTo(1519.83f, 62.8333f, 1487.83f, 40.8333f, 1451.5f, 24.5f);
    b.CurveTo(1415.17f, 8.16667f, 1376.67f, 0, 1336, 0);
    b.ClosePath();
    b.MoveTo(1331, 205);
    b.CurveTo(1345, 205, 1358.17f, 207.667f, 1370.5f, 213);
    b.CurveTo(1382.83f, 218.333f, 1393.83f, 225.667f, 1403.5f, 235);
    b.CurveTo(1413.17f, 244.333f, 1420.67f, 255.167f, 1426, 267.5f);
    b.CurveTo(1431.33f, 279.833f, 1434, 293, 1434, 307);
    b.LineTo(1434, 1331);
    b.CurveTo(1434, 1345, 1431.33f, 1358.33f, 1426, 1371);
    b.CurveTo(1420.67f, 1383.67f, 1413.33f, 1394.67f, 1404, 1404);
    b.CurveTo(1394.67f, 1413.33f, 1383.67f, 1420.67f, 1371, 1426);
    b.CurveTo(1358.33f, 1431.33f, 1345, 1434, 1331, 1434);
    b.LineTo(307, 1434);
    b.CurveTo(293, 1434, 279.833f, 1431.33f, 267.5f, 1426);
    b.CurveTo(255.167f, 1420.67f, 244.333f, 1413.17f, 235, 1403.5f);
    b.CurveTo(225.667f, 1393.83f, 218.333f, 1382.83f, 213, 1370.5f);
    b.CurveTo(207.667f, 1358.17f, 205, 1345, 205, 1331);
    b.LineTo(205, 307);
    b.CurveTo(205, 293, 207.667f, 279.833f, 213, 267.5f);
    b.CurveTo(218.333f, 255.167f, 225.667f, 244.333f, 235, 235);
    b.CurveTo(244.333f, 225.667f, 255.167f, 218.333f, 267.5f, 213);
    b.CurveTo(279.833f, 207.667f, 293, 205, 307, 205);
    b.ClosePath();
}

static void BuildClosePath(Gdiplus::GraphicsPath* path) {
    PathBuilder b{path};
    b.MoveTo(1024, 879);
    b.LineTo(175, 30);
    b.CurveTo(155, 10, 131, 0, 103, 0);
    b.CurveTo(73.6667f, 0, 49.1667f, 9.83333f, 29.5f, 29.5f);
    b.CurveTo(9.83333f, 49.1667f, 0, 73.6667f, 0, 103);
    b.CurveTo(0, 131, 10, 155, 30, 175);
    b.LineTo(879, 1024);
    b.LineTo(30, 1873);
    b.CurveTo(10, 1893, 0, 1917.33f, 0, 1946);
    b.CurveTo(0, 1960, 2.66667f, 1973.33f, 8, 1986);
    b.CurveTo(13.3333f, 1998.67f, 20.6667f, 2009.5f, 30, 2018.5f);
    b.CurveTo(39.3333f, 2027.5f, 50.3333f, 2034.67f, 63, 2040);
    b.CurveTo(75.6667f, 2045.33f, 89, 2048, 103, 2048);
    b.CurveTo(131, 2048, 155, 2038, 175, 2018);
    b.LineTo(1024, 1169);
    b.LineTo(1873, 2018);
    b.CurveTo(1893, 2038, 1917.33f, 2048, 1946, 2048);
    b.CurveTo(1960, 2048, 1973.17f, 2045.33f, 1985.5f, 2040);
    b.CurveTo(1997.83f, 2034.67f, 2008.67f, 2027.33f, 2018, 2018);
    b.CurveTo(2027.33f, 2008.67f, 2034.67f, 1997.83f, 2040, 1985.5f);
    b.CurveTo(2045.33f, 1973.17f, 2048, 1960, 2048, 1946);
    b.CurveTo(2048, 1917.33f, 2038, 1893, 2018, 1873);
    b.LineTo(1169, 1024);
    b.LineTo(2018, 175);
    b.CurveTo(2038, 155, 2048, 131, 2048, 103);
    b.CurveTo(2048, 89, 2045.33f, 75.6667f, 2040, 63);
    b.CurveTo(2034.67f, 50.3333f, 2027.5f, 39.3333f, 2018.5f, 30);
    b.CurveTo(2009.5f, 20.6667f, 1998.67f, 13.3333f, 1986, 8);
    b.CurveTo(1973.33f, 2.66667f, 1960, 0, 1946, 0);
    b.CurveTo(1917.33f, 0, 1893, 10, 1873, 30);
    b.ClosePath();
}

static void BuildCaptionSysButtonPath(CaptionSysButtonKind kind, Gdiplus::GraphicsPath* path) {
    switch (kind) {
        case CaptionSysButtonKind::Minimize:
            BuildMinimizePath(path);
            break;
        case CaptionSysButtonKind::Maximize:
            BuildMaximizePath(path);
            break;
        case CaptionSysButtonKind::Restore:
            BuildRestorePath(path);
            break;
        case CaptionSysButtonKind::Close:
            BuildClosePath(path);
            break;
    }
}

static void DrawCaptionSysButtonGlyph(HDC hdc, CaptionSysButtonKind kind, Rect rc, Color iconCol, int iconPx) {
    if (iconPx < 1) {
        return;
    }
    int left = rc.x + (rc.dx - iconPx) / 2;
    int top = rc.y + (rc.dy - iconPx) / 2;
    if (iconPx % kCaptionGlyphDip == 0 &&
        (kind == CaptionSysButtonKind::Minimize || kind == CaptionSysButtonKind::Maximize)) {
        int stroke = iconPx / kCaptionGlyphDip;
        if (kind == CaptionSysButtonKind::Minimize) {
            HdcFillRect(hdc, {left, top + (iconPx - stroke) / 2, iconPx, stroke}, iconCol);
        } else {
            HdcFillRect(hdc, {left, top, iconPx, stroke}, iconCol);
            HdcFillRect(hdc, {left, top + iconPx - stroke, iconPx, stroke}, iconCol);
            HdcFillRect(hdc, {left, top + stroke, stroke, iconPx - 2 * stroke}, iconCol);
            HdcFillRect(hdc, {left + iconPx - stroke, top + stroke, stroke, iconPx - 2 * stroke}, iconCol);
        }
        return;
    }

    Gdiplus::GraphicsPath path(Gdiplus::FillModeAlternate);
    BuildCaptionSysButtonPath(kind, &path);

    float scale = (float)iconPx / kCaptionGlyphEm;
    Gdiplus::Matrix m;
    m.Translate((float)left, (float)(top + iconPx));
    m.Scale(scale, -scale);
    path.Transform(&m);

    Gdiplus::Graphics gfx(hdc);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::SolidBrush br(Gdiplus::Color(GetRValue(iconCol), GetGValue(iconCol), GetBValue(iconCol)));
    gfx.FillPath(&br, &path);
}

static void DrawCaptionButton(MainWindow* win, HDC hdc, ButtonInfo* bi) {
    int button = bi->id;
    if (!bi->visible) {
        return;
    }
    Rect rButton = bi->rect;
    Rect rc = rButton;

    bool isSysButton = (button == CB_MINIMIZE || button == CB_MAXIMIZE || button == CB_RESTORE || button == CB_CLOSE);

    int stateId;
    if (bi->highlighted) {
        stateId = bi->pressed ? CBS_PUSHED : CBS_HOT;
    } else if (bi->inactive) {
        stateId = kCbsInactive;
    } else {
        stateId = CBS_NORMAL;
    }

    Graphics gfx(hdc);
    gfx.SetSmoothingMode(Gdiplus::SmoothingModeNone);

    if (isSysButton) {
        Color bgc = ThemeControlBackgroundColor();
        SolidBrush bgBrNormal(GdiRgbFromColor(bgc));
        gfx.FillRectangle(&bgBrNormal, rButton.x, rButton.y, rButton.dx, rButton.dy);

        bool isClose = (button == CB_CLOSE);
        bool isHot = (stateId == CBS_HOT);
        bool isPushed = (stateId == CBS_PUSHED);
        bool isInactive = (stateId == kCbsInactive);

        if (isHot || isPushed) {
            Gdiplus::Color bgCol;
            if (isClose) {
                bgCol = isPushed ? Gdiplus::Color(200, 196, 43, 28) : Gdiplus::Color(255, 196, 43, 28);
            } else if (ThemeIsWin11()) {
                Color fill = isPushed ? Win11ListPressedColor(bgc) : Win11ListHoverColor(bgc);
                bgCol = GdiRgbFromColor(fill);
            } else {
                Color hotBg = isPushed ? AccentColor(bgc, 40) : AccentColor(bgc, 20);
                bgCol = GdiRgbFromColor(hotBg);
            }
            SolidBrush bgBr(bgCol);
            int x = rButton.x;
            int y = rButton.y;
            int w = rButton.dx;
            int h = rButton.dy;
            // Windows 11 themes: extend flush to the outer edge like stock Windows
            // apps; DWM draws the rounded corner/border outside.
            if (!ThemeIsWin11()) {
                // classic: leave the frame-border pixel visible at the outer top
                // corner; only the outer edge borders the frame
                if (isClose && !IsZoomed(win->hwndFrame)) {
                    if (IsUIRtl()) {
                        x += kFrameBorderSize;
                        w -= kFrameBorderSize;
                    } else {
                        w -= kFrameBorderSize;
                    }
                }
            } else if (!IsZoomed(win->hwndFrame) && !win->IsFullScreenOrPresentation()) {
                h += y;
                y = 0;
                if (isClose) {
                    if (IsUIRtl()) {
                        w += x;
                        x = 0;
                    } else {
                        w = std::max(w, HwndClientRect(win->hwndFrame).dx - x);
                    }
                }
            }
            gfx.FillRectangle(&bgBr, x, y, w, h);
        }

        Color iconCol;
        if (isInactive) {
            if (ThemeIsWin11()) {
                iconCol = BlendOver(ThemeWindowTextColor(), bgc, IsLightColor(bgc) ? 0x72 : 0x8b);
            } else {
                iconCol = MkRgb(153, 153, 153);
            }
        } else if (isClose && (isHot || isPushed)) {
            iconCol = (ThemeIsWin11() && isPushed) ? BlendOver(kColWhite, MkRgb(196, 43, 28), 0xb3) : kColWhite;
        } else {
            iconCol = ThemeWindowTextColor();
        }

        // Windows 11 style caption glyphs (Segoe Fluent Icons outlines)
        CaptionSysButtonKind kind = CaptionSysButtonKind::Close;
        switch (button) {
            case CB_MINIMIZE:
                kind = CaptionSysButtonKind::Minimize;
                break;
            case CB_MAXIMIZE:
                kind = CaptionSysButtonKind::Maximize;
                break;
            case CB_RESTORE:
                kind = CaptionSysButtonKind::Restore;
                break;
        }
        int iconPx = DpiScale(kCaptionGlyphDip);
        DrawCaptionSysButtonGlyph(hdc, kind, rc, iconCol, iconPx);
    } else if (button == CB_MENU) {
        Color bgc = ThemeControlBackgroundColor();
        SolidBrush bgBrMenu(GdiRgbFromColor(bgc));
        gfx.FillRectangle(&bgBrMenu, rButton.x, rButton.y, rButton.dx, rButton.dy);

        if (win->isMenuOpen) {
            stateId = CBS_PUSHED;
        }
        if (ThemeIsWin11()) {
            bool isHot = (stateId == CBS_HOT);
            bool isPushed = (stateId == CBS_PUSHED);
            bool isInactive = (stateId == kCbsInactive);
            if (isHot || isPushed) {
                Color fill = isPushed ? Win11ListPressedColor(bgc) : Win11ListHoverColor(bgc);
                Rect hr = rButton;
                int inset = DpiScale(4);
                hr.SubLR(inset, inset);
                hr.SubTB(inset, inset);
                if (!hr.IsEmpty()) {
                    GfxHdc g(hdc);
                    g.FillRoundedRect(hr, DpiScale(4), fill);
                }
            }
            Color c = ThemeWindowTextColor();
            if (isInactive) {
                c = BlendOver(c, bgc, IsLightColor(bgc) ? 0x72 : 0x8b);
            }
            // Segoe Fluent's GlobalNavigationButton: three thin 16 DIP bars,
            // like the other glyphs in the row
            int t = std::max(1, DpiScale(1));
            int half = DpiScale(8);
            int gap = DpiScale(5);
            int cx = rButton.x + (rButton.dx / 2);
            int cy = rButton.y + (rButton.dy / 2);
            for (int i = -1; i <= 1; i++) {
                HdcFillRect(hdc, {cx - half, cy + (i * gap) - (t / 2), 2 * half, t}, c);
            }
            return;
        }
        u8 buttonRGB = 1;
        if (CBS_PUSHED == stateId) {
            buttonRGB = 0;
        } else if (CBS_HOT == stateId) {
            buttonRGB = 255;
        }

        if (buttonRGB != 1) {
            if (GetLightness(ThemeWindowTextColor()) > GetLightness(bgc)) {
                buttonRGB ^= 0xff;
            }
            u8 buttonAlpha = u8((255 - abs((int)GetLightness(bgc) - buttonRGB)) / 2);
            SolidBrush br(Gdiplus::Color(buttonAlpha, buttonRGB, buttonRGB, buttonRGB));
            gfx.FillRectangle(&br, rc.x, rc.y, rc.dx, rc.dy);
        }
        Color c = ThemeWindowTextColor();
        u8 r, g, b;
        UnpackColor(c, r, g, b);
        float width = floorf((float)rc.dy / 8.0f);
        Pen p(Gdiplus::Color(r, g, b), width);
        rc.Inflate(-(int)lroundf((float)rc.dx * 0.2f), -(int)lroundf((float)rc.dy * 0.3f));
        for (int i = 0; i < 3; i++) {
            gfx.DrawLine(&p, rc.x, rc.y + (i * rc.dy / 2), rc.x + rc.dx, rc.y + (i * rc.dy / 2));
        }
    } else if (button == CB_SYSTEM_MENU) {
        SolidBrush bgBrSys(GdiRgbFromColor(ThemeControlBackgroundColor()));
        gfx.FillRectangle(&bgBrSys, rButton.x, rButton.y, rButton.dx, rButton.dy);
        int xIcon = DpiGetSystemMetrics(SM_CXSMICON);
        int yIcon = DpiGetSystemMetrics(SM_CYSMICON);
        HICON hIcon = (HICON)GetClassLongPtr(win->hwndFrame, GCLP_HICONSM);
        int x = rButton.x + ((rButton.dx - xIcon) / 2);
        int y = rButton.y + ((rButton.dy - yIcon) / 2);
        DrawIconEx(hdc, x, y, hIcon, xIcon, yIcon, 0, nullptr, DI_NORMAL);
    }
}

// DWM draws the frame border in the non-client area we keep on the sides and
// at the bottom. Windows 10 has none along the top, where any non-client area
// makes it draw a whole native caption (#6608), so we paint that edge in the
// client row RelayoutFrame leaves free. Windows 11 draws its border by itself.
// The colors are those of Windows 10's DWM, as worked out by Chromium.
constexpr Color kDwmBorderNeutral = MkGray(0xd9);
constexpr Color kDwmBorderActive = MkGray(0x26);
constexpr u8 kDwmBorderActiveAlpha = 0xa8;
constexpr Color kDwmBorderInactive = MkGray(0x55);
constexpr u8 kDwmBorderInactiveAlpha = 0x80;
constexpr DWORD kDwmColorBalanceMax = 100;
constexpr DWORD kDwmColorBalanceDefault = 80;

// tests paint the edge on any Windows
static bool gForceFrameTopEdge = false;

static bool FrameDrawsTopEdge(MainWindow* win) {
    if (!win->tabsInTitlebar || IsZoomed(win->hwndFrame) || win->IsFullScreenOrPresentation()) {
        return false;
    }
    if (gForceFrameTopEdge) {
        return true;
    }
    OSVERSIONINFOEX ver{};
    return GetOsVersion(ver) && ver.dwMajorVersion == 10 && ver.dwBuildNumber < kWin11Build;
}

static Color FrameTopEdgeColor(MainWindow* win) {
    Color bg = ThemeControlBackgroundColor();
    if (win->captionBtn[CB_CLOSE].inactive) {
        return BlendOver(kDwmBorderInactive, bg, kDwmBorderInactiveAlpha);
    }

    // "Show accent color on title bars and window borders"
    HKEY root = HKEY_CURRENT_USER;
    Str key = StrL("SOFTWARE\\Microsoft\\Windows\\DWM");
    DWORD prevalence = 0;
    DWORD accent = 0;
    DWORD balance = 0;
    bool useAccent = ReadRegDWORD(root, key, StrL("ColorPrevalence"), prevalence) && prevalence == 1;
    useAccent = useAccent && ReadRegDWORD(root, key, StrL("ColorizationColor"), accent);
    useAccent = useAccent && ReadRegDWORD(root, key, StrL("ColorizationColorBalance"), balance);
    if (!useAccent) {
        return BlendOver(kDwmBorderActive, bg, kDwmBorderActiveAlpha);
    }

    // some builds store a balance that is not a percentage
    if (balance > kDwmColorBalanceMax) {
        balance = kDwmColorBalanceDefault;
    }
    // ColorizationColor is 0xXXRRGGBB and its high byte is not an alpha
    Color col = MkRgb((u8)(accent >> 16), (u8)(accent >> 8), (u8)accent);
    return BlendOver(col, kDwmBorderNeutral, (u8)(balance * 255 / kDwmColorBalanceMax));
}

// The top frame edge we paint, in client coordinates. False if DWM draws it or there is none.
bool GetFrameTopEdge(MainWindow* win, Rect& rc, Color& col) {
    if (!FrameDrawsTopEdge(win)) {
        return false;
    }
    rc = {0, 0, HwndClientRect(win->hwndFrame).dx, kFrameBorderSize};
    col = FrameTopEdgeColor(win);
    return true;
}

static void PaintFrameTopEdge(MainWindow* win, HDC hdc) {
    Rect rc;
    Color col = 0;
    if (GetFrameTopEdge(win, rc, col)) {
        HdcFillRect(hdc, rc, col);
    }
}

static void InvalidateFrameTopEdge(MainWindow* win) {
    Rect rc;
    Color col = 0;
    if (GetFrameTopEdge(win, rc, col)) {
        HwndInvalidateRect(win->hwndFrame, rc, false);
    }
}

void ForceFrameTopEdge(MainWindow* win) {
    gForceFrameTopEdge = true;
    InvalidateFrameTopEdge(win);
    UpdateWindow(win->hwndFrame);
}

static WCHAR gMenuAccelPressed = 0;

static bool HasBottomAutoHideTaskbar(HMONITOR monitor, const RECT& bounds) {
    // The SDK exposes ABM_GETAUTOHIDEBAREX for Windows 8 and later targets.
    constexpr DWORD kGetAutoHideBarEx = 0x0b;
    APPBARDATA appBar{};
    appBar.cbSize = sizeof(appBar);
    appBar.uEdge = ABE_BOTTOM;
    appBar.rc = bounds;
    if (SHAppBarMessage(kGetAutoHideBarEx, &appBar)) {
        return true;
    }

    // The older query finds the bar on the primary taskbar's monitor.
    HWND bar = (HWND)SHAppBarMessage(ABM_GETAUTOHIDEBAR, &appBar);
    return bar && MonitorFromWindow(bar, MONITOR_DEFAULTTONULL) == monitor;
}

static LRESULT CustomCaptionFrameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, bool* callDef, MainWindow* win) {
    switch (msg) {
        case WM_SETTINGCHANGE:
            if (wp == SPI_SETNONCLIENTMETRICS) {
                RelayoutCaption(win);
            }
            // turning the accent color of window borders on or off arrives here
            InvalidateFrameTopEdge(win);
            break;

        case WM_NCPAINT: {
            if (win->IsFullScreenOrPresentation()) {
                *callDef = false;
                return 0;
            }
            // painting the non-client area ourselves turns off DWM frame rendering:
            // the maximized window's overhang then counts as visible (#6259)
            break;
        }

        case WM_PAINT: {
            if (win->IsFullScreenOrPresentation()) {
                break; // no custom caption painting in fullscreen
            }
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            LogRedraw(StrL("WM_PAINT"), hwnd, &ps.rcPaint);

            Rect cr = win->captionRect;
            // span the full client width so the right frame-border column is painted
            Rect captionArea = {0, 0, HwndClientRect(hwnd).dx, cr.y + cr.dy};
            DoubleBuffer buffer(hwnd, captionArea);
            HDC memDC = buffer.GetDC();
            // RTL windows mirror DC coordinates; use explicit LTR coords for caption painting
            bool isRtl = IsUIRtl();
            if (isRtl) {
                SetLayout(memDC, 0);
            }
            {
                HBRUSH brCap = CreateSolidBrush(ThemeControlBackgroundColor());
                RECT rcFill = ToRECT(captionArea);
                HdcFillRect(memDC, ToRect(rcFill), brCap);
                DeleteObject(brCap);
            }
            for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
                DrawCaptionButton(win, memDC, &win->captionBtn[i]);
            }
            PaintFrameTopEdge(win, memDC);
            if (ThemeIsWin11() && captionArea.dy > 1) {
                // divider under the caption row past both ends of the tab bar
                HdcFillRect(memDC, {0, captionArea.Bottom() - 1, captionArea.dx, 1},
                            Win11DividerColor(ThemeControlBackgroundColor()));
            }
            if (FrameShowsMica(win)) {
                HdcBitmapKeyToTransparent(memDC, ThemeControlBackgroundColor());
            }
            if (isRtl) {
                SetLayout(hdc, 0);
            }
            buffer.Flush(hdc);

            // paint the 3px border outside the caption area
            // (WS_CLIPCHILDREN prevents painting over child windows)
            {
                RECT rcCaption = ToRECT(captionArea);
                ExcludeClipRect(hdc, rcCaption.left, rcCaption.top, rcCaption.right, rcCaption.bottom);
                HBRUSH brBorder = CreateSolidBrush(ThemeControlBackgroundColor());
                HdcFillRect(hdc, ToRect(ps.rcPaint), brBorder);
                DeleteObject(brBorder);
                // a hidden caption leaves the edge's row out of the buffer above
                PaintFrameTopEdge(win, hdc);
            }
            // the splitters are virtual controls of this window
            if (win->frameRoot) {
                GfxHdc gfx(hdc);
                win->frameRoot->Paint(&gfx, ToRect(ps.rcPaint));
            }

            EndPaint(hwnd, &ps);
            *callDef = false;
            return 0;
        }

        case WM_NCACTIVATE: {
            for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
                win->captionBtn[i].inactive = wp == FALSE;
            }
            if (IsIconic(hwnd)) {
                break;
            }
            LRESULT result = TRUE;
            if (!IsZoomed(hwnd) && !win->IsFullScreenOrPresentation()) {
                // Let Windows update the accent on the native frame before repainting our caption.
                // Without composition (Windows 7 Basic or Classic theme) it would also paint
                // a classic title bar over our caption, which is client area: -1 tells it
                // not to paint, and the borders are repainted in WM_NCPAINT instead (#6676)
                BOOL composited = FALSE;
                bool noComposition = FAILED(DwmIsCompositionEnabled(&composited)) || !composited;
                result = DefWindowProcW(hwnd, msg, wp, noComposition ? -1 : lp);
                if (noComposition) {
                    RedrawWindow(hwnd, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
                }
            } else if (FrameShowsMica(win)) {
                // DWM learns of the activation only through DefWindowProc: without it
                // a maximized window keeps the solid backdrop of an inactive Mica.
                // -1: nothing of the non-client area is repainted
                result = DefWindowProcW(hwnd, msg, wp, -1);
            }
            RECT rc = ToRECT(win->captionRect);
            if (IsCurrentThemeDefault()) {
                rc.bottom += kNonClientBand;
            }
            // the edge above the caption changes color with the activation
            InvalidateFrameTopEdge(win);
            // the tab bar is a child window in the caption
            uint flags = RDW_ERASE | RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN;
            RedrawWindow(hwnd, &rc, nullptr, flags);
            *callDef = false;
            return result;
        }

        case WM_DWMCOLORIZATIONCOLORCHANGED:
            InvalidateFrameTopEdge(win);
            break;

        case WM_TIMER:
            if (wp == kDoNotReopenMenuTimerID) {
                KillTimer(hwnd, kDoNotReopenMenuTimerID);
                *callDef = false;
                return 0;
            }
            if (wp == kFindDebounceTimerId) {
                FindDebounceTimerFired(win);
                *callDef = false;
                return 0;
            }
            break;

        case WM_THEMECHANGED:
            break;

        case WM_NCCALCSIZE: {
            RECT* r = wp == TRUE ? &((NCCALCSIZE_PARAMS*)lp)->rgrc[0] : (RECT*)lp;
            bool isFullScreen = win->IsFullScreenOrPresentation();
            if (IsZoomed(hwnd) && !isFullScreen) {
                // The maximized outer frame extends beyond the work area. Global
                // system metrics can still describe the old monitor during a
                // cross-DPI move, leaving an unpainted strip at the screen edge.
                // The proposed rect identifies the destination monitor reliably.
                HMONITOR monitor = MonitorFromRect(r, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(mi);
                if (monitor && GetMonitorInfoW(monitor, &mi)) {
                    *r = mi.rcWork;
                    if (r->bottom == mi.rcMonitor.bottom && HasBottomAutoHideTaskbar(monitor, mi.rcMonitor)) {
                        // Keep one physical pixel outside the client so the shell
                        // can reveal the auto-hide taskbar (#6654).
                        --r->bottom;
                    }
                } else {
                    int frameX = GetSystemMetrics(SM_CXFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    int frameY = GetSystemMetrics(SM_CYFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
                    r->left += frameX;
                    r->top += frameY;
                    r->right -= frameX;
                    r->bottom -= frameY;
                }
            } else if (!isFullScreen) {
                // Keep the native resize borders. The top stays free of non-client area,
                // for which Windows 10 draws a whole native caption above ours (#6608).
                int top = r->top;
                DefWindowProcW(hwnd, msg, wp, lp);
                r->top = top;
            }
            *callDef = false;
            // 0 keeps the old client pixels in the upper left. During the first
            // maximize the restored-size frame has none worth keeping.
            return wp == TRUE && gIsStartup ? WVR_REDRAW : 0;
        }

        case WM_NCHITTEST: {
            int x = GET_X_LPARAM(lp);
            int y = GET_Y_LPARAM(lp);
            Rect wrc = HwndWindowRect(hwnd);

            // use a larger hit-test area than the visible border for easier resizing
            if (!IsZoomed(hwnd) && !win->IsFullScreenOrPresentation()) {
                int b = kFrameResizeHitTest;
                bool onLeft = (x - wrc.x) < b;
                bool onRight = (wrc.x + wrc.dx - x) <= b;
                bool onTop = (y - wrc.y) < b;
                bool onBottom = (wrc.y + wrc.dy - y) <= b;

                if (onTop && onLeft) {
                    *callDef = false;
                    return HTTOPLEFT;
                }
                if (onTop && onRight) {
                    *callDef = false;
                    return HTTOPRIGHT;
                }
                if (onBottom && onLeft) {
                    *callDef = false;
                    return HTBOTTOMLEFT;
                }
                if (onBottom && onRight) {
                    *callDef = false;
                    return HTBOTTOMRIGHT;
                }
                if (onLeft) {
                    *callDef = false;
                    return HTLEFT;
                }
                if (onRight) {
                    *callDef = false;
                    return HTRIGHT;
                }
                if (onTop) {
                    *callDef = false;
                    return HTTOP;
                }
                if (onBottom) {
                    *callDef = false;
                    return HTBOTTOM;
                }
            }

            {
                Point ptClient = HwndScreenToClient(hwnd, Point(x, y));
                int btnIdx = CaptionButtonAt(win, ptClient);
                if (btnIdx >= 0) {
                    if (btnIdx == CB_MAXIMIZE || btnIdx == CB_RESTORE) {
                        *callDef = false;
                        return HTMAXBUTTON;
                    }
                    *callDef = false;
                    return HTCLIENT;
                }
            }

            {
                Point pt{x, y};
                Rect rClient = HwndMapRectToWindow(HwndClientRect(hwnd), hwnd, HWND_DESKTOP);
                Rect rCaption = HwndMapRectToWindow(win->captionRect, hwnd, HWND_DESKTOP);
                if (rClient.Contains(pt) && pt.y < rCaption.y + rCaption.dy) {
                    *callDef = false;
                    return HTCAPTION;
                }
            }
        } break;

        case WM_NCLBUTTONDOWN:
            if (wp == HTMAXBUTTON) {
                *callDef = false;
                return 0;
            }
            break;

        case WM_NCLBUTTONUP:
            if (wp == HTMAXBUTTON) {
                WPARAM cmd = IsZoomed(hwnd) ? SC_RESTORE : SC_MAXIMIZE;
                PostMessageW(hwnd, WM_SYSCOMMAND, cmd, 0);
                *callDef = false;
                return 0;
            }
            break;

        case WM_NCMOUSEMOVE: {
            int btnIdx = IsZoomed(hwnd) ? CB_RESTORE : CB_MAXIMIZE;
            if (wp == HTMAXBUTTON) {
                if (!win->captionBtn[btnIdx].highlighted) {
                    win->captionBtn[btnIdx].highlighted = true;
                    RepaintButton(hwnd, btnIdx, win);
                }
            } else {
                if (win->captionBtn[btnIdx].highlighted) {
                    win->captionBtn[btnIdx].highlighted = false;
                    RepaintButton(hwnd, btnIdx, win);
                }
            }
        } break;

        case WM_NCMOUSELEAVE:
            ClearCaptionHover(win);
            break;

        case WM_MOUSEMOVE: {
            Point ptm{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            // dragging the app icon moves the window, like the title bar: a
            // bigger target for touch than the gap next to the tabs (#6261)
            ButtonInfo& sysMenu = win->captionBtn[CB_SYSTEM_MENU];
            Point pressPt = win->captionPressPt;
            if (sysMenu.pressed && (wp & MK_LBUTTON) && IsDragDistance(pressPt.x, ptm.x, pressPt.y, ptm.y)) {
                sysMenu.pressed = false;
                RepaintButton(hwnd, CB_SYSTEM_MENU, win);
                ReleaseCapture();
                SendMessageW(hwnd, WM_SYSCOMMAND, SC_MOVE | HTCAPTION, 0);
                *callDef = false;
                return 0;
            }
            int btnIdx = CaptionButtonAt(win, ptm);
            for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
                bool shouldHighlight = (i == btnIdx);
                if (win->captionBtn[i].highlighted != shouldHighlight) {
                    win->captionBtn[i].highlighted = shouldHighlight;
                    RepaintButton(hwnd, i, win);
                }
            }
            if (btnIdx >= 0) {
                // the revealed caption forwards its moves here, but the cursor is
                // over it, not the frame: tracking the frame got an immediate
                // WM_MOUSELEAVE, toggling the highlight on every move (#6587)
                TrackMouseLeave(win->captionOverlayShown ? win->hwndCaptionOverlay : hwnd);
            }
        } break;

        case WM_MOUSELEAVE:
            ClearCaptionHover(win);
            break;

        case WM_LBUTTONDOWN: {
            Point ptd{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int btnIdx = CaptionButtonAt(win, ptd);
            if (btnIdx >= 0) {
                win->captionBtn[btnIdx].pressed = true;
                win->captionBtn[btnIdx].highlighted = true;
                win->captionPressPt = ptd;
                RepaintButton(hwnd, btnIdx, win);
                SetCapture(hwnd);
                *callDef = false;
                return 0;
            }
        } break;

        case WM_LBUTTONUP: {
            int pressedIdx = -1;
            for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
                if (win->captionBtn[i].pressed) {
                    pressedIdx = i;
                }
            }
            if (pressedIdx < 0) {
                // not ours: whoever else is tracking the mouse (a splitter
                // drag) has to see the button go up, or it keeps dragging
                break;
            }
            Point ptu{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int btnIdx = CaptionButtonAt(win, ptu);
            // clear before ReleaseCapture: its WM_CAPTURECHANGED cancels a press
            for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
                if (win->captionBtn[i].pressed) {
                    win->captionBtn[i].pressed = false;
                    RepaintButton(hwnd, i, win);
                }
            }
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            if (pressedIdx == btnIdx) {
                HandleCaptionClick(win, pressedIdx);
            }
            *callDef = false;
            return 0;
        }

        // capture taken mid-press (Alt+Tab, a dialog): no button-up will come,
        // and a later one over the button must not click it
        case WM_CAPTURECHANGED:
            for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
                if (win->captionBtn[i].pressed) {
                    win->captionBtn[i].pressed = false;
                    RepaintButton(hwnd, i, win);
                }
            }
            break;

        case WM_LBUTTONDBLCLK: {
            Point ptdc{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            int btnIdx = CaptionButtonAt(win, ptdc);
            if (btnIdx == CB_SYSTEM_MENU) {
                PostMessageW(hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
                *callDef = false;
                return 0;
            }
        } break;

        case WM_NCRBUTTONUP:
            if (wp == HTCAPTION) {
                HMENU menu = GetUpdatedSystemMenu(hwnd, true);
                uint flags = TPM_RIGHTBUTTON | TPM_RETURNCMD | (ThemeIsWin11() ? 0 : TPM_NONOTIFY);
                if (GetSystemMetrics(SM_MENUDROPALIGNMENT)) {
                    flags |= TPM_RIGHTALIGN;
                }
                WPARAM cmd = TrackPopupMenu(menu, flags, GET_X_LPARAM(lp), GET_Y_LPARAM(lp), 0, hwnd, nullptr);
                if (cmd) {
                    PostMessageW(hwnd, WM_SYSCOMMAND, cmd, 0);
                }
                *callDef = false;
                return 0;
            }
            break;

        case WM_SYSCOMMAND:
            if (wp == SC_KEYMENU) {
                if (IsShowingMenuBarRebar(win)) {
                    // activate the rebar menu bar directly
                    ActivateMenuBarByAccel(win, (WCHAR)lp);
                    *callDef = false;
                    return 0;
                }
                gMenuAccelPressed = (WCHAR)lp;
                if (gMenuAccelPressed && ' ' != gMenuAccelPressed) {
                    gMenuAccelPressed = MenuKeyLetter(gMenuAccelPressed);
                }
                if (' ' == gMenuAccelPressed) {
                    Str after;
                    if (str::CutChar(Tr("&Window"), '&', nullptr, &after) && after.len > 0) {
                        // decode so a non-ASCII accelerator isn't truncated to its first UTF-8 byte
                        WStr ws = ToWStrTemp(after);
                        gMenuAccelPressed = len(ws) > 0 ? ws.s[0] : 0;
                    }
                }
                HandleCaptionClick(win, CB_MENU);
                *callDef = false;
                return 0;
            }
            break;

        case WM_INITMENUPOPUP:
            // apply dark mode to all popup menu windows on this thread
            DarkModeApplyToThreadMenus();
            if (gMenuAccelPressed) {
                HWND hMenu = FindWindow(kUndocumentedMenuClassName, nullptr);
                if (hMenu) {
                    if ('a' <= gMenuAccelPressed && gMenuAccelPressed <= 'z') {
                        gMenuAccelPressed -= 'a' - 'A';
                    }
                    if ('A' <= gMenuAccelPressed && gMenuAccelPressed <= 'Z') {
                        PostMessageW(hMenu, WM_KEYDOWN, gMenuAccelPressed, 0);
                    } else {
                        PostMessageW(hMenu, WM_CHAR, gMenuAccelPressed, 0);
                    }
                }
                gMenuAccelPressed = 0;
            }
            break;

        case WM_SYSCOLORCHANGE:
            break;
    }

    *callDef = true;
    return 0;
}

static LRESULT CALLBACK CaptionOverlayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* win = (MainWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!win) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    if (msg == WM_TIMER) {
        UpdateCaptionOverlay(win, CaptionUpdate::Mouse);
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) {
        return MA_NOACTIVATE;
    }
    if (msg == WM_ERASEBKGND) {
        return 1; // WM_PAINT covers the whole window
    }
    if (msg == WM_PAINT) {
        // double-buffered like the frame's caption: painting the background and
        // then the buttons straight to the screen flickered on every hover (#6587)
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        Rect rc = HwndClientRect(hwnd);
        DoubleBuffer buffer(hwnd, rc);
        HDC memDC = buffer.GetDC();
        HBRUSH bg = CreateSolidBrush(ThemeControlBackgroundColor());
        HdcFillRect(memDC, rc, bg);
        DeleteObject(bg);
        for (int i = CB_BTN_FIRST; i < CB_BTN_COUNT; i++) {
            DrawCaptionButton(win, memDC, &win->captionBtn[i]);
        }
        // the overlay covers the frame's top row
        PaintFrameTopEdge(win, memDC);
        buffer.Flush(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_MOUSELEAVE) {
        ClearCaptionHover(win);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        Point pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (CaptionButtonAt(win, pt) < 0) {
            // the overlay holds the button capture, and lParam is a screen point
            Point screen = HwndClientToScreen(hwnd, pt);
            ReleaseCapture();
            UINT nc = msg == WM_LBUTTONDBLCLK ? WM_NCLBUTTONDBLCLK : WM_NCLBUTTONDOWN;
            return SendMessageW(win->hwndFrame, nc, HTCAPTION, MAKELPARAM(screen.x, screen.y));
        }
    }
    if (msg == WM_RBUTTONUP) {
        Point screen = HwndClientToScreen(hwnd, Point(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)));
        return SendMessageW(win->hwndFrame, WM_NCRBUTTONUP, HTCAPTION, MAKELPARAM(screen.x, screen.y));
    }
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP || msg == WM_LBUTTONDBLCLK) {
        return SendMessageW(win->hwndFrame, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Keep the revealed caption clear of what sits at the top of the frame: the
// docked toolbar floats below it over the document (no resize), the overlay
// toolbar is re-placed and the overlay scrollbar starts below it (#6537)
static void PlaceChromeForCaption(MainWindow* win, bool shown) {
    int capBottom = shown ? win->captionRect.y + win->captionRect.dy : 0;

    HWND tb = win->hwndToolbar;
    if (tb && !win->isToolbarOverlay) {
        Rect r = ChildPosWithinParent(tb);
        if (shown && HwndIsVisible(tb) && r.y < capBottom) {
            if (win->toolbarYBeforeCaption < 0) {
                win->toolbarYBeforeCaption = r.y;
            }
            SetWindowPos(tb, HWND_TOP, r.x, capBottom, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        } else if (!shown && win->toolbarYBeforeCaption >= 0) {
            SetWindowPos(tb, nullptr, r.x, win->toolbarYBeforeCaption, 0, 0,
                         SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (!shown) {
        win->toolbarYBeforeCaption = -1;
    }
    PositionOverlayToolbar(win);
    // The caption can appear over a stationary pointer in the reveal strip.
    if (shown && win->toolbarOverlayShown) {
        UpdateOverlayToolbarForMouse(win);
    }

    int inset = 0;
    if (shown && win->hwndCanvas) {
        int canvasY = HwndScreenToClient(win->hwndFrame, HwndWindowRect(win->hwndCanvas).TL()).y;
        inset = std::max(0, capBottom - canvasY);
    }
    OverlayScrollbarSetTopInset(win->overlayScrollV, inset);
    // top notifications move below the revealed caption and back (#6683)
    RelayoutNotifications(win->hwndCanvas);
}

static void UpdateCaptionOverlay(MainWindow* win, CaptionUpdate update) {
    constexpr int kCaptionRevealDy = 8;
    constexpr int kCaptionPollMs = 50;
    constexpr int kCaptionTimer = 1;
    bool overlay = !gSettings->showCaption && win->tabsInTitlebar && !win->IsFullScreenOrPresentation();
    if (overlay && !win->hwndCaptionOverlay) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = CaptionOverlayProc;
        cls.hInstance = GetModuleHandleW(nullptr);
        cls.lpszClassName = L"SumatraCaptionOverlay";
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.style = CS_DBLCLKS;
        RegisterClassW(&cls);
        win->hwndCaptionOverlay = CreateWindowExW(WS_EX_NOACTIVATE, cls.lpszClassName, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                                  0, 0, 0, 0, win->hwndFrame, nullptr, cls.hInstance, nullptr);
        SetWindowLongPtrW(win->hwndCaptionOverlay, GWLP_USERDATA, (LONG_PTR)win);
    }
    if (!win->hwndCaptionOverlay) {
        return;
    }
    if (overlay && update == CaptionUpdate::Layout) {
        SetTimer(win->hwndCaptionOverlay, kCaptionTimer, kCaptionPollMs, nullptr);
    } else if (!overlay) {
        KillTimer(win->hwndCaptionOverlay, kCaptionTimer);
    }
    POINT cursor;
    GetCursorPos(&cursor);
    Point pt = HwndScreenToClient(win->hwndFrame, Point(cursor.x, cursor.y));
    Rect rc = HwndClientRect(win->hwndFrame);
    int revealDy = DpiScale(kCaptionRevealDy);
    int hoverDy = win->captionOverlayShown ? win->captionRect.y + win->captionRect.dy : revealDy;
    GUITHREADINFO gui{sizeof(gui)};
    GetGUIThreadInfo(GetCurrentThreadId(), &gui);
    bool menuUp = gui.hwndActive == win->hwndFrame && (gui.flags & GUI_INMENUMODE) != 0;
    // GA_ROOTOWNER: owned popups over the frame (the overlay scrollbar) count
    bool overFrame = GetAncestor(WindowFromPoint(cursor), GA_ROOTOWNER) == win->hwndFrame;
    bool shown = overlay && ((overFrame && pt.x >= 0 && pt.x < rc.dx && pt.y >= 0 && pt.y < hoverDy) || menuUp ||
                             GetCapture() == win->hwndFrame);
    if (update == CaptionUpdate::Mouse && shown == win->captionOverlayShown) {
        return;
    }
    win->captionOverlayShown = shown;
    if (shown) {
        // Lay out the caption independently so revealing it never resizes the document.
        SetVis(win->captionLayout, true);
        win->captionRect = {0, 0, rc.dx, 1};
        RelayoutCaption(win);
        SetVis(win->captionLayout, false);
        SetWindowPos(win->hwndCaptionOverlay, HWND_TOP, 0, 0, rc.dx, win->captionRect.dy,
                     SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (win->tabsCtrl && win->tabsVisible) {
            SetWindowPos(win->tabsCtrl->hwnd, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        if (IsShowingMenuBarRebar(win)) {
            SetWindowPos(win->hwndMenuReBar, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        }
        HwndInvalidate(win->hwndCaptionOverlay);
        PlaceChromeForCaption(win, true);
        return;
    }
    ShowWindow(win->hwndCaptionOverlay, SW_HIDE);
    PlaceChromeForCaption(win, false);
    if (!gSettings->showCaption) {
        win->captionRect = {};
        if (win->tabsCtrl) {
            ShowWindow(win->tabsCtrl->hwnd, SW_HIDE);
        }
        ShowWindow(win->hwndMenuReBar, SW_HIDE);
        return;
    }
    // the caption is back: the relayout only moves what the overlay hid
    if (win->tabsCtrl && win->tabsVisible) {
        ShowWindow(win->tabsCtrl->hwnd, SW_SHOWNA);
    }
    if (IsShowingMenuBarRebar(win)) {
        ShowWindow(win->hwndMenuReBar, SW_SHOWNA);
    }
}

// --- End caption code ---

static LRESULT CALLBACK SidebarOverlayEdgeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        HdcFillRect(hdc, HwndClientRect(hwnd), ThemeEdgeColor());
        EndPaint(hwnd, &ps);
        return 0;
    }
    // the mouse goes to the canvas under it
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND SidebarOverlayEdge(MainWindow* win) {
    if (win->hwndSidebarOverlayEdge) {
        return win->hwndSidebarOverlayEdge;
    }
    WNDCLASSW cls{};
    cls.lpfnWndProc = SidebarOverlayEdgeProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"SumatraSidebarOverlayEdge";
    RegisterClassW(&cls);
    win->hwndSidebarOverlayEdge = CreateWindowExW(WS_EX_NOACTIVATE, cls.lpszClassName, L"", WS_CHILD | WS_CLIPSIBLINGS,
                                                  0, 0, 0, 0, win->hwndFrame, nullptr, cls.hInstance, nullptr);
    return win->hwndSidebarOverlayEdge;
}

// stacks the visible panels in the floating sidebar's column, or hides them
static void PlaceSidebarOverlay(MainWindow* win) {
    const MainWindow::UIState& ui = win->uiState;
    Rect col = win->sidebarOverlayRc;
    HWND edge = SidebarOverlayEdge(win);
    if (!win->sidebarOverlayShown) {
        ShowWindow(edge, SW_HIDE);
    } else {
        int edgeDx = std::min(DpiScale(1), col.dx);
        int edgeX = SidebarOnRightLayout() ? col.x : col.x + col.dx - edgeDx;
        SetWindowPos(edge, HWND_TOP, edgeX, col.y, edgeDx, col.dy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        HwndInvalidate(edge);
        col.dx -= edgeDx;
        if (SidebarOnRightLayout()) {
            col.x += edgeDx;
        }
    }
    SidebarPanel* panels[] = {win->sidebarTop, win->sidebarMiddle, win->sidebarBottom};
    bool visible[] = {ui.sidebarTopVisible, ui.sidebarMiddleVisible, ui.sidebarBottomVisible};
    int dys[] = {win->sidebarOverlayTopDy, win->sidebarOverlayMiddleDy, col.dy};
    int y = col.y;
    for (int i = 0; i < 3; i++) {
        HWND hwnd = panels[i] ? panels[i]->hwnd : nullptr;
        if (!hwnd || !visible[i]) {
            continue;
        }
        if (!win->sidebarOverlayShown) {
            ShowWindow(hwnd, SW_HIDE);
            continue;
        }
        // the last visible panel takes the rest of the column
        int dy = std::min(dys[i], col.y + col.dy - y);
        SetWindowPos(hwnd, HWND_TOP, col.x, y, col.dx, dy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        y += dy;
    }
}

static bool SidebarOverlayContains(MainWindow* win, HWND hwnd) {
    SidebarPanel* panels[] = {win->sidebarTop, win->sidebarMiddle, win->sidebarBottom};
    for (SidebarPanel* p : panels) {
        if (hwnd && p && (hwnd == p->hwnd || IsChild(p->hwnd, hwnd))) {
            return true;
        }
    }
    return false;
}

// typing into a sidebar's filter box keeps it shown after the mouse leaves
static bool FocusIsEditBox() {
    WCHAR cls[16]{};
    HWND focus = GetFocus();
    return focus && GetClassNameW(focus, cls, dimof(cls)) > 0 && _wcsicmp(cls, WC_EDITW) == 0;
}

// frame client point the sidebar poll uses instead of the real cursor; set by
// tests/issue-5819.ts, which can't move the cursor on a locked desktop
static Point gSidebarTestCursor{-1, -1};

void SetSidebarTestCursor(Point pt) {
    gSidebarTestCursor = pt;
}

// SidebarAutoHide (#5819): a poll shows the floating sidebar when the mouse
// reaches the canvas edge on the sidebar's side, or the focus moves into it
// (F12, Tab). It hides when the mouse leaves it, or the focus does when the
// keyboard showed it.
void UpdateSidebarOverlay(MainWindow* win, SidebarOverlayUpdate update) {
    constexpr int kRevealDx = 8;
    constexpr uint kPollMs = 50;
    if (!SidebarFloats(win)) {
        KillTimer(win->hwndCanvas, kSidebarOverlayTimerID);
        win->sidebarOverlayShown = false;
        // the relayout hides the panels, not the separator line (#6588)
        if (win->hwndSidebarOverlayEdge) {
            ShowWindow(win->hwndSidebarOverlayEdge, SW_HIDE);
        }
        return;
    }
    if (update == SidebarOverlayUpdate::Layout) {
        SetTimer(win->hwndCanvas, kSidebarOverlayTimerID, kPollMs, nullptr);
    }

    POINT cursor;
    GetCursorPos(&cursor);
    Point pt = HwndScreenToClient(win->hwndFrame, Point(cursor.x, cursor.y));
    bool overFrame = GetAncestor(WindowFromPoint(cursor), GA_ROOT) == win->hwndFrame;
    if (gSidebarTestCursor.x >= 0) {
        pt = gSidebarTestCursor;
        overFrame = true;
    }
    Rect col = win->sidebarOverlayRc;
    Rect strip = col;
    strip.dx = std::min(DpiScale(kRevealDx), col.dx);
    if (SidebarOnRightLayout()) {
        strip.x = col.x + col.dx - strip.dx;
    }
    GUITHREADINFO gui{sizeof(gui)};
    GetGUIThreadInfo(GetCurrentThreadId(), &gui);
    bool menuUp = gui.hwndActive == win->hwndFrame && (gui.flags & GUI_INMENUMODE) != 0;
    HWND capture = GetCapture();
    bool focusIn = SidebarOverlayContains(win, GetFocus());

    if (!win->sidebarOverlayShown) {
        // a drag on the canvas (selection, pan) passing the edge doesn't reveal it
        bool byMouse = overFrame && !capture && !menuUp && strip.Contains(pt);
        if (!byMouse && !focusIn) {
            return;
        }
        win->sidebarOverlayByMouse = byMouse;
        win->sidebarOverlayShown = true;
        PlaceSidebarOverlay(win);
        return;
    }

    bool keyboardKeeps = focusIn && (!win->sidebarOverlayByMouse || FocusIsEditBox());
    bool keep = (overFrame && col.Contains(pt)) || menuUp || SidebarOverlayContains(win, capture) || keyboardKeeps;
    if (keep) {
        if (update == SidebarOverlayUpdate::Layout) {
            PlaceSidebarOverlay(win);
        }
        return;
    }
    win->sidebarOverlayShown = false;
    // keys must not go to a hidden tree
    if (focusIn) {
        HwndSetFocus(win->hwndCanvas);
    }
    PlaceSidebarOverlay(win);
}

HWND gLastActiveFrameHwnd = nullptr;

// Drop tabs-in-titlebar / menu rebar chrome after an external host reparents
// our frame as WS_CHILD (e.g. Total Commander lister). Must not run while
// nested under RelayoutCaption/EndDeferWindowPos paint: destroying the menu
// rebar mid-paint crashes in comctl32!DrawScrollBar (null +0x10).
// Posted via uitask::Post so it runs after the current message finishes.
static void ApplyEmbeddedWindowChrome(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->hwndFrame || !::IsWindow(win->hwndFrame)) {
        return;
    }
    logf("ApplyEmbeddedWindowChrome\n");
    SetTabsInTitlebar(win, false);
    DestroyMenuBarRebar(win);
    if (::IsWindow(win->hwndFrame)) {
        SetMenu(win->hwndFrame, nullptr);
    }
    UpdateTabWidth(win);
    ScheduleUiUpdate(win, kUiForceRelayout | kUiToolbarDirty | kUiTabsDirty);
}

// Command a Shortcut binds to the mouse side button behind this WM_APPCOMMAND,
// e.g. "Ctrl + XButton1"; 0 if none, so the button keeps going back / forward.
static int MouseSideButtonCmd(MainWindow* win, LPARAM lp) {
    if (GET_DEVICE_LPARAM(lp) != FAPPCOMMAND_MOUSE) {
        return 0;
    }
    u16 vk = 0;
    switch (GET_APPCOMMAND_LPARAM(lp)) {
        case APPCOMMAND_BROWSER_BACKWARD:
            vk = VK_XBUTTON1;
            break;
        case APPCOMMAND_BROWSER_FORWARD:
            vk = VK_XBUTTON2;
            break;
        default:
            return 0;
    }
    WORD keys = GET_KEYSTATE_LPARAM(lp);
    bool ctrl = keys & MK_CONTROL;
    bool shift = keys & MK_SHIFT;
    bool alt = IsAltPressed();
    int cmd = AcceleratorCmd(vk, ctrl, shift, alt);
    return ResolveMarkupShortcut(cmd, GetMarkupSelection(win));
}

// Windows shows the underlines of access keys from an Alt press on, a native
// menu bar until its menu is closed. The toolbar used as one with tabs has to
// be told both (#6705), unless the system shows them always.
static void HideMenuBarAccessKeys(MainWindow* win) {
    BOOL always = FALSE;
    SystemParametersInfoW(SPI_GETKEYBOARDCUES, 0, &always, 0);
    if (!always) {
        SendMessageW(win->hwndFrame, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEACCEL), 0);
    }
}

static LRESULT CALLBACK WndProcSumatraFrame(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    DpiScope dpiScope(hwnd);
    MainWindow* win = FindMainWindowByHwnd(hwnd);

    // DbgLogMsg("frame:", hwnd, msg, wp, lp);
    // detect when an external host (e.g. Total Commander's lister) embeds us
    // by reparenting our window as WS_CHILD. Only set the flag here and post
    // chrome teardown: this handler can re-enter under EndDeferWindowPos.
    bool isChildWindow = HwndIsWindowStyleSet(hwnd, WS_CHILD);
    if (win && !gMyWindowWasEmbedded && isChildWindow) {
        logf("Detected window embedded in another window\n");
        gMyWindowWasEmbedded = true;
        PostForWindow(win, ApplyEmbeddedWindowChrome, "ApplyEmbeddedWindowChrome");
    }
    // custom caption is incompatible with WS_CHILD hosts; skip even before
    // deferred ApplyEmbeddedWindowChrome clears tabsInTitlebar
    if (win && win->tabsInTitlebar && !gMyWindowWasEmbedded) {
        bool callDefault = true;
        LRESULT res = CustomCaptionFrameProc(hwnd, msg, wp, lp, &callDefault, win);
        if (!callDefault) {
            return res;
        }
    }

    LRESULT res = TryReflectMessages(hwnd, msg, wp, lp);
    if (res) {
        return res;
    }

    // the splitters between the panes are virtual controls: they get the mouse
    // (dragging one captures it) and set the resize cursor
    if (win && win->frameRoot) {
        LRESULT vres = 0;
        if (VirtTreeOnMessage(hwnd, win->frameRoot, msg, wp, lp, vres)) {
            return vres;
        }
        if (msg == WM_PAINT) {
            // BeginPaint erases with the class brush first; we only add the
            // splitters on top (the custom-caption path paints its own)
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            GfxHdc gfx(hdc);
            win->frameRoot->Paint(&gfx, ToRect(ps.rcPaint));
            EndPaint(hwnd, &ps);
            return 0;
        }
    }

    switch (msg) {
        case WM_CTLCOLORSTATIC: {
            // The Bookmarks and Favorites panels are plain WC_STATIC containers,
            // so a static paints its background with the brush its parent
            // returns here - including the strips its children don't cover, like
            // the gap between the filter field and the tree. Without this the
            // default COLOR_BTNFACE brush puts a bright #f0f0f0 band across a
            // dark sidebar, which reads as a light divider (issue #5893)
            HWND hwndCtl = (HWND)lp;
            bool isPanel = win && (hwndCtl == win->sidebarTop->hwnd || hwndCtl == win->sidebarMiddle->hwnd ||
                                   hwndCtl == win->sidebarBottom->hwnd || hwndCtl == win->favoritesTabPanel->hwnd);
            if (!isPanel) {
                break;
            }
            if (!win->brControlBgColor) {
                win->brControlBgColor = CreateSolidBrush(ThemeControlBackgroundColor());
            }
            SetTextColor((HDC)wp, ThemeWindowTextColor());
            SetBkMode((HDC)wp, TRANSPARENT);
            return (LRESULT)win->brControlBgColor;
        }

        case WM_CREATE:
            // do nothing
            TtsSetNotifyWindow(hwnd, kWmTtsEvent, 0, 0);
            goto InitMouseWheelInfo;

        case WM_SIZE:
            if (win && SIZE_MINIMIZED == wp) {
                // Track-mode canvas tips (home file path, page links) are
                // topmost popups and must be dismissed on minimize or they
                // stick on the desktop (issue #5928).
                win->DeleteToolTip();
                ReadingAutoScrollOnMinimize(win, true);
                break;
            }
            if (win) {
                ReadingAutoScrollOnMinimize(win, false);
                RememberDefaultWindowPosition(win);
                // UIState.layout.rc remembers the last laid-out client size;
                // the scheduled update relayouts only when the size actually
                // changed, and a burst of WM_SIZE does the work once
                ScheduleUiUpdate(win);
            }
            break;

        case WM_GETMINMAXINFO:
            return OnFrameGetMinMaxInfo(hwnd, (MINMAXINFO*)lp);

        case WM_ENTERSIZEMOVE:
            if (win) {
                win->deferDpiChromeRefresh = true;
                win->dpiChromeRefreshPending = false;
            }
            return 0;

        case WM_EXITSIZEMOVE:
            if (win) {
                win->NotifyWindowMoved();
                if (win->dpiChromeRefreshPending) {
                    PostForWindow(win, FinishDeferredMainWindowDpiRefresh, "DpiSettled");
                } else {
                    win->deferDpiChromeRefresh = false;
                }
            }
            return 0;

        case WM_DPICHANGED:
            DpiSet((int)LOWORD(wp), (int)HIWORD(wp));
            if (win) {
                // Trust wParam DPI during cross-monitor drag (GetDpiForWindow can lag).
                OnDpiChanged(win, (RECT*)lp, (int)LOWORD(wp));
                return 0;
            }
            break;

        case WM_MOVE:
            if (win) {
                RememberDefaultWindowPosition(win);
                win->NotifyWindowMoved();
            }
            break;

        case WM_INITMENUPOPUP:
            // apply dark mode to all popup menu windows on this thread
            DarkModeApplyToThreadMenus();
            // TODO: should I just build the menu from scratch every time?
            if (win) {
                UpdateAppMenu(win, (HMENU)wp);
            }
            break;

        case WM_HOTKEY:
            if (HandleGlobalHotkey((int)wp)) {
                return 0;
            }
            break;

        case WM_COMMAND:
            return FrameOnCommand(win, hwnd, msg, wp, lp);

        case WM_SETFOCUS:
        case WM_KILLFOCUS:
            // document keyboard focus is on the frame; repaint canvas focus ring (#4644)
            if (win) {
                InvalidateCanvasKeyboardFocus(win);
            }
            break;

        case WM_ACTIVATE:
            if (wp != WA_INACTIVE) {
                gLastActiveFrameHwnd = hwnd;
                GlobalHotkeysOnActivate(hwnd);
                // restore home-page keyboard-selection tooltip if applicable
                if (win) {
                    HomePageOnWindowActivate(win, true);
                }
            } else if (win) {
                // Alt + Tab shows them and goes away before Alt is let go
                if (IsShowingMenuBarRebar(win)) {
                    HideMenuBarAccessKeys(win);
                }
                // hide the topmost citation-hover popup when switching to
                // another application (no WM_MOUSELEAVE is generated then)
                RefHoverHide(win->refHover, win->hwndCanvas);
                // home-page thumbnail tip is topmost track-mode; hide on deactivate
                HomePageOnWindowActivate(win, false);
            }
            break;

        case WM_ACTIVATEAPP:
            // a clicked-open (sticky) toolbar drop-down closes like a menu when
            // another app takes over; WM_ACTIVATE also fires for the drop-down
            if (!wp && win) {
                HideToolbarHoverDropdown(win);
                // the link tip is a topmost track-mode tooltip that only the
                // canvas's WM_SETCURSOR hides, so it would stay on top (#6687)
                win->DeleteToolTip();
            }
            // the toolbar / tab tip under the mouse would stay on top of the other app
            if (!wp) {
                HideAllVirtTooltips();
            }
            break;

        case WM_APPCOMMAND: {
            // both keyboard and mouse drivers should produce WM_APPCOMMAND
            // messages for their special keys, so handle these here and return
            // TRUE so as to not make them bubble up further
            int cmd = MouseSideButtonCmd(win, lp);
            if (cmd) {
                HwndSendCommand(hwnd, cmd);
                return TRUE;
            }
            switch (GET_APPCOMMAND_LPARAM(lp)) {
                case APPCOMMAND_BROWSER_BACKWARD:
                    HwndSendCommand(hwnd, CmdNavigateBack);
                    return TRUE;
                case APPCOMMAND_BROWSER_FORWARD:
                    HwndSendCommand(hwnd, CmdNavigateForward);
                    return TRUE;
                case APPCOMMAND_BROWSER_REFRESH:
                    HwndSendCommand(hwnd, CmdReloadDocument);
                    return TRUE;
                case APPCOMMAND_BROWSER_SEARCH:
                    HwndSendCommand(hwnd, CmdFindFirst);
                    return TRUE;
                case APPCOMMAND_BROWSER_FAVORITES:
                    HwndSendCommand(hwnd, CmdToggleBookmarks);
                    return TRUE;
            }
            return DefWindowProc(hwnd, msg, wp, lp);
        }

        case WM_CHAR:
            if (IsMainWindowValidAndNotClosing(win)) {
                FrameOnChar(win, wp, lp);
            }
            break;

        case WM_KEYDOWN:
            if (IsMainWindowValidAndNotClosing(win)) {
                FrameOnKeydown(win, wp, lp);
            }
            break;

        case WM_SYSKEYDOWN:
            // Windows hides the underlines of access keys until the keyboard is
            // used. A native menu bar shows them on Alt by itself, the toolbar
            // used as one with tabs has to be told (#6705).
            if ((wp == VK_MENU || wp == VK_F10) && IsShowingMenuBarRebar(win)) {
                SendMessageW(hwnd, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEACCEL), 0);
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_SYSKEYUP: {
            // pressing and releasing the Alt key focuses the menu even if
            // the wheel has been used for scrolling horizontally, so we
            // have to suppress that effect explicitly in this situation
            LRESULT keyRes = 0;
            if (VK_MENU == wp && gSupressNextAltMenuTrigger) {
                gSupressNextAltMenuTrigger = false;
            } else {
                // opens the menu and returns once it is closed
                keyRes = DefWindowProc(hwnd, msg, wp, lp);
            }
            if ((wp == VK_MENU || wp == VK_F10) && win && IsShowingMenuBarRebar(win)) {
                HideMenuBarAccessKeys(win);
            }
            return keyRes;
        }

        case WM_MENUCHAR:
            // the native menu bar matches the typed character, which is not a
            // Latin letter on e.g. a Russian keyboard (#6705)
            if (win && win->menu && (HMENU)lp == win->menu && !(HIWORD(wp) & MF_SYSMENU)) {
                int idx = MenuBarTitleIndexForKey(win->menu, LOWORD(wp));
                if (idx >= 0) {
                    return MAKELRESULT(idx, MNC_EXECUTE);
                }
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_SYSCHAR:
            if (win && FrameOnSysChar(win, wp)) {
                return 0;
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_MENUSELECT:
            if (win) {
                UpdateCustomMenuBarMenuSelect(win, wp, lp);
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_SYSCOMMAND:
            // temporarily show the menu bar if it has been hidden
            if (wp == SC_KEYMENU && win && !IsMenubarVisible()) {
                ToggleMenuBar(win, true);
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_ENTERMENULOOP:
            gOverlayScrollbarSuppressThick = true;
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_EXITMENULOOP:
            gOverlayScrollbarSuppressThick = false;
            // hide the menu bar again if it was shown only temporarily
            if (!wp && win && !IsMenubarVisible()) {
                SetMenu(hwnd, nullptr);
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_CONTEXTMENU: {
            // opening the context menu with a keyboard doesn't call the canvas'
            // WM_CONTEXTMENU, as it never has the focus (mouse right-clicks are
            // handled as expected)
            int x = GET_X_LPARAM(lp);
            int y = GET_Y_LPARAM(lp);
            if (win && (x == -1) && (y == -1) && !HwndIsFocused(win->tocTreeView->hwnd)) {
                return SendMessageW(win->hwndCanvas, WM_CONTEXTMENU, wp, lp);
            }
            return DefWindowProc(hwnd, msg, wp, lp);
        }

        case WM_DISPLAYCHANGE:
            // Screen rotation / resolution change (tablets, display settings).
            // Keep fullscreen covering the monitor and fix the restore rect.
            // RDP connect also arrives here and may change session DPI without
            // WM_DPICHANGED (issue #4581).
            if (win) {
                ResizeFullScreenToCurrentDisplay(win);
            }
            ScheduleDpiRefreshAfterDisplayChange();
            return 0;

        case WM_SETTINGCHANGE:
            logf("WM_SETTINGCHANGE: wp=0x%x lp='%s'\n", (int)wp, lp ? ToUtf8Temp((const WCHAR*)lp) : Str());
            // Windows switched between light and dark mode: re-resolve the
            // System theme (no-op unless Theme = System)
            if (lp && str::EqI(ToUtf8Temp((const WCHAR*)lp), StrL("ImmersiveColorSet"))) {
                UpdateThemeAfterSystemColorChange();
            }
            // high contrast can be toggled at any time (Alt+Shift+PrtScr);
            // SPI_SETHIGHCONTRAST arrives here (no-op unless it changed)
            UpdateThemeAfterHighContrastChange();
        InitMouseWheelInfo:
            UpdateDeltaPerLine();

            if (win) {
                // Work area can change without WM_DISPLAYCHANGE (taskbar move,
                // some tablet rotation paths). Resize fullscreen if needed.
                ResizeFullScreenToCurrentDisplay(win);
            }
            // Logical DPI override / RDP can show up as SETTINGCHANGE as well.
            ScheduleDpiRefreshAfterDisplayChange();

            return 0;

        case WM_SYSCOLORCHANGE:
            // the default theme and high contrast mode draw in the system
            // colors, which just changed under us
            SumatraUpdateTheme();
            if (gSettings->useSysColors) {
                UpdateDocumentColors();
            }
            break;

        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL:
            if (!win) {
                break;
            }
            // the canvas never has focus, so the wheel arrives here. Home is not
            // a loaded document, but the list still scrolls (#6462)
            if (win->IsCurrentTabAbout()) {
                return SendMessageW(win->hwndCanvas, msg, wp, lp);
            }
            if (!win->IsDocLoaded()) {
                break;
            }
            if (win->AsBrowser()) {
                return win->AsBrowser()->PassUIMsg(msg, wp, lp);
            }
            ReportIf(!win->AsFixed());
            // Pass the message to the canvas' window procedure
            // (required since the canvas itself never has the focus and thus
            // never receives WM_MOUSEWHEEL messages)
            return SendMessageW(win->hwndCanvas, msg, wp, lp);

        case WM_CLOSE: {
            if (!win) {
                logf("WM_CLOSE to 0x%p, but didn't find MainWindow for it\n", hwnd);
            }
            if (CanCloseWindow(win)) {
                CloseWindow(win, true, false);
            }
            return 0;
        }

        case WM_DESTROY: {
            // WM_DESTROY is generated by windows when close button is pressed
            // or if we explicitly call DestroyWindow().
            // It might be sent as a result of File\Close, in which
            // case CloseWindow() has already been called.
            // It's also sent when a parent window (e.g. Total Commander's lister)
            // destroys our embedded window.
            GlobalHotkeysOnDestroy(hwnd);
            if (win) {
                CloseWindow(win, true, true);
            }
        } break;

        case WM_NCDESTROY:
            // a host process that was killed (e.g. Total Commander) takes our
            // embedded window with it, without WM_DESTROY
            if (win) {
                CloseWindow(win, true, true);
            }
            return DefWindowProc(hwnd, msg, wp, lp);

        case WM_QUERYENDSESSION: {
            // block logoff/shutdown while a print job runs. The reason shows
            // in the shutdown UI, where the user can wait or force it.
            // ENDSESSION_CRITICAL: the system goes down regardless
            if ((lp & ENDSESSION_CRITICAL) || !IsPrintInProgress(win)) {
                ShutdownBlockReasonDestroy(hwnd);
                return TRUE;
            }
            ShutdownBlockReasonCreate(hwnd, ToWStrTemp(Tr("Printing in progress.")).s);
            return FALSE;
        }

        case WM_ENDSESSION:
            if (wp == TRUE) {
                MarkAllDocumentsClosed();
            }
            // the forced CloseWindow below aborts any print job still running
            ScheduleSaveSettings();
            FlushScheduledSaveSettings();
            // wp is FALSE when the session end was cancelled: we keep running
            if (wp == TRUE) {
                gDontSaveSettings = true;
                gAppQuitting = true;
                CloseWindow(win, true, true);
            }
            return 0;

        case WM_DDE_INITIATE:
            if (gPluginMode) {
                break;
            }
            return OnDDEInitiate(hwnd, wp, lp);
        case WM_DDE_EXECUTE:
            return OnDDExecute(hwnd, wp, lp);
        case WM_DDE_REQUEST:
            return OnDDERequest(hwnd, wp, lp);
        case WM_DDE_TERMINATE:
            return OnDDETerminate(hwnd, wp, lp);

        case WM_COPYDATA:
            return OnCopyData(hwnd, wp, lp);

        case WM_TIMER:
            if (win && win->stressTest) {
                OnStressTestTimer(win, (int)wp);
            }
            break;

        case WM_MOUSEACTIVATE:
            if (win && win->InPresentation() && hwnd != GetForegroundWindow()) {
                return MA_ACTIVATEANDEAT;
            }
            return MA_ACTIVATE;

        case kWmTtsEvent:
            ReadAloudOnTtsEvent(win);
            return 0;
        case WM_ERASEBKGND:
            // not sure why it's needed but it causes
            // flash of caption area in choco theme when resizing sidebar
            return TRUE;

        default:
            return DefWindowProc(hwnd, msg, wp, lp);
    }
    return 0;
}

TempStr PageInfoOverlayResultTemp(Str pathTwoPages, Str pathOnePage, int* exitCodeOut) {
    str::Builder out;
    auto fail = [&](Str msg) -> Str {
        out.Append(msg);
        out.AppendChar('\n');
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    };

    if (len(pathTwoPages) == 0 || len(pathOnePage) == 0) {
        return fail(StrL("ERROR missing-paths"));
    }
    if (len(gWindows) == 0) {
        return fail(StrL("NOTREADY no-window"));
    }
    MainWindow* win = gWindows[0];
    if (!win) {
        return fail(StrL("NOTREADY no-window"));
    }

    LoadArgs args2(pathTwoPages, win);
    args2.forceReuse = true;
    args2.noSavePrefs = true;
    LoadDocument(&args2);
    if (!win->IsDocLoaded() || win->ctrl->PageCount() != 2) {
        return fail(StrL("ERROR two-page-load"));
    }

    TogglePageInfoHelper(win);
    NotificationWnd* wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (!wnd) {
        return fail(StrL("ERROR no-overlay"));
    }
    TempStr msg = NotificationGetMessageTemp(wnd);
    if (!str::Contains(msg, StrL("/ 2"))) {
        out.Append(fmt("FAIL before-reload msg=%s\n", msg));
        if (exitCodeOut) {
            *exitCodeOut = 1;
        }
        return ToStrTemp(out);
    }

    EngineBase* engine = CreateEngineFromFile(pathOnePage, nullptr, true);
    if (!engine || engine->PageCount() != 1) {
        SafeEngineRelease(&engine);
        return fail(StrL("ERROR one-page-engine"));
    }
    DocController* ctrl = CreateControllerForEngineOrFile(engine, pathOnePage, nullptr, win);
    if (!ctrl) {
        return fail(StrL("ERROR one-page-ctrl"));
    }
    LoadArgs args1(pathOnePage, win);
    args1.noSavePrefs = true;
    ReplaceDocumentInCurrentTab(&args1, ctrl, nullptr);
    if (!win->IsDocLoaded() || win->ctrl->PageCount() != 1) {
        return fail(StrL("ERROR one-page-load"));
    }
    wnd = GetNotificationForGroup(win, kNotifPageInfo);
    if (!wnd) {
        return fail(StrL("ERROR overlay-gone"));
    }
    msg = NotificationGetMessageTemp(wnd);
    bool ok = str::Contains(msg, StrL("/ 1")) && !str::Contains(msg, StrL("/ 2"));
    if (ok) {
        out.Append(fmt("OK msg=%s\n", msg));
    } else {
        out.Append(fmt("FAIL after-reload msg=%s\n", msg));
    }
    if (exitCodeOut) {
        *exitCodeOut = ok ? 0 : 1;
    }
    return ToStrTemp(out);
}

// Verifies maximized WindowState is not downgraded while a document is still
// loading, and that a plain empty/home window still may record NORMAL.
// Used by tests/issue-5529.ts.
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
    if (!win || !HwndIsVisible(win->hwndFrame)) {
        return fail(StrL("NOTREADY window-not-visible"), 2);
    }
    if (win->IsDocLoaded()) {
        return fail(StrL("NOTREADY doc-already-loaded"), 2);
    }

    int prevState = gSettings->windowState;
    // Force a non-maximized frame so the bug path is exercised: prefs say
    // maximized, but the visible window is still at restored size (as during
    // slow load). Without the #5529 guard this rewrites WindowState to NORMAL.
    if (IsZoomed(win->hwndFrame)) {
        ShowWindow(win->hwndFrame, SW_RESTORE);
    }

    // --- mid-load: keep maximized WindowState ---
    // Empty -for-testing launch has no tabs until a document is opened, so the
    // old harness (set Loading on CurrentTab) was a no-op and always "failed"
    // after the guard required WindowHasDocumentLoading. Create a temporary
    // loading document tab when needed.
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

    // --- empty home (no loading tab): may record NORMAL ---
    gSettings->windowState = WIN_STATE_MAXIMIZED;
    RememberDefaultWindowPosition(win);
    int observedEmpty = gSettings->windowState;

    gSettings->windowState = prevState;

    bool okLoading = observedLoading == WIN_STATE_MAXIMIZED;
    // Empty non-maximized frame should be allowed to write NORMAL (home-window
    // fix after #5529). If the frame is still maximized for some reason, skip.
    bool okEmpty = IsZoomed(win->hwndFrame) || observedEmpty == WIN_STATE_NORMAL;
    if (okLoading && okEmpty) {
        out.Append(fmt("OK loading preserved maximized; empty records normal\n"));
        if (exitCodeOut) {
            *exitCodeOut = 0;
        }
        return ToStrTemp(out);
    }
    if (!okLoading) {
        out.Append(fmt("FAIL loading windowState=%d expected=%d\n", observedLoading, WIN_STATE_MAXIMIZED));
    }
    if (!okEmpty) {
        out.Append(fmt("FAIL empty windowState=%d expected=%d\n", observedEmpty, WIN_STATE_NORMAL));
    }
    if (exitCodeOut) {
        *exitCodeOut = 1;
    }
    return ToStrTemp(out);
}

static void ShutdownCleanup() {
    TtsRelease();
    FreeHomePageTips();
    DestroySvgPixmapIconsCache();
    FreeImageCtxPool();
    DisconnectLastDragDataObject();

    gAllowedFileTypes.Reset();
    gAllowedLinkProtocols.Reset();
    ClearPendingNextPrevNav();
}

// return false if failed in a way that should abort the app
static NO_INLINE bool MaybeMakePluginWindow(MainWindow* win, HWND hwndParent) {
    if (!hwndParent) {
        return true;
    }
    logf("MakePluginWindow: win: 0x%p, hwndParent: 0x%p (isWindow: %d), gPluginURL: %s\n", win, hwndParent,
         (int)IsWindow(hwndParent), len(gPluginURL) == 0 ? StrL("<nulL>") : gPluginURL);
    ReportIf(!gPluginMode);

    if (!IsWindow(hwndParent)) {
        // we validated hwndParent for validity at startup but I'm seeing cases
        // in crash reports were it's not valid here
        // I assume the window went away so we just abort
        return false;
    }

    auto* hwndFrame = win->hwndFrame;

    // first SetParent as top-level window (may fail but primes the window manager)
    SetParent(hwndFrame, hwndParent);

    // strip styles and set WS_CHILD
    long ws = GetWindowLong(hwndFrame, GWL_STYLE);
    ws &= ~(WS_POPUP | WS_BORDER | WS_CAPTION | WS_THICKFRAME);
    ws |= WS_CHILD;
    SetWindowLong(hwndFrame, GWL_STYLE, ws);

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

// background brush shared by the frame and canvas window classes; must stay
// valid for as long as windows of those classes exist, deleted at exit
static HBRUSH gWinClassBgBrush = nullptr;

static bool RegisterWinClass() {
    WNDCLASSEX wcex;

    HMODULE h = GetModuleHandleW(nullptr);
    HBRUSH bgBrush = CreateSolidBrush(ThemeMainWindowBackgroundColor());
    gWinClassBgBrush = bgBrush;
    FillWndClassEx(wcex, kFrameClassName, WndProcSumatraFrame);
    // remove CS_HREDRAW | CS_VREDRAW to avoid full invalidation on every resize
    wcex.style = 0;
    wcex.hIcon = LoadIconW(h, MAKEINTRESOURCEW(GetAppIconID()));
    wcex.hbrBackground = bgBrush;
    RegisterClassEx(&wcex);

    FillWndClassEx(wcex, kCanvasClassName, WndProcCanvas);
    // remove CS_HREDRAW | CS_VREDRAW to avoid full invalidation on resize
    wcex.style = CS_DBLCLKS;
    wcex.hbrBackground = bgBrush;
    RegisterClassEx(&wcex);

    return true;
}

static bool InstanceInit() {
    auto* h = GetModuleHandleA(nullptr);
    gCursorDrag = LoadCursor(h, MAKEINTRESOURCE(IDC_CURSORDRAG));
    gBitmapReloadingCue = LoadBitmap(h, MAKEINTRESOURCE(IDB_RELOADING_CUE));
    return true;
}

static void FlagsEnterFullscreen(const Flags& flags, MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return;
    }
    if (flags.enterPresentation || flags.enterFullScreen) {
        SwitchToFullScreen(win, flags.enterPresentation);
    }
}

static void MaybeGoTo(MainWindow* win, Str destName, int pageNumber) {
    if (!win->IsDocLoaded()) {
        return;
    }
    if (destName) {
        win->linkHandler->GotoNamedDest(destName);
        return;
    }

    if (pageNumber > 0) {
        if (win->ctrl->ValidPageNo(pageNumber)) {
            win->ctrl->GoToPage(pageNumber, false);
        }
    }
}

static void MaybeStartSearch(MainWindow* win, Str searchTerm) {
    if (!win || len(searchTerm) == 0) {
        return;
    }
    StartSearchFromCommandLine(win, searchTerm);
}

// -view, -zoom and -scroll for the document the command line opened
static void ApplyStartupView(MainWindow* win, const Flags& flags) {
    if (flags.startView != DisplayMode::Automatic) {
        SwitchToDisplayMode(win, flags.startView);
    }
    if (flags.startZoom != kInvalidZoom) {
        SmartZoom(win, flags.startZoom, nullptr, false);
    }
    if ((flags.startScroll.x != -1 || flags.startScroll.y != -1) && win->AsFixed()) {
        DisplayModel* dm = win->AsFixed();
        ScrollState ss = dm->GetScrollState();
        ss.x = flags.startScroll.x;
        ss.y = flags.startScroll.y;
        dm->SetScrollState(ss);
    }
}

static MainWindow* LoadOnStartup(Str filePath, const Flags& flags, bool isFirstWin) {
    LoadArgs args(filePath, nullptr);
    args.showWin = !(flags.printDialog && flags.exitWhenDone) && !gPluginMode;
    // -new-window: each file in its own window. -new-window-tabs keeps the
    // default (one window, files as tabs).
    if (flags.inNewWindow && !flags.inNewWindowTabs) {
        args.forceNewWindow = true;
    }
    if (isFirstWin) {
        args.initialDisplayMode = flags.startView;
        args.initialZoom = flags.startZoom;
    }
    // Explorer multi-open with reuseInstance can deliver the same path via both
    // the cmdline and a DDE/COPYDATA open (and password dialogs keep gIsStartup
    // true long enough for both). Prefer the existing tab over a duplicate.
    args.activateExisting = true;
    MainWindow* win = LoadDocument(&args);
    if (!win) {
        return win;
    }

    if (isFirstWin) {
        MaybeGoTo(win, flags.namedDest, flags.pageNumber);
    }

    bool ok = MaybeMakePluginWindow(win, flags.hwndPluginParent);
    if (!ok) {
        return nullptr;
    }
    if (!win->IsDocLoaded() || !isFirstWin) {
        return win;
    }
    FlagsEnterFullscreen(flags, win);
    ApplyStartupView(win, flags);
    if (flags.forwardSearchOrigin && flags.forwardSearchLine && win->AsFixed() && win->AsFixed()->pdfSync) {
        int page;
        Vec<Rect> rects;
        TempStr srcPath = path::NormalizeTemp(flags.forwardSearchOrigin);
        int ret = win->AsFixed()->pdfSync->SourceToDoc(srcPath, flags.forwardSearchLine, 0, &page, rects);
        ShowForwardSearchResult(win, srcPath, flags.forwardSearchLine, 0, ret, page, rects);
    }
    MaybeStartSearch(win, flags.search);
    return win;
}

static void RestoreMissingTabOnStartup(MainWindow* win, TabState* state, bool deferTabUpdate) {
    if (WindowTab* tab = NewMissingSessionTab(win, state)) {
        AddTabToWindow(win, tab, deferTabUpdate);
    }
}

static void RestoreTabOnStartup(MainWindow* win, TabState* state, bool lazyLoad, bool deferTabUpdate) {
    logf("RestoreTabOnStartup: state->filePath: '%s'\n", state->filePath);
    // a lazy tab touches its file only when selected: checking every file here
    // woke each sleeping drive of the session
    bool lazyTab = lazyLoad && SettingsUseTabs();
    // except for a temporary file: one that's gone loses its tab (#6618)
    bool missing = lazyTab ? IsMissingTemporaryFile(state->filePath) : !DocumentPathExists(state->filePath);
    if (missing) {
        RestoreMissingTabOnStartup(win, state, deferTabUpdate);
        return;
    }
    LoadArgs args(state->filePath, win);
    args.noSavePrefs = true;
    args.showWin = false;
    args.tabState = state;
    args.deferTabUpdate = deferTabUpdate;
    if (!lazyLoad && SettingsUseTabs()) {
        StartLoadDocument(&args);
        return;
    }
    args.lazyLoad = lazyLoad;
    if (!LoadDocument(&args)) {
        RestoreMissingTabOnStartup(win, state, deferTabUpdate);
    }
}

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
    HANDLE hMap = nullptr;
    HWND hwnd = nullptr;
    DWORD prevProcId = 0;
    DWORD* procId = nullptr;
    bool hasPrevInst;
    DWORD lastErr = 0;
Retry:
    // use a memory mapping containing a process id as mutex
    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(DWORD), CWStrTemp(mapId));
    if (!hMap) {
        goto Error;
    }
    lastErr = GetLastError();
    hasPrevInst = (lastErr == ERROR_ALREADY_EXISTS);
    procId = (DWORD*)MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(DWORD));
    if (!procId) {
        CloseHandle(hMap);
        hMap = nullptr;
        goto Error;
    }
    if (!hasPrevInst) {
        *procId = GetCurrentProcessId();
        UnmapViewOfFile(procId);
        *hMutex = hMap;
        return nullptr;
    }

    // if the mapping already exists, find one window belonging to the original process
    prevProcId = *procId;
    UnmapViewOfFile(procId);
    CloseHandle(hMap);
    // a non-admin process can't send DDE messages to an admin process, so
    // don't return its window; retrying won't help either
    if (!CanTalkToProcess(prevProcId)) {
        return nullptr;
    }
    {
        // nullptr on Win7 / no virtual desktops -> IsWindowOnCurrentDesktop()
        // returns true for every window, so we reuse the first one as before.
        ISumatraVirtualDesktopManager* vdm = CreateVirtualDesktopManager();
        HWND otherDesktopWnd = nullptr; // a window of the prev instance, on another desktop
        while ((hwnd = FindWindowExW(HWND_DESKTOP, hwnd, kFrameClassName, nullptr)) != nullptr) {
            DWORD wndProcId;
            GetWindowThreadProcessId(hwnd, &wndProcId);
            if (wndProcId != prevProcId) {
                continue;
            }
            if (IsWindowOnCurrentDesktop(vdm, hwnd)) {
                if (vdm) {
                    vdm->Release();
                }
                AllowSetForegroundWindow(prevProcId);
                return hwnd; // reuse the window on the current desktop
            }
            otherDesktopWnd = hwnd;
        }
        if (vdm) {
            vdm->Release();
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

    // process is alive but its window isn't ready yet (startup race): retry.
    // Opening several files from Explorer in quick succession starts a process
    // for each; the first can take seconds (session restore) to show its
    // window, and giving up early leaves each file in a process of its own.
    // An owner that has been running a while without a window (-print-to,
    // closing down) won't get one, so don't wait for it.
    if (ProcessAgeMs(prevProcId) > kMaxStartingProcessAgeMs) {
        retriesLeft = std::min(retriesLeft, 3);
    }
Error:
    if (--retriesLeft < 0) {
        return nullptr;
    }
    Sleep(100);
    goto Retry;
}

// forwardSysKeys is set when hwnd is a child pane (TOC tree / edit box) whose
// Alt / F10 menu keys should be routed to the frame (see MaybeTranslateAccelerator)
static HACCEL FindAcceleratorsForHwnd(HWND hwnd, HWND* hwndAccel, bool* forwardSysKeys = nullptr) {
    if (forwardSysKeys) {
        *forwardSysKeys = false;
    }
    // Only the properties window and its children use the edit table.
    // FindPropertyWindowByHwnd() also matches the owner frame (so we can
    // find the dialog for that document); treating the frame as an edit
    // dropped Home/End (not in the edit table) while Properties stayed open
    // (issue #5971).
    if (IsHwndInPropertiesWindow(hwnd)) {
        *hwndAccel = hwnd;
        return GetAcceleratorTables(MarkupSelection::None)[1];
    }

    if (IsHwndInMergePdfWindow(hwnd)) {
        return nullptr;
    }

    HWND hwndCP = CommandPaletteHwndForAccelerator(hwnd);
    if (hwndCP) {
        *hwndAccel = hwndCP;
        return GetAcceleratorTables(MarkupSelection::None)[1];
    }

    MainWindow* win = FindMainWindowByHwnd(hwnd);
    if (!win) {
        return nullptr;
    }
    HACCEL* accTables = GetAcceleratorTables(GetMarkupSelection(win));
    HACCEL accTable = accTables[0];
    HACCEL editAccTable = accTables[1];
    HACCEL treeViewAccTable = accTables[2];
    *hwndAccel = win->hwndFrame;
    // Find bar/window are owned popups, not children of the frame. Their chrome,
    // ComboBox and inner Edit must use the edit table: F on the main table is
    // fullscreen and steals the focus Ctrl+F just gave them.
    if (hwnd != win->hwndFrame && !::IsChild(win->hwndFrame, hwnd)) {
        if (forwardSysKeys) {
            *forwardSysKeys = true;
        }
        return editAccTable;
    }
    // Edit keeps a reduced table so letters type. Tree keeps nav keys
    // (arrows, page, home/end, Enter/Space) and takes every other shortcut.
    // Every other child (Virt toolbar, tabs HWND, canvas, WebView host, …)
    // uses the main table — those windows take focus on click, and returning
    // nullptr here is why Ctrl+W stopped closing a tab after the Virt toolbar.
    WCHAR clsName[256];
    int n = GetClassNameW(hwnd, clsName, dimof(clsName));
    if (n <= 0) {
        return accTable;
    }
    // ComboBox / ComboLBox take the win32 focus (find field, history list).
    // Letters on the main table would fire (F = fullscreen) instead of typing.
    if (wstr::EqI(clsName, WC_EDITW) || wstr::EqI(clsName, WC_COMBOBOX) || wstr::EqI(clsName, L"ComboLBox")) {
        if (forwardSysKeys) {
            *forwardSysKeys = true;
        }
        return editAccTable;
    }
    if (wstr::EqI(clsName, WC_TREEVIEWW)) {
        if (forwardSysKeys) {
            *forwardSysKeys = true;
        }
        return treeViewAccTable;
    }
    return accTable;
}

// After a Ctrl/Alt+key accelerator, ignore auto-repeat of that key until it is
// released. A slow CmdFindFirst (ASan) lets Windows queue a repeat KEYDOWN F
// after Ctrl is up; F is CmdToggleFullscreen and steals find/search focus.
static WPARAM gIgnoreRepeatKey = 0;

static bool IsBrowserScrollKey(WPARAM key) {
    return key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN || key == VK_HOME || key == VK_END ||
           key == VK_PRIOR || key == VK_NEXT;
}

static bool MaybeTranslateAccelerator(MSG& msg) {
    // TODO: why mouse events?
    bool doAccels = ((msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST) ||
                     (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST));
    if (!doAccels) {
        return false;
    }

    if (msg.message == WM_KEYUP || msg.message == WM_SYSKEYUP) {
        if (gIgnoreRepeatKey && msg.wParam == gIgnoreRepeatKey) {
            gIgnoreRepeatKey = 0;
        }
        // releasing Shift finishes a keyboard selection; the highlighter turns it
        // into a highlight the way a mouse-up does
        if (msg.wParam == VK_SHIFT || msg.wParam == VK_LSHIFT || msg.wParam == VK_RSHIFT) {
            SelectTextWithKeyboardOnKeyUp(FindMainWindowByHwnd(msg.hwnd), (int)msg.wParam);
        }
    } else if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
        if (gIgnoreRepeatKey && msg.wParam == gIgnoreRepeatKey) {
            // bit 30: key was already down (auto-repeat), not a new press
            bool repeat = (msg.lParam & (1L << 30)) != 0;
            if (repeat && !IsCtrlPressed() && !IsAltPressed()) {
                return true;
            }
            if (!repeat) {
                gIgnoreRepeatKey = 0;
            }
        }
    }

    // Explorer Quick Look overlay: Space/Esc close, Left/Right change file.
    if (msg.message == WM_KEYDOWN) {
        MainWindow* qlWin = FindMainWindowByHwnd(msg.hwnd);
        if (qlWin && qlWin->isQuickLook) {
            WPARAM key = msg.wParam;
            if (key == VK_LEFT || key == VK_RIGHT || key == VK_ESCAPE || key == VK_SPACE || key == VK_PRIOR ||
                key == VK_NEXT) {
                return false;
            }
        }
    }

    // Arrows, Home/End and PageUp/PageDown normally accelerate to scroll /
    // go-to-page commands. While the keyboard selection caret is up they move
    // the caret instead, so skip the accelerator and let FrameOnKeydown see the
    // key (issues #4684, #4116).
    if (msg.message == WM_KEYDOWN && !IsAltPressed()) {
        WPARAM key = msg.wParam;
        bool isCaretKey = key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN || key == VK_HOME ||
                          key == VK_END || key == VK_PRIOR || key == VK_NEXT;
        if (isCaretKey && SelectTextWithKeyboardActive(FindMainWindowByHwnd(msg.hwnd))) {
            return false;
        }
    }

    // Enter/Space scroll via accelerators; during ink/polyline they finish
    // the drawing. Consume them here so IsDialogMessage cannot steal them.
    if (msg.message == WM_KEYDOWN && !IsCtrlPressed() && !IsShiftPressed() && !IsAltPressed()) {
        WPARAM key = msg.wParam;
        MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
        if (AnnotationPlacementOnKeyDown(win, key)) {
            return true;
        }
        if (ReadingAutoScrollOnKey(win, (int)key, IsCtrlPressed(), IsShiftPressed(), IsAltPressed())) {
            return true;
        }
    }

    if (msg.message == WM_KEYDOWN && !IsAltPressed()) {
        MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
        if (ReadingBarOnKey(win, msg.wParam)) {
            return true;
        }
    }

    // Edit Page Content: Delete, arrows, Enter, F2 and Esc go to the mode, not
    // to the shortcuts. Only for the canvas / frame: the retype box is an edit
    // control with keys of its own.
    if (msg.message == WM_KEYDOWN) {
        MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
        bool isFrameOrCanvas = win && (msg.hwnd == win->hwndFrame || msg.hwnd == win->hwndCanvas);
        if (isFrameOrCanvas && ContentEditWantsKey(win, (int)msg.wParam, IsCtrlPressed(), IsAltPressed()) &&
            ContentEditOnKey(win, (int)msg.wParam, IsShiftPressed())) {
            return true;
        }
    }

    // Vimium-style link hints: letter keys type the hint, so skip letter
    // accelerators ('a' = highlight, 'n' = next page, …). Ctrl/Alt/Shift
    // shortcuts still work (Shift+F toggles the mode off). Issue #6019.
    if (msg.message == WM_KEYDOWN && !IsCtrlPressed() && !IsAltPressed() && !IsShiftPressed()) {
        if (KeyboardLinkFollowingCapturesKey(FindMainWindowByHwnd(msg.hwnd), (int)msg.wParam)) {
            return false;
        }
    }

    // Up / Down in the focused thumbnails panel go through its pages
    if (msg.message == WM_KEYDOWN && ThumbnailsTakeKey(FindMainWindowByHwnd(msg.hwnd), msg.hwnd, msg.wParam)) {
        return false;
    }

    // arrows nudge a selected annotation instead of scrolling. Only for the
    // canvas / frame: the in-place text editor keeps its caret keys
    if (msg.message == WM_KEYDOWN && !IsCtrlPressed() && !IsAltPressed()) {
        MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
        bool isFrameOrCanvas = win && (msg.hwnd == win->hwndFrame || msg.hwnd == win->hwndCanvas);
        if (isFrameOrCanvas && NudgeSelectedAnnotation(win, msg.wParam)) {
            return true;
        }
    }

    // Shift+arrows normally accelerate to scroll. When a PDF text selection is
    // active, skip the accelerator so FrameOnKeydown can extend the selection
    // via TextSelection::ExtendBy (issue #5814).
    if (msg.message == WM_KEYDOWN && IsShiftPressed() && !IsCtrlPressed() && !IsAltPressed()) {
        WPARAM key = msg.wParam;
        if (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN) {
            MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
            if (win && win->AsFixed() && win->AsFixed()->textSelection &&
                win->AsFixed()->textSelection->result.len > 0) {
                return false;
            }
        }
    }

    // On the home page the arrows, Enter and Del drive the keyboard selection of
    // the file list (issue #1136) rather than scrolling / other accelerators.
    // Send them to the canvas, which is where that's handled. The search box is
    // an edit control, so it keeps its own keys.
    if (msg.message == WM_KEYDOWN && !IsCtrlPressed() && !IsShiftPressed() && !IsAltPressed()) {
        WPARAM key = msg.wParam;
        if (key == VK_ESCAPE) {
            MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
            if (win && (msg.hwnd == win->hwndFrame || msg.hwnd == win->hwndCanvas) && win->IsCurrentTabAbout() &&
                HomePageClearSelection(win)) {
                return true;
            }
        }
        bool isNavKey =
            key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN || key == VK_RETURN || key == VK_DELETE;
        if (isNavKey) {
            MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
            // only for the frame / canvas: the search box needs its own arrows
            // for caret movement (it handles Down itself, to enter the list)
            bool isFrameOrCanvas = win && (msg.hwnd == win->hwndFrame || msg.hwnd == win->hwndCanvas);
            if (isFrameOrCanvas && win->IsCurrentTabAbout() && win->hwndCanvas) {
                msg.hwnd = win->hwndCanvas;
                return false;
            }
        }
    }

    // In an HTML / Markdown / CHM tab the arrows, Home/End and PageUp/PageDown
    // scroll the page, as they do when the browser itself has the focus. Their
    // accelerators flip pages, so let FrameOnKeydown forward them (#6419).
    if (msg.message == WM_KEYDOWN && !IsCtrlPressed() && !IsShiftPressed() && !IsAltPressed()) {
        MainWindow* win = FindMainWindowByHwnd(msg.hwnd);
        bool isFrameOrCanvas = win && (msg.hwnd == win->hwndFrame || msg.hwnd == win->hwndCanvas);
        if (isFrameOrCanvas && IsBrowserDocController(win->ctrl) && IsBrowserScrollKey(msg.wParam)) {
            return false;
        }
        // the hex view scrolls with them; send them to the canvas, where it lives
        WindowTab* tab = isFrameOrCanvas ? win->CurrentTab() : nullptr;
        if (tab && tab->IsHexTab() && IsBrowserScrollKey(msg.wParam)) {
            msg.hwnd = win->hwndCanvas;
            return false;
        }
    }

    HWND hwndAccel;
    bool forwardSysKeys = false;
    HACCEL accels = FindAcceleratorsForHwnd(msg.hwnd, &hwndAccel, &forwardSysKeys);
    if (!accels) {
        return false;
    }
    bool isChordKey = (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) &&
                      (IsCtrlPressed() || IsAltPressed()) && msg.wParam != VK_CONTROL && msg.wParam != VK_MENU &&
                      msg.wParam != VK_SHIFT;
    if (isChordKey) {
        gIgnoreRepeatKey = msg.wParam;
    }
    if (TranslateAcceleratorW(hwndAccel, accels, &msg)) {
        return true;
    }
    if (isChordKey) {
        gIgnoreRepeatKey = 0;
    }
    // Alt+<mnemonic> / F10 open the menu bar, but those aren't in the accelerator
    // tables; when focus is on a child pane (TOC tree / edit box) the control
    // would swallow them. Retarget the system-key messages to the frame so its
    // menu still responds (issue #4614). Retargeting before TranslateMessage()
    // also makes the generated WM_SYSCHAR go to the frame.
    // Alt+Up / Alt+Down aren't for the menu: they open and close a combo's list.
    bool isComboKey = msg.message != WM_SYSCHAR && (msg.wParam == VK_DOWN || msg.wParam == VK_UP);
    if (forwardSysKeys && !isComboKey &&
        (msg.message == WM_SYSKEYDOWN || msg.message == WM_SYSKEYUP || msg.message == WM_SYSCHAR)) {
        msg.hwnd = hwndAccel;
    }
    return false;
}

// Resets the temp allocator (done once per message-loop iteration) and tracks a
// global high-water mark of its per-iteration allocation count and peak bytes.
// Whenever a new max is reached, logs both so we can size the temp allocator.
static void ResetTempArenaWithLogging() {
    Arena* a = GetTempArena();
    static u64 gMaxAllocs = 0;
    static u64 gPeakBytes = 0;
    u64 nAllocs = a->nAllocsSinceReset;
    u64 peakBytes = a->peakBytesSinceReset;
    bool isNewMax = false;
    if (nAllocs > gMaxAllocs) {
        gMaxAllocs = nAllocs;
        isNewMax = true;
    }
    if (peakBytes > gPeakBytes) {
        gPeakBytes = peakBytes;
        isNewMax = true;
    }
    if (isNewMax) {
        logf("temp allocator new max: %s allocations, peak %s bytes (%s)\n",
             str::FormatNumWithThousandSepTemp((i64)gMaxAllocs), str::FormatNumWithThousandSepTemp((i64)gPeakBytes),
             FormatSizeCompactTemp(gPeakBytes));
    }
    ResetTempArena();
}

static int RunMessageLoop() {
    MSG msg;

    while (GetMessage(&msg, nullptr, 0, 0)) {
        if (TranslateTipPreTranslate(msg)) {
            continue;
        }
        if (PreTranslateMessage(msg)) {
            continue;
        }

        if (MaybeTranslateAccelerator(msg)) continue;
        HWND hwndDialog = GetCurrentModelessDialog();
        if (hwndDialog && IsDialogMessage(hwndDialog, &msg)) {
            // DbgLogMsg("dialog: ", msg.hwnd, msg.message, msg.wParam, msg.lParam);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessage(&msg);
        ResetTempArenaWithLogging();
    }

    return (int)msg.wParam;
}

static void FreeLibsumatrapdfDll();

static void ShutdownCommon() {
    PlatformFontDestroy();
    uitask::Destroy();
    FreeLibsumatrapdfDll();
    UninstallCrashHandler();
}

// -window-pos stands in for the remembered position: code that has to know
// the window's shape before it's on screen reads it from here
// (EbookLayoutAspectForWindow), and a remembered maximized state would
// otherwise ignore the rectangle we were given
void ApplyWindowPosFlag(const Flags& i) {
    if (i.windowPos.IsEmpty()) {
        return;
    }
    gSettings->windowPos = i.windowPos;
    gSettings->windowState = WIN_STATE_NORMAL;
}

// we're in installer mode if the name of the executable
// has "install" string in it e.g. SumatraPDF-installer.exe
static bool ExeHasNameOfInstaller() {
    TempStr exePath = GetSelfExePathTemp();
    TempStr exeName = path::GetBaseNameTemp(exePath);
    if (str::ContainsI(exeName, StrL("uninstall"))) {
        return false;
    }
    return str::ContainsI(exeName, StrL("install"));
}

static bool ExeHasNameOfStoreInstaller() {
    TempStr exePath = GetSelfExePathTemp();
    TempStr exeName = path::GetBaseNameTemp(exePath);
    return str::ContainsI(exeName, StrL("install-store"));
}

// Uncompressed size of libsumatrapdf.dll in IDR_EMBEDDED_PAK, or -1 if the entry
// is missing (static build). Cached after the first call (-2 = uncached).
static i64 GetEmbeddedLibsumatrapdfSize() {
    static i64 size = -2;
    if (size != -2) {
        return size;
    }
    size = -1;

    lzma::SimpleArchive* archive = GetEmbeddedArchive();
    if (!archive) {
        return size;
    }
    int idx = lzma::GetIdxFromName(archive, StrL("libsumatrapdf.dll"));
    if (idx >= 0) {
        size = (i64)archive->files[idx].uncompressedSize;
    }
    return size;
}

static bool HasEmbeddedLibsumatrapdf() {
    return GetEmbeddedLibsumatrapdfSize() >= 0;
}

bool CanInstallPortable() {
    return CanConvertPortable() && HasEmbeddedLibsumatrapdf();
}

bool CanConfigureFileAssociations() {
    if (gPluginMode || gIsStoreBuild || !HasPermission(Perm::DiskAccess | Perm::RegistryAccess)) {
        return false;
    }
    TempStr dir = GetExistingInstallationDirTemp();
    return len(dir) > 0 && path::IsSame(GetSelfExePathTemp(), path::JoinTemp(dir, Str(kExeName)));
}

static bool IsInstallerAndNamedAsSuch() {
    if (!HasEmbeddedLibsumatrapdf()) {
        return false;
    }
    return ExeHasNameOfInstaller();
}

static bool IsInstallerButNotInstalled() {
    if (!HasEmbeddedLibsumatrapdf()) {
        return false;
    }
    return !IsOurExeInstalled();
}

// we delay load libsumatrapdf.dll but it seems in some cases it fails to load
// as seen in crash reports
// here I'm trying to explicitly LoadLibrary() to hopefully fix that
// if not, at least I can add logging to figure out why it fails
constexpr int kBtnIdLearnMore = 100;
static Str kFailedToLoadURL() {
    return StrL("https://www.sumatrapdfreader.org/docs/Failed-to-load-libmupdf");
}

static HRESULT CALLBACK LoadLibsumatrapdfDialogCallback(HWND /*hwnd*/, UINT msg, WPARAM wParam, LPARAM lParam,
                                                        LONG_PTR /*lpRefData*/) {
    switch (msg) {
        case TDN_HYPERLINK_CLICKED: {
            LaunchBrowser(ToUtf8Temp(WStr((wchar_t*)lParam)));
            break;
        }
        case TDN_BUTTON_CLICKED:
            if ((int)wParam == kBtnIdLearnMore) {
                LaunchBrowser(kFailedToLoadURL());
                return S_FALSE; // don't close the dialog
            }
            break;
    }
    return S_OK;
}

// if true, and libsumatrapdf.dll is not next to the exe, extract it to the build data
// dir and load from there (portable / single-exe). if false, only try next to
// the exe; missing dll is handled by ForceRunningAsInstaller.
static bool gSingleExe = true;

static HMODULE gLibsumatrapdfDll = nullptr;
// Last LoadLibrary(Ex) failure for libsumatrapdf.dll (0 if none / size mismatch skip).
static DWORD gLibsumatrapdfLastLoadError = 0;

static void FreeLibsumatrapdfDll() {
    if (gLibsumatrapdfDll) {
        FreeLibrary(gLibsumatrapdfDll);
        gLibsumatrapdfDll = nullptr;
    }
}

// Errors commonly seen when antivirus is scanning / locking a just-written DLL
// (debug reports e.g. 8bfd12791000001 with err=87 after successful extract).
static bool IsLibsumatrapdfAvRaceError(DWORD err) {
    return err == ERROR_INVALID_PARAMETER     // 87 — sometimes returned by AV hooks
           || err == ERROR_ACCESS_DENIED      // 5
           || err == ERROR_SHARING_VIOLATION; // 32
}

// Windows Application Control (WDAC / AppLocker / Smart App Control) refused
// LoadLibrary — file is on disk but policy blocks execution. e.g. debug report
// 8c09d3b87000001 with err=4551 ("An Application Control policy has blocked this file.").
// Older SDKs lack these Smart App Control / System Integrity error codes.
#ifndef ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION
constexpr DWORD ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION = 4551L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_MALICIOUS
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_MALICIOUS = 4556L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_PUA
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_PUA = 4557L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_DANGEROUS_EXT
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_DANGEROUS_EXT = 4558L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_OFFLINE
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_OFFLINE = 4559L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_UNFRIENDLY_FILE
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_UNFRIENDLY_FILE = 4580L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_UNATTAINABLE
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_UNATTAINABLE = 4581L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_REPUTATION_EXPLICIT_DENY_FILE
constexpr DWORD ERROR_SYSTEM_INTEGRITY_REPUTATION_EXPLICIT_DENY_FILE = 4582L;
#endif
#ifndef ERROR_SYSTEM_INTEGRITY_WHQL_NOT_SATISFIED
constexpr DWORD ERROR_SYSTEM_INTEGRITY_WHQL_NOT_SATISFIED = 4583L;
#endif
static bool IsLibsumatrapdfAppControlError(DWORD err) {
    switch (err) {
        case ERROR_ACCESS_DISABLED_BY_POLICY:                      // 1260 — AppLocker / SRP
        case ERROR_SYSTEM_INTEGRITY_POLICY_VIOLATION:              // 4551
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_MALICIOUS:          // 4556
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_PUA:                // 4557
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_DANGEROUS_EXT:      // 4558
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_OFFLINE:            // 4559
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_UNFRIENDLY_FILE:    // 4580
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_UNATTAINABLE:       // 4581
        case ERROR_SYSTEM_INTEGRITY_REPUTATION_EXPLICIT_DENY_FILE: // 4582
        case ERROR_SYSTEM_INTEGRITY_WHQL_NOT_SATISFIED:            // 4583
            return true;
        default:
            return false;
    }
}

static void LogLibsumatrapdfFileStateAfterLoadFail(Str path, DWORD err) {
    i64 sizeAfter = file::GetSize(path);
    bool existsAfter = file::Exists(path);
    logf("LoadLibsumatrapdfFromFile: after fail path='%s' stillExists=%d size=%lld err=%u\n", path, (int)existsAfter,
         (long long)sizeAfter, err);
    if (existsAfter) {
        DWORD attrs = path::GetCachedAttributes(path);
        logf("LoadLibsumatrapdfFromFile: after fail attrs=0x%x\n", attrs);
    } else {
        // Typical when AV quarantines the DLL right after extract
        logf("LoadLibsumatrapdfFromFile: file missing after LoadLibrary fail (possible AV quarantine)\n");
    }
}

// Load libsumatrapdf.dll from path only if the file size matches expectedSize (the
// embedded/installer copy). Skips mismatched leftover DLLs from other builds.
// useLoadLibraryEx: LoadLibraryExW with LOAD_WITH_ALTERED_SEARCH_PATH (helps
// when AV hooks plain LoadLibrary, and for dependency search next to the DLL).
// Third-party shell property handlers that crash inside our process. The file
// dialogs load them on a shell thread for the files of the folder they show.
static const struct {
    const char* ext;
    const char* dllName;
} gCrashingPropertyHandlers[] = {
    // Cuminas DjVu Shell Extension Pack (2017): heap corruption (crash 2026-11-26-19-15-b1fd)
    {".djvu", "djvupropstr.dll"},
    {".djv", "djvupropstr.dll"},
};

static void BlockCrashingShellExtensions() {
    for (auto& h : gCrashingPropertyHandlers) {
        TempStr key = str::JoinTemp(
            StrL("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\PropertySystem\\PropertyHandlers\\"), Str(h.ext));
        TempStr clsidStr = ReadRegStrTemp(HKEY_LOCAL_MACHINE, key, {});
        if (len(clsidStr) == 0) {
            continue;
        }
        key = str::JoinTemp(StrL("CLSID\\"), clsidStr, StrL("\\InprocServer32"));
        TempStr dll = ReadRegStrTemp(HKEY_CLASSES_ROOT, key, {});
        // the path can be quoted
        if (str::EndsWith(dll, StrL("\""))) {
            dll.len--;
        }
        TempStr suffix = str::JoinTemp(StrL("\\"), Str(h.dllName));
        if (!str::EqI(dll, Str(h.dllName)) && !str::EndsWithI(dll, suffix)) {
            continue;
        }
        CLSID clsid;
        if (FAILED(CLSIDFromString(CWStrTemp(clsidStr), &clsid))) {
            continue;
        }
        bool ok = BlockComClass(clsid);
        logf("BlockCrashingShellExtensions: '%s' for %s, blocked: %d\n", dll, Str(h.ext), (int)ok);
    }
}

static bool LoadLibsumatrapdfFromFile(Str path, i64 expectedSize, bool useLoadLibraryEx = false) {
    i64 realSize = file::GetSize(path);
    if (realSize != expectedSize) {
        if (realSize >= 0) {
            logf("LoadLibsumatrapdfFromFile: skip '%s' (size %lld, expected %lld)\n", path, (long long)realSize,
                 (long long)expectedSize);
        }
        return false;
    }
    const WCHAR* wpath = CWStrTemp(path);
    if (useLoadLibraryEx) {
        gLibsumatrapdfDll = LoadLibraryExW(wpath, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    } else {
        gLibsumatrapdfDll = LoadLibraryW(wpath);
    }
    if (!gLibsumatrapdfDll) {
        // capture before logf, which can overwrite GetLastError
        DWORD err = GetLastError();
        gLibsumatrapdfLastLoadError = err;
        if (useLoadLibraryEx) {
            logf("LoadLibsumatrapdfFromFile: failed to load '%s' (LoadLibraryExW) err=%u\n", path, err);
        } else {
            logf("LoadLibsumatrapdfFromFile: failed to load '%s' err=%u\n", path, err);
        }
        LogLastError(err);
        // Log whether the file still exists — AV often deletes/quarantines it
        // between a successful write and LoadLibrary (see debug reports).
        LogLibsumatrapdfFileStateAfterLoadFail(path, err);
        SetLastError(err); // so callers' GetLastError() still see LoadLibrary's error
        return false;
    }
    gLibsumatrapdfLastLoadError = 0;
    if (useLoadLibraryEx) {
        logf("LoadLibsumatrapdf: loaded '%s' (LoadLibraryExW)\n", path);
    } else {
        logf("LoadLibsumatrapdf: loaded '%s'\n", path);
    }
    return true;
}

// LoadLibraryW with short retry, optional longer AV-race backoff, then
// LoadLibraryExW. justWritten: we extracted the DLL moments ago (AV most active).
// Missing / wrong-size files fail immediately — no Sleep. Sleeps are only for real
// LoadLibrary failures (AV race). Otherwise portable startup pays ~1s every launch
// when the DLL is not next to the exe (issue #5849).
static bool LoadLibsumatrapdfFromFileRobust(Str path, i64 expectedSize, bool justWritten = false) {
    i64 realSize = file::GetSize(path);
    // a just-written file can read as size 0 for a moment (AV / a file system
    // filter still has it): seen right after a successful write
    static const int kSizeWaitMs[] = {500, 1000, 2000};
    for (int i = 0; justWritten && realSize != expectedSize && i < dimofi(kSizeWaitMs); i++) {
        logf("LoadLibsumatrapdfFromFileRobust: just written '%s' has size %lld, expected %lld, waiting %dms\n", path,
             (long long)realSize, (long long)expectedSize, kSizeWaitMs[i]);
        Sleep(kSizeWaitMs[i]);
        realSize = file::GetSize(path);
    }
    if (realSize != expectedSize) {
        if (justWritten || realSize >= 0) {
            logf("LoadLibsumatrapdfFromFileRobust: not loading '%s': size %lld, expected %lld (lastError=%u)\n", path,
                 (long long)realSize, (long long)expectedSize, GetLastError());
        }
        return false;
    }

    if (LoadLibsumatrapdfFromFile(path, expectedSize)) {
        return true;
    }

    logf("LoadLibsumatrapdfFromFileRobust: retry after 1s '%s'\n", path);
    Sleep(1000);
    if (LoadLibsumatrapdfFromFile(path, expectedSize)) {
        return true;
    }

    // Longer backoff when AV may still be scanning a just-written DLL
    // (errors 5 / 32 / 87 are common in those reports).
    DWORD err = gLibsumatrapdfLastLoadError;
    if (justWritten || IsLibsumatrapdfAvRaceError(err)) {
        static const int kAvBackoffMs[] = {2000, 3000, 5000};
        for (int waitMs : kAvBackoffMs) {
            logf("LoadLibsumatrapdfFromFileRobust: AV-race retry after %dms (err=%u) '%s'\n", waitMs, err, path);
            Sleep(waitMs);
            if (LoadLibsumatrapdfFromFile(path, expectedSize)) {
                return true;
            }
            err = gLibsumatrapdfLastLoadError;
        }
    }

    logf("LoadLibsumatrapdfFromFileRobust: trying LoadLibraryExW '%s'\n", path);
    if (LoadLibsumatrapdfFromFile(path, expectedSize, true)) {
        return true;
    }

    if (justWritten || IsLibsumatrapdfAvRaceError(gLibsumatrapdfLastLoadError)) {
        logf("LoadLibsumatrapdfFromFileRobust: final AV-race LoadLibraryExW after 3s '%s'\n", path);
        Sleep(3000);
        return LoadLibsumatrapdfFromFile(path, expectedSize, true);
    }
    return false;
}

// Extract embedded libsumatrapdf.dll into dir (if size mismatches), then load with
// retry / LoadLibraryExW. Used for single-exe portable layout.
static bool ExtractAndLoadLibsumatrapdfRobust(Str dir, bool extract) {
    if (len(dir) == 0) {
        return false;
    }
    i64 expectedSize = GetEmbeddedLibsumatrapdfSize();
    if (expectedSize < 0) {
        return false;
    }
    TempStr path = path::JoinTemp(dir, StrL("libsumatrapdf.dll"));
    i64 realSize = file::GetSize(path);
    bool justWritten = false;
    if (realSize != expectedSize) {
        if (realSize >= 0) {
            logf("ExtractAndLoadLibsumatrapdfRobust: overwriting '%s' (size %lld, expected %lld)\n", path,
                 (long long)realSize, (long long)expectedSize);
        }
        if (!extract) {
            // No DLL (or wrong build) here and we must not write — try next candidate.
            return false;
        }
        if (!ExtractLibsumatrapdfToDir(dir)) {
            logf("ExtractAndLoadLibsumatrapdfRobust: ExtractLibsumatrapdfToDir failed for '%s'\n", dir);
            // the size check above can fail for a moment while the dll is there and
            // loaded by other instances, which then makes the write fail
            realSize = file::GetSize(path);
            if (realSize != expectedSize) {
                return false;
            }
            logf("ExtractAndLoadLibsumatrapdfRobust: '%s' has the expected size, loading it\n", path);
        } else {
            justWritten = true;
        }
    }
    return LoadLibsumatrapdfFromFileRobust(path, expectedSize, justWritten);
}

// Log as much as we can about a failed load; ends up in the debug report via gLogBuf.
static void LogLibsumatrapdfLoadFailureDiagnostics(Str selfDir, Str buildDir, i64 expectedSize, DWORD lastErr) {
    TempStr exePath = GetSelfExePathTemp();
    logf("LoadLibsumatrapdf FAILED: lastError=%u (0x%x) gSingleExe=%d expectedSize=%lld\n", lastErr, lastErr,
         (int)gSingleExe, (long long)expectedSize);
    logf("LoadLibsumatrapdf FAILED: exe='%s'\n", exePath);
    logf("LoadLibsumatrapdf FAILED: selfDir='%s'\n", selfDir);
    logf("LoadLibsumatrapdf FAILED: buildDir='%s'\n", buildDir);
    logf("LoadLibsumatrapdf FAILED: gLibsumatrapdfDll=%p\n", (void*)gLibsumatrapdfDll);

    auto logDllCandidate = [](Str dir, Str label) {
        if (len(dir) == 0) {
            logf("LoadLibsumatrapdf FAILED: %s dir is null\n", label);
            return;
        }
        TempStr path = path::JoinTemp(dir, StrL("libsumatrapdf.dll"));
        i64 size = file::GetSize(path);
        bool exists = file::Exists(path);
        logf("LoadLibsumatrapdf FAILED: %s path='%s' exists=%d size=%lld\n", label, path, (int)exists, (long long)size);
        if (exists) {
            DWORD attrs = path::GetCachedAttributes(path);
            logf("LoadLibsumatrapdf FAILED: %s attrs=0x%x\n", label, attrs);
        }
    };
    logDllCandidate(selfDir, StrL("selfDir"));
    logDllCandidate(buildDir, StrL("buildDir"));

    // FormatMessage for the last LoadLibrary error when available
    if (lastErr != 0) {
        WCHAR* msgBuf = nullptr;
        DWORD n =
            FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                           nullptr, lastErr, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), (LPWSTR)&msgBuf, 0, nullptr);
        if (n > 0 && msgBuf) {
            logf("LoadLibsumatrapdf FAILED: FormatMessage: %s\n", ToUtf8Temp(WStr(msgBuf)));
            LocalFree(msgBuf);
        }
    }
}

static bool LoadLibsumatrapdf(bool showErrorDialog) {
    // Static-linked builds (SumatraPDF-static) do
    // not embed/delay-load libsumatrapdf.dll — MuPDF is already in the exe image.
    // HasEmbeddedLibsumatrapdf() is false when IDR_EMBEDDED_PAK has no libsumatrapdf.dll entry.
    if (!HasEmbeddedLibsumatrapdf()) {
        logf("LoadLibsumatrapdf: no embedded libsumatrapdf.dll (static build); nothing to load\n");
        return true;
    }

    i64 expectedSize = GetEmbeddedLibsumatrapdfSize();
    Str selfDir = GetSelfExeDirTemp();
    Str buildDir = GetSumatraBuildSpecificDirTemp();
    logf("LoadLibsumatrapdf: start expectedSize=%lld gSingleExe=%d selfDir='%s' buildDir='%s'\n",
         (long long)expectedSize, (int)gSingleExe, selfDir, buildDir);

    // prefer existing libsumatrapdf.dll next to the exe (installer layout)
    if (ExtractAndLoadLibsumatrapdfRobust(selfDir, false)) {
        return true;
    }

    // Portable / single-exe: extract + robust load from build data dir, then
    // from the exe directory (in case AppData is blocked by AV).
    if (gSingleExe) {
        if (ExtractAndLoadLibsumatrapdfRobust(buildDir, true)) {
            return true;
        }
        if (ExtractAndLoadLibsumatrapdfRobust(selfDir, true)) {
            return true;
        }
    }

    // A later attempt can fail while an earlier LoadLibrary still holds a handle.
    if (gLibsumatrapdfDll) {
        logf("LoadLibsumatrapdf: gLibsumatrapdfDll already set after attempts; treating as success\n");
        return true;
    }

    DWORD err = gLibsumatrapdfLastLoadError ? gLibsumatrapdfLastLoadError : GetLastError();
    LogLibsumatrapdfLoadFailureDiagnostics(selfDir, buildDir, expectedSize, err);

    // upload a debug report (pre-release); the log (paths/sizes/errors) is the payload
    _uploadDebugReport(StrL("LoadLibsumatrapdf failed"), StrL(FILE_LINE), false);

    if (!showErrorDialog) {
        // e.g. -print-to ... -silent invoked by another program:
        // a modal dialog would hang the caller
        return false;
    }

    // Keep this English-only: we may fail before translations / UI language load.
    TempStr msg;
    if (IsLibsumatrapdfAppControlError(err)) {
        msg = fmt(
            R"(SumatraPDF failed to load libsumatrapdf.dll (error code %d).

Windows Application Control blocked the file (WDAC, AppLocker, or Smart App Control). The DLL is present on disk but the OS policy will not allow it to load.

Try:
• Settings → Privacy & security → Windows Security → App & browser control: check Smart App Control and reputation-based protection
• If this is a work or school PC, ask IT to allowlist SumatraPDF.exe and libsumatrapdf.dll
• Unblock the files (right-click → Properties → Unblock) if they show "downloaded from the Internet"
• Move the portable folder out of Downloads and try again, or install from the official website

For more information see <a href="%s">Failed to load libsumatrapdf.dll</a>.)",
            (int)err, kFailedToLoadURL());
    } else {
        msg = fmt(
            R"(SumatraPDF failed to load libsumatrapdf.dll (error code %d).

This is often caused by antivirus software blocking or quarantining libsumatrapdf.dll when SumatraPDF extracts it.

Try:
• Add an exclusion for the SumatraPDF folder and %%LocalAppData%%\SumatraPDF-data
• Temporarily disable real-time antivirus protection, then start SumatraPDF again
• Re-download SumatraPDF from the official website

For more information see <a href="%s">Failed to load libsumatrapdf.dll</a>.)",
            (int)err, kFailedToLoadURL());
    }

    TASKDIALOG_BUTTON buttons[2];
    buttons[0].nButtonID = IDOK;
    buttons[0].pszButtonText = L"Ok";
    buttons[1].nButtonID = kBtnIdLearnMore;
    buttons[1].pszButtonText = L"Learn more";

    TASKDIALOGCONFIG dialogConfig{};
    TASKDIALOG_FLAGS flags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_ENABLE_HYPERLINKS;
    if (trans::IsCurrLangRtl()) {
        flags |= TDF_RTL_LAYOUT;
    }
    dialogConfig.cbSize = sizeof(TASKDIALOGCONFIG);
    dialogConfig.pszWindowTitle = L"SumatraPDF";
    dialogConfig.pszMainInstruction = L"Failed to load libsumatrapdf.dll";
    dialogConfig.pszContent = CWStrTemp(msg);
    dialogConfig.nDefaultButton = IDOK;
    dialogConfig.dwFlags = flags;
    dialogConfig.pfCallback = LoadLibsumatrapdfDialogCallback;
    dialogConfig.pButtons = buttons;
    dialogConfig.cButtons = 2;
    dialogConfig.pszMainIcon = TD_ERROR_ICON;

    TaskDialogIndirect(&dialogConfig, nullptr, nullptr, nullptr);
    return false;
}

// TODO: maybe could set font on TDN_CREATED to Consolas, to better show the message
static HRESULT CALLBACK TaskdialogHandleLinkscallback(HWND /*hwnd*/, UINT msg, WPARAM /*wParam*/, LPARAM lParam,
                                                      LONG_PTR /*lpRefData*/) {
    switch (msg) {
        case TDN_HYPERLINK_CLICKED:
            LaunchBrowser(ToUtf8Temp(WStr((wchar_t*)lParam)));
            break;
    }
    return S_OK;
}

// !gSingleExe (installer build): a single exe is both an installer and the app
// (once libsumatrapdf.dll has been extracted next to it). If we don't find
// libsumatrapdf.dll alongside us, assume this is the installer. If it's present but a
// different size than ours, it's a damaged installation.
static bool ForceRunningAsInstaller() {
    if (!HasEmbeddedLibsumatrapdf()) {
        // this is not a version that needs libsumatrapdf.dll
        return false;
    }

    i64 expectedSize = GetEmbeddedLibsumatrapdfSize();
    ReportIf(expectedSize < 0);
    if (expectedSize < 0) {
        // shouldn't happen
        return false;
    }

    TempStr dir = GetSelfExeDirTemp();
    TempStr path = path::JoinTemp(dir, StrL("libsumatrapdf.dll"));
    auto realSize = file::GetSize(path);
    if (realSize < 0) {
        return true;
    }
    if (realSize == expectedSize) {
        return false;
    }

    Str corruptedInstallationConsole = StrL(R"(
Looks like corrupted installation of SumatraPDF.

Learn more at https://www.sumatrapdfreader.org/docs/Corrupted-installation
)");
    Str corruptedInstallation = StrL(R"(Looks like corrupted installation of SumatraPDF.
)");
    bool ok = RedirectIOToExistingConsole();
    if (ok) {
        // if we're launched from console, print help to consle window
        printf("%s", corruptedInstallationConsole.s);
    }

    const auto* title = L"SumatraPDF installer";
    TASKDIALOGCONFIG dialogConfig{};

    DWORD flags =
        TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_ENABLE_HYPERLINKS | TDF_POSITION_RELATIVE_TO_WINDOW;
    if (trans::IsCurrLangRtl()) {
        flags |= TDF_RTL_LAYOUT;
    }
    dialogConfig.cbSize = sizeof(TASKDIALOGCONFIG);
    dialogConfig.pszWindowTitle = title;
    dialogConfig.pszMainInstruction = CWStrTemp(corruptedInstallation);
    dialogConfig.pszContent =
        LR"(Learn more at <a href="https://www.sumatrapdfreader.org/docs/Corrupted-installation">www.sumatrapdfreader.org/docs/Corrupted-installation</a>.)";
    dialogConfig.nDefaultButton = IDOK;
    dialogConfig.dwFlags = (TASKDIALOG_FLAGS)flags;
    dialogConfig.cxWidth = 0;
    dialogConfig.pfCallback = TaskdialogHandleLinkscallback;
    dialogConfig.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    dialogConfig.pszMainIcon = TD_ERROR_ICON;

    TaskDialogIndirect(&dialogConfig, nullptr, nullptr, nullptr);
    HandleRedirectedConsoleOnShutdown();
    ::ExitProcess(1);
}

static Str kInstallerHelpTmpl() {
    return StrL(R"(${appName} installer options:
[-s] [-d <path>] [-with-filter] [-with-preview] [-no-desktop-shortcut] [-x]

-s
    installs ${appName} silently (without user interaction)
-d
    set installation directory
-with-filter
    install search filter
-with-preview
    install shell preview
-no-desktop-shortcut
    don't create a desktop shortcut
-x
    extracts the files, doesn't install
-log
    writes installation log to %LOCALAPPDATA%\sumatra-install-log.txt
)");
}

static void ShowInstallerHelp() {
    // Note: translation services aren't initialized at this point, so English only
    TempStr msg = str::ReplaceTemp(kInstallerHelpTmpl(), StrL("${appName}"), StrL(kAppName));

    bool ok = RedirectIOToExistingConsole();
    if (ok) {
        // if we're launched from console, print help to consle window
        printf("%s\n%s\n", msg.s, "See more at https://www.sumatrapdfreader.org/docs/Installer-cmd-line-arguments");
        return;
    }

    TASKDIALOGCONFIG dialogConfig{};

    DWORD flags =
        TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ENABLE_HYPERLINKS;
    if (trans::IsCurrLangRtl()) {
        flags |= TDF_RTL_LAYOUT;
    }
    dialogConfig.cbSize = sizeof(TASKDIALOGCONFIG);
    dialogConfig.pszWindowTitle = L"SumatraPDF installer usage";
    dialogConfig.pszMainInstruction = CWStrTemp(msg);
    dialogConfig.pszContent =
        LR"(<a href="https://www.sumatrapdfreader.org/docs/Installer-cmd-line-arguments">Read more on website</a>)";
    dialogConfig.nDefaultButton = IDOK;
    dialogConfig.dwFlags = (TASKDIALOG_FLAGS)flags;
    dialogConfig.pfCallback = TaskdialogHandleLinkscallback;
    dialogConfig.dwCommonButtons = TDCBF_OK_BUTTON;
    dialogConfig.pszMainIcon = TD_INFORMATION_ICON;

    TaskDialogIndirect(&dialogConfig, nullptr, nullptr, nullptr);
}

// In release builds, we want to do fast exit and leave cleaning up (freeing memory) to the os.
// In debug and in release asan builds, we want to cleanup ourselves in order to see leaks.
// Note: detect_leaks ASAN flag is not (yet?) supported with msvc 16.4
#if IS_DEBUG || IS_ASAN
static bool fastExit = false;
#else
static bool fastExit = true;
#endif

static void stdNewHandler() {
    // do nothing
    // this suppresses throw std::bad_alloc done by default hanlder
}

// even though we compile without exceptions, new throws std::bad_alloc and we don't want that
static void supressThrowFromNew() {
    std::set_new_handler(stdNewHandler);
}

static void ShowNotValidInstallerError() {
    MsgBox(nullptr, Tr("Not a valid installer"), Tr("Error"), MB_OK | MB_ICONERROR);
}

static i64 FileTimeAgeSec(FILETIME ft, const ULARGE_INTEGER& now) {
    ULARGE_INTEGER t;
    t.LowPart = ft.dwLowDateTime;
    t.HighPart = ft.dwHighDateTime;
    if (t.QuadPart == 0) {
        return -1;
    }
    // in the future (clock skew, copied from another machine): just written
    if (t.QuadPart > now.QuadPart) {
        return 0;
    }
    return (i64)((now.QuadPart - t.QuadPart) / 10000000ULL);
}

static bool IsBuildDirName(Str name) {
    if (name.len != 6) {
        return false;
    }
    for (int i = 0; i < name.len; i++) {
        char c = name.s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

// returns age in seconds of the dir's last activity, or -1 if unknown.
// prefers the directory mtime; falls back to the newest file mtime inside.
static i64 GetDirLastActivityAgeSec(Str dirPath, const ULARGE_INTEGER& now) {
    WIN32_FILE_ATTRIBUTE_DATA fileInfo{};
    WCHAR* dirPathW = CWStrTemp(dirPath);
    if (GetFileAttributesExW(dirPathW, GetFileExInfoStandard, &fileInfo)) {
        i64 age = FileTimeAgeSec(fileInfo.ftLastWriteTime, now);
        if (age >= 0) {
            return age;
        }
    }

    i64 newestAge = -1;
    DirIter di{dirPath};
    di.includeFiles = true;
    di.includeDirs = false;
    di.recurse = true;
    for (DirIterEntry* de : di) {
        i64 age = FileTimeAgeSec(de->modificationTime, now);
        if (age < 0) {
            continue;
        }
        if (newestAge < 0 || age < newestAge) {
            newestAge = age;
        }
    }
    return newestAge;
}

// delete stale build dirs and legacy top-level dirs from previous layouts
// PdfPreview.dll writes one log per preview-host session when logging is enabled
// but, being a restricted shell host, doesn't prune them -- so SumatraPDF.exe
// keeps only the newest `keep` here (the logs live in our per-build data dir).
struct PreviewLogFile {
    Str path;
    FILETIME ft;
};
static int CmpPreviewLogNewestFirst(const PreviewLogFile* a, const PreviewLogFile* b) {
    return -CompareFileTime(&a->ft, &b->ft); // newest (largest time) first
}
static void DeleteOldPdfPreviewLogs(int keep) {
    TempStr dir = GetPdfPreviewLogDirTemp();
    if (len(dir) == 0 || !dir::Exists(dir)) {
        return;
    }
    Vec<PreviewLogFile> files;
    DirIter di{dir};
    di.includeFiles = true;
    di.includeDirs = false;
    for (DirIterEntry* de : di) {
        if (!str::StartsWith(de->name, Str(kPdfPreviewLogPrefix))) {
            continue;
        }
        PreviewLogFile lf{str::Dup(de->filePath), de->modificationTime};
        VecAppend(files, lf);
    }
    int n = len(files);
    if (n > keep) {
        VecSort(files, CmpPreviewLogNewestFirst);
        for (int i = keep; i < n; i++) {
            logf("DeleteOldPdfPreviewLogs: deleting '%s'\n", files[i].path);
            file::Delete(files[i].path);
        }
    }
    for (PreviewLogFile& lf : files) {
        str::Free(lf.path);
    }
}

static void DeleteStaleFilesAsync() {
    DeleteStaleWinCaches(GetSumatraDataDirTemp());
    DeleteStaleDviCache();
    DeleteStaleCajCache();
    DeleteOldPdfPreviewLogs(32);

    if (!(gIsPreReleaseBuild || gIsDebugBuild)) {
        return;
    }
    TempStr dataDir = GetSumatraDataDirTemp();
    if (len(dataDir) == 0) {
        return;
    }
    logf("DeleteStaleFilesAsync: dataDir: '%s'\n", dataDir);

    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER now;
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;
    constexpr i64 kMaxAgeSec = 14LL * 24 * 60 * 60;
    TempStr ownBuildDir = GetSumatraBuildSpecificDirTemp();

    DirIter di{dataDir};
    di.includeFiles = false;
    di.includeDirs = true;
    for (DirIterEntry* de : di) {
        Str name = de->name;
        if (str::Eq(name, StrL("cbx-cache")) || str::Eq(name, StrL("dvi-cache")) || str::Eq(name, StrL("caj2pdf"))) {
            continue;
        }

        bool isLegacy = str::StartsWith(name, StrL("manual-")) || str::StartsWith(name, StrL("crashinfo-"));
        bool isBuildDir = IsBuildDirName(name);
        if (!isLegacy && !isBuildDir) {
            logf("DeleteStaleFilesAsync: skipping '%s'\n", name);
            continue;
        }
        // the running build's dir holds its log and crash info
        if (isBuildDir && str::EqI(de->filePath, ownBuildDir)) {
            continue;
        }

        if (isBuildDir) {
            i64 ageSec = GetDirLastActivityAgeSec(de->filePath, now);
            if (ageSec < 0) {
                logf("DeleteStaleFilesAsync: skipping '%s', couldn't determine age\n", de->filePath);
                continue;
            }
            if (ageSec < kMaxAgeSec) {
                logf("DeleteStaleFilesAsync: skipping '%s' (age %lld days)\n", de->filePath,
                     (long long)(ageSec / (24LL * 60 * 60)));
                continue;
            }
            logf("DeleteStaleFilesAsync: deleting stale build dir '%s' (age %lld days)\n", de->filePath,
                 (long long)(ageSec / (24LL * 60 * 60)));
        } else {
            logf("DeleteStaleFilesAsync: deleting legacy dir '%s'\n", de->filePath);
        }

        bool ok = dir::RemoveAll(de->filePath);
        logf("DeleteStaleFilesAsync: dir::RemoveAll('%s') returned %d\n", de->filePath, ok);
    }
}

static void LayoutAndFocusOnStartup(MainWindow* win) {
    LogStartupTime(StrL("startup-ui-task-enter"));
    if (!win || !IsWindow(win->hwndFrame)) {
        NotifySessionRestoreFinished();
        return;
    }
    ScheduleUiUpdate(win);
    win->Focus();
    NotifySessionRestoreFinished();
}

static WCHAR* gToolCmdLine = nullptr;

// the command line to act on: the tool's args when driven by it
static WCHAR* AppCommandLine() {
    return gToolCmdLine ? gToolCmdLine : GetCommandLineW();
}

static HANDLE OpenToolPipe(WStr base, const WCHAR* suffix, DWORD access) {
    TempWStr name = ToWStrTemp(fmt("%s%s", base, WStr(suffix)));
    return CreateFileW(name.s, access, 0, nullptr, OPEN_EXISTING, 0, nullptr);
}

static bool ReadPipeExact(HANDLE h, void* buf, DWORD n) {
    char* p = (char*)buf;
    while (n > 0) {
        DWORD got = 0;
        if (!ReadFile(h, p, n, &got, nullptr) || got == 0) {
            return false;
        }
        p += got;
        n -= got;
    }
    return true;
}

// points the CRT stream and the std handle at h, so printf / fwrite / fgets and
// the mupdf tools use the tool's streams. Text mode, as in a console app; mupdf
// switches stdout to binary itself when it writes binary data.
static bool BindStdStream(FILE* f, DWORD stdId, HANDLE h) {
    bool isInput = stdId == STD_INPUT_HANDLE;
    int fd = _open_osfhandle((intptr_t)h, _O_TEXT | (isInput ? _O_RDONLY : 0));
    if (fd < 0) {
        CloseHandle(h);
        return false;
    }
    // a GUI app's std streams have no file descriptor until reopened
    FILE* tmp = nullptr;
    freopen_s(&tmp, "NUL", isInput ? "r" : "w", f);
    bool ok = _dup2(fd, _fileno(f)) == 0;
    _close(fd);
    if (!ok) {
        return false;
    }
    setvbuf(f, nullptr, _IONBF, 0);
    SetStdHandle(stdId, (HANDLE)_get_osfhandle(_fileno(f)));
    return true;
}

// Called first: with -tool-pipe <name>, reads the command line from the tool
// and sends stdout / stderr to it; every other arg on our real command line is
// ignored. False if driven but the pipes don't work.
static bool ConnectToTool() {
    int argc = 0;
    WCHAR** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return true;
    }
    defer {
        LocalFree((void*)argv);
    };
    if (argc < 3 || !wstr::Eq(WStr(argv[1]), WStrL(kToolPipeFlag))) {
        return true;
    }
    gDrivenByTool = true;
    WStr base = WStr(argv[2]);

    HANDLE hArgs = OpenToolPipe(base, kToolPipeArgsSuffix, GENERIC_READ);
    if (hArgs == INVALID_HANDLE_VALUE) {
        logf("ConnectToTool: can't open '%s'\n", base);
        return false;
    }
    DWORD size = 0;
    bool ok = ReadPipeExact(hArgs, &size, sizeof(size)) && size <= kToolPipeMaxArgsBytes;
    char* payload = ok ? AllocArray<char>(size + 1) : nullptr;
    ok = ok && payload && ReadPipeExact(hArgs, payload, size);
    CloseHandle(hArgs);
    if (!ok) {
        logf("ConnectToTool: reading the args failed\n");
        return false;
    }

    // "<our exe>" "arg1" "arg2"..., parsed by CommandLineToArgvW like a real one
    str::Builder cmdLine;
    cmdLine.Append(QuoteCmdLineArgTemp(GetSelfExePathTemp()));
    for (DWORD i = 0; i < size;) {
        Str arg = Str(payload + i);
        cmdLine.AppendChar(' ');
        cmdLine.Append(QuoteCmdLineArgTemp(arg));
        i += (DWORD)len(arg) + 1;
    }
    free(payload);
    gToolCmdLine = ToWStr(ToStr(cmdLine), GetPermArena()).s;

    HANDLE hOut = OpenToolPipe(base, kToolPipeOutSuffix, GENERIC_WRITE);
    HANDLE hErr = OpenToolPipe(base, kToolPipeErrSuffix, GENERIC_WRITE);
    if (hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE) {
        logf("ConnectToTool: can't open the output pipes\n");
        return false;
    }
    if (!BindStdStream(stdout, STD_OUTPUT_HANDLE, hOut) || !BindStdStream(stderr, STD_ERROR_HANDLE, hErr)) {
        return false;
    }
    // only when the tool's stdin is a file or a pipe; a console one we attach to
    HANDLE hIn = OpenToolPipe(base, kToolPipeInSuffix, GENERIC_READ);
    return hIn == INVALID_HANDLE_VALUE || BindStdStream(stdin, STD_INPUT_HANDLE, hIn);
}

// in mupdf_load_system_font.c
extern "C" void destroy_system_font_list();

extern "C" {
int muconvert_main(int argc, char* argv[]);
int mudraw_main(int argc, char* argv[]);
int mutrace_main(int argc, char* argv[]);
int murun_main(int argc, char* argv[]);

int pdfclean_main(int argc, char* argv[]);
int pdfextract_main(int argc, char* argv[]);
int pdfinfo_main(int argc, char* argv[]);
int pdfposter_main(int argc, char* argv[]);
int pdfshow_main(int argc, char* argv[]);
int pdfpages_main(int argc, char* argv[]);
int pdfcreate_main(int argc, char* argv[]);
int pdfmerge_main(int argc, char* argv[]);
int pdfsign_main(int argc, char* argv[]);
int pdfrecolor_main(int argc, char* argv[]);
int pdftrim_main(int argc, char* argv[]);
int pdfbake_main(int argc, char* argv[]);
int mubar_main(int argc, char* argv[]);
int mugrep_main(int argc, char* argv[]);

int pdfaudit_main(int argc, char* argv[]);

char** fz_argv_from_wargv(int argc, wchar_t** wargv);
void fz_free_argv(int argc, char** argv);
int fz_redirect_io_to_existing_console();
}

// must match premake5.lua
#define FZ_ENABLE_JS 1
#define FZ_ENABLE_PDF 1
#define FZ_ENABLE_BARCODE 1

using MutoolFunc = int (*)(int argc, char* argv[]);

static MutoolFunc toolFuncs[] = {
#if FZ_ENABLE_JS
    murun_main,
#endif
    mudraw_main,   muconvert_main,
#if FZ_ENABLE_PDF
    pdfaudit_main, pdfbake_main,   pdfclean_main,   pdfcreate_main, pdfextract_main, pdfinfo_main, pdfmerge_main,
    pdfpages_main, pdfposter_main, pdfrecolor_main, pdfshow_main,   pdfsign_main,    pdftrim_main,
#endif
    mugrep_main,   mutrace_main,
#if FZ_ENABLE_BARCODE
    mubar_main,
#endif
};

static SeqStrings gToolNames =
#if FZ_ENABLE_JS
    "run\0"
#endif
    "draw\0"
    "convert\0"
#if FZ_ENABLE_PDF
    "audit\0"
    "bake\0"
    "clean\0"
    "create\0"
    "extract\0"
    "info\0"
    "merge\0"
    "pages\0"
    "poster\0"
    "recolor\0"
    "show\0"
    "sign\0"
    "trim\0"
#endif
    "grep\0"
    "trace\0"
#if FZ_ENABLE_BARCODE
    "barcode\0"
#endif
    "\0";

constexpr int kNoMutool = -1234321; // arbitrary negative value that won't collide with any mutool exit code

// Returns the index into gToolNames if the command line invokes one of the
// mupdf-derived command-line tools (e.g. `SumatraPDF.exe info file.pdf`), else
// -1. CommandLineToArgvW always returns the program path as argv[0], so the tool
// name (if any) is argv[1]. This must not depend on how the exe path was spelled
// on the command line (absolute, relative, short, just the name via PATH).
static int ToolIdxFromCmdLine() {
    int argc = 0;
    WCHAR** wargv = CommandLineToArgvW(AppCommandLine(), &argc);
    if (!wargv) {
        return -1;
    }
    int idx = -1;
    if (argc >= 2) {
        TempStr toolName = ToUtf8Temp(wargv[1]);
        idx = SeqStrIndexIS(gToolNames, toolName);
    }
    LocalFree((void*)wargv);
    return idx;
}

// true if the command line invokes a command-line tool. Used early to suppress
// console logging so it doesn't contaminate the tool's stdout (issue #5677).
static bool IsRunningTool() {
    if (ToolIdxFromCmdLine() >= 0) {
        return true;
    }

    int argc = 0;
    WCHAR** wargv = CommandLineToArgvW(AppCommandLine(), &argc);
    if (!wargv) {
        return false;
    }
    // `SumatraPDF cli <command>`
    bool isTool = argc >= 2 && wstr::Eq(wargv[1], WStrL(L"cli"));
    for (int i = 1; i < argc; i++) {
        if (wstr::EqI(wargv[i], WStrL(L"-dump-chm")) || wstr::EqI(wargv[i], WStrL(L"-dump-exif"))) {
            isTool = true;
            break;
        }
    }
    LocalFree((void*)wargv);
    return isTool;
}

// returns the pointer into the command line just past the first argument
// (our own program path), i.e. the args to forward to the child. Mirrors how
// CommandLineToArgvW parses argv[0]: if quoted, up to the closing quote;
// otherwise up to the first whitespace.
static WStr SkipFirstArg(WStr cmdLine) {
    int s = 0;
    int end = cmdLine.len;
    while (s < end && (cmdLine.s[s] == L' ' || cmdLine.s[s] == L'\t')) {
        s++;
    }
    if (s < end && cmdLine.s[s] == L'"') {
        s++;
        while (s < end && cmdLine.s[s] != L'"') {
            s++;
        }
        if (s < end && cmdLine.s[s] == L'"') {
            s++;
        }
    } else {
        while (s < end && cmdLine.s[s] != L' ' && cmdLine.s[s] != L'\t') {
            s++;
        }
    }
    while (s < end && (cmdLine.s[s] == L' ' || cmdLine.s[s] == L'\t')) {
        s++;
    }
    return WStr(cmdLine.s + s, end - s);
}

// When this is SumatraPDF-dll.exe (carries embedded installer resources) and is
// properly installed - libsumatrapdf.dll and sumatrapdf-tool.exe sit next to it - run
// the requested tool by launching the console sumatrapdf-tool.exe instead of
// running it in-process; it runs us again, driven over a pipe. This is a GUI (Windows subsystem) exe and interacts
// poorly with cmd.exe / PowerShell; the console exe doesn't. The child inherits
// our standard handles, so console output and redirection (`> out.txt`, `| more`)
// keep working. Returns the child's exit code, or kNoMutool when delegation
// doesn't apply (the caller then runs the tool in-process). The static
// SumatraPDF.exe (no embedded resources) always runs the tool in-process.
static int MaybeDelegateToToolExe() {
    // the tool runs us: delegating back to it would loop
    if (gDrivenByTool || !HasEmbeddedLibsumatrapdf()) {
        return kNoMutool;
    }
    TempStr toolExe = GetPathInExeDirTemp(StrL("sumatrapdf-tool.exe"));
    TempStr libsumatrapdf = GetPathInExeDirTemp(StrL("libsumatrapdf.dll"));
    if (!file::Exists(toolExe) || !file::Exists(libsumatrapdf)) {
        return kNoMutool;
    }

    // Capture the standard handles cmd.exe set up for us *before* attaching to a
    // console. A stream redirected to a file/pipe (`> out.txt`, `| more`) already
    // has a valid handle here; we must keep it so the child writes there.
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
    // Attach to the parent (cmd.exe) console so the *non-redirected* streams have
    // somewhere to go; harmless (and a no-op) when there's no parent console.
    AttachConsole(ATTACH_PARENT_PROCESS);
    auto isInvalid = [](HANDLE h) { return h == nullptr || h == INVALID_HANDLE_VALUE; };
    if (isInvalid(hIn)) {
        hIn = GetStdHandle(STD_INPUT_HANDLE);
    }
    if (isInvalid(hOut)) {
        hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    if (isInvalid(hErr)) {
        hErr = GetStdHandle(STD_ERROR_HANDLE);
    }

    WStr rest = SkipFirstArg(WStr(AppCommandLine()));
    TempStr cmd = fmt("\"%s\" %s", toolExe, ToUtf8Temp(rest));
    WCHAR* cmdW = CWStrTemp(cmd);
    WCHAR* toolExeW = CWStrTemp(toolExe);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = hIn;
    si.hStdOutput = hOut;
    si.hStdError = hErr;

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(toolExeW, cmdW, nullptr, nullptr, TRUE /*inherit handles*/, 0, nullptr, nullptr, &si, &pi);
    if (!ok) {
        logf("MaybeDelegateToToolExe: CreateProcessW failed for '%s'\n", toolExe);
        return kNoMutool; // fall back to running the tool in-process
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)exitCode;
}

static int MaybeRunMutool() {
    int argc = 0;
    char** argv = nullptr;
    int res = kNoMutool;

    WCHAR** wargv = CommandLineToArgvW(AppCommandLine(), &argc);
    if (!wargv) {
        // Very rare – allocation failure or severely malformed command line
        log(StrL("CommandLineToArgvW() failed\n"));
        LogLastError();
        return kNoMutool;
    }
    WCHAR** wargvOrig = wargv;
    // argv[0] is always the program path; the tool name (if any) is argv[1]
    if (argc < 2) {
        goto Exit;
    }
    argc--;
    wargv++;

    argv = fz_argv_from_wargv(argc, wargv);
    {
        Str toolName = Str(argv[0]);
        int idx = SeqStrIndexIS(gToolNames, toolName);
        // `SumatraPDF cli <command>`: src/shared/Cli.cpp
        bool isCli = str::Eq(toolName, StrL("cli"));
        if (idx >= 0 || isCli) {
            // PowerShell pipes a GUI app's stdout through a pipe that the CRT
            // can't write to ("cannot fwrite: Invalid argument"), so the tool's
            // output is silently lost. Detect it and tell the user how to run it
            // properly instead of producing broken/empty output (issue #5677).
            // Emit the message via raw WriteFile (CRT fwrite is what's broken
            // here) to the inherited stderr handle so it survives the bad pipe.
            if (WasLaunchedByPowershellWithPipeRedirect()) {
                static Str msg = StrL(R"(SumatraPDF: command-line tools don't work when their output is redirected by
PowerShell (e.g. `SumatraPDF.exe info file.pdf > out.txt` or `... | more`).
PowerShell pipes a GUI app's output through a pipe that drops the data.

Run the command from cmd.exe instead, e.g.:
    cmd /c "SumatraPDF.exe info file.pdf > out.txt"
)");
                HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
                if (hErr && hErr != INVALID_HANDLE_VALUE) {
                    DWORD written = 0;
                    WriteFile(hErr, msg.s, (DWORD)len(msg), &written, nullptr);
                }
                res = 1;
                goto Exit;
            }
            // in the installed dll build, hand off to the console
            // sumatrapdf-tool.exe (which interacts properly with the console)
            int delegated = MaybeDelegateToToolExe();
            if (delegated != kNoMutool) {
                res = delegated;
                goto Exit;
            }
            fz_redirect_io_to_existing_console();
            // the tools need the base14 fonts from the embedded archive
            InstallEmbeddedFontLoader();
            res = isCli ? CliMain(argc - 1, argv + 1) : toolFuncs[idx](argc, argv);
            goto Exit;
        }
    }

Exit:
    if (wargvOrig) {
        LocalFree((void*)wargvOrig);
    }
    if (argv) fz_free_argv(argc, argv);
    return res;
}

// -html-backend ie|webview2: force the browser hosting CHM / markdown, so a
// test can exercise both backends on a machine that has WebView2 installed.
static void ApplyHtmlBackendFlag(Str name) {
    if (str::EqI(name, StrL("ie"))) {
        SetHtmlBackend(HtmlBackend::IE);
        return;
    }
    if (str::EqI(name, StrL("webview2"))) {
        SetHtmlBackend(HtmlBackend::WebView2);
    }
}

static void LogCommandLine() {
    TempStr s = ToUtf8Temp(AppCommandLine());
    logf("'%s'\n  ver %s\n", CommandLineForLog(s), StrL(UPDATE_CHECK_VERA));
    LogParentProcessChain();
}

static void LogOsInfo() {
    OSVERSIONINFOEX ver{};
    bool gotVersion = GetOsVersion(ver);
    int build = (int)(ver.dwBuildNumber & 0xffff);
    Str key = StrL(R"(SOFTWARE\Microsoft\Windows NT\CurrentVersion)");
    TempStr product = ReadRegStrTemp(HKEY_LOCAL_MACHINE, key, StrL("ProductName"));
    TempStr displayVersion = ReadRegStrTemp(HKEY_LOCAL_MACHINE, key, StrL("DisplayVersion"));
    DWORD ubr = 0;
    bool gotUbr = ReadRegDWORD(HKEY_LOCAL_MACHINE, key, StrL("UBR"), ubr);
    logf(
        "os: version=%u.%u.%d (%s) product='%s' display='%s' ubr=%s%d "
        "process=%dbit os=%dbit arm=%d cores=%d\n",
        ver.dwMajorVersion, ver.dwMinorVersion, build, gotVersion ? OsNameFromVerTemp(ver) : StrL("unknown"), product,
        displayVersion, gotUbr ? StrL("") : StrL("?"), (int)ubr, IsProcess64() ? 64 : 32, IsOs64() ? 64 : 32,
        (int)IsArmBuild(), CpuCoreCount());
}

static void GetProgramInfo(str::Builder& b) {
    TempStr exePath = GetSelfExePathTemp();
    auto fileSizeExe = GetFileSizeAsStrTemp(exePath);
    b.Append(fmt("Exe: %s %s\n", exePath, fileSizeExe));
    if (IsDllBuild()) {
        // show the size of the dll so that we can verify it's the
        // correct size for the given version
        TempStr dir = path::GetDirTemp(exePath);
        TempStr dllPath = path::JoinTemp(dir, StrL("libsumatrapdf.dll"));
        auto fileSizeDll = GetFileSizeAsStrTemp(dllPath);
        b.Append(fmt("Dll: %s %s\n", dllPath, fileSizeDll));
    }
    TempStr wv2Ver = GetWebView2VersionTemp();
    b.Append(fmt("WebView2: %s\n", len(wv2Ver) > 0 ? wv2Ver : StrL("not installed")));
    TempStr signer = GetExecutableSignerTemp(exePath);
    b.Append(fmt("Signer: %s\n", signer ? signer : StrL("(not signed)")));
    b.Append(fmt("BuiltOn: %s\n", BuiltOnDate()));
    Str exeType = IsDllBuild() ? StrL("dll") : StrL("static");
    Str instType = IsRunningInPortableMode() ? StrL("portable") : StrL("installed");
    b.Append(fmt("ExeType: %s, %s\n", exeType, instType));
    b.Append(fmt("Ver: %s", currentVersion));
    if (gIsPreReleaseBuild) {
        b.Append(fmt(" pre-release"));
    }
    if (IsProcess64()) {
        b.Append(StrL(" 64-bit"));
    } else {
        b.Append(StrL(" 32-bit"));
        if (IsRunningInWow64()) {
            b.Append(StrL(" Wow64"));
        }
    }
    if (gIsDebugBuild) {
        if (!str::Contains(currentVersion, StrL(" (dbg)"))) {
            b.Append(StrL(" (dbg)"));
        }
    }
    if (gPluginMode) {
        b.Append(StrL(" [plugin]"));
    }
    b.Append(StrL("\n"));

    if (gitCommitId) {
        b.Append(fmt("Git: %s (https://github.com/sumatrapdfreader/sumatrapdf/commit/%s)\n", gitCommitId, gitCommitId));
    }
}

static void ShowCrashHandlerMessage() {
    log(StrL("ShowCrashHandlerMessage\n"));
    // don't show a message box in restricted use, as the user most likely won't be
    // able to do anything about it anyway and it's up to the application provider
    // to fix the unexpected behavior (of which for a restricted set of documents
    // there should be much less, anyway)
    if (!CanAccessDisk()) {
        log(StrL("ShowCrashHandlerMessage: skipping because !CanAccessDisk()\n"));
        return;
    }

    Str msg = Tr("SumatraPDF crashed.\n\nPress 'Cancel' to see how to report the crash.");
    uint flags = MB_ICONERROR | MB_OK | MB_OKCANCEL | MbRtlReadingMaybe();
    flags |= MB_SETFOREGROUND | MB_TOPMOST;

    int res = MsgBox(nullptr, msg, Tr("SumatraPDF crashed"), flags);
    if (IDCANCEL != res) {
        log(StrL("ShowCrashHandlerMessage: res != IDCANCEL\n"));
        return;
    }
    const auto* url = "https://www.sumatrapdfreader.org/docs/Submit-crash-report.html";
    LaunchFileShell(Str(url), {}, StrL("open"));
}

#if IS_DEBUG
#define kMinidumpSubmitUrl "http://127.0.0.1:9321/app/sumatrapdf/uploadminidump"
#else
#define kMinidumpSubmitUrl "https://www.sumatrapdfreader.org/app/sumatrapdf/uploadminidump"
#endif

// Message from MuPDF's uncaught-throw abort (error.c). Looked up at crash time
// so we do not need a hard link for every tool that builds CrashHandlerNoOp.
// libsumatrapdf.dll (or the static main module) exports fz_last_uncaught_error.
const char* LookupUncaughtMupdfError() {
    using Fn = const char* (*)();
    HMODULE modules[2] = {
        GetModuleHandleW(L"libsumatrapdf.dll"),
        GetModuleHandleW(nullptr),
    };
    for (HMODULE h : modules) {
        if (!h) {
            continue;
        }
        auto fn = (Fn)GetProcAddress(h, "fz_last_uncaught_error");
        if (fn) {
            const char* msg = fn();
            if (msg && msg[0]) {
                return msg;
            }
        }
    }
    return nullptr;
}

// The .dmp we write alongside this already has the stacks, the modules and the
// exception record, in a form a debugger can actually use, so the text is for
// what it can't hold: what we are, what tripped, and the log and settings.
// Runs on the crashing thread, so everything is allocated from a.
static Str GetCrashComment(Arena* a, Str condStr, Str fileLine, bool isCrash) {
    str::Builder b(a);
    b.Reserve(16 * 1024);
    if (isCrash) {
        b.Append(StrL("Type: crash (minidump)\n"));
    } else {
        b.Append(StrL("Type: debug report (not crash)\n"));
    }
    b.Append(str::Format(a, "Minidump: %s\n", CrashHandlerDumpPath()));
    if (condStr) {
        b.Append(str::Format(a, "Cond: %s @ %s\n", condStr, fileLine));
    }
    if (!isCrash) {
        // Belt and braces for a debug report: we run on the reporting thread,
        // so walk it now, before any dump machinery gets involved. Released
        // builds have no local .pdb, so most frames come out as module+offset,
        // which is still enough to symbolize offline against the build's pdbs.
        // A crash gets here on the dump thread instead, where our own stack is
        // worthless, and its .dmp has a real exception context anyway.
        b.Append(StrL("\n--- reporting thread ---\n"));
        if (!dbghelp::GetCurrentThreadCallstack(b)) {
            b.Append(StrL("(callstack not available)\n"));
        }
        b.Append(StrL("\n"));
    }
    GetProgramInfo(b);
    AppendUncaughtMupdfError(a, b);
    Str sysInfo = CrashHandlerSystemInfo();
    if (sysInfo) {
        b.Append(sysInfo);
        b.Append(StrL("\n"));
    }
    AppendLogAndSettings(b);
    return ToStr(b);
}

// the client info is the same as for the update check and doesn't change while
// we run, so build the url now rather than at crash time
static TempStr BuildSubmitUrlTemp() {
    str::Builder url(GetTempArena());
    url.Append(StrL(kMinidumpSubmitUrl));
    AppendClientInfoQuery(url);
    return ToStr(url);
}

#define kOfficialSigner "Krzysztof Kowalczyk"

// crashes from third-party builds (forks, distro rebuilds) aren't ours to fix
static bool IsOfficialBuild() {
    TempStr signer = GetExecutableSignerTemp(GetSelfExePathTemp());
    return str::Eq(signer, StrL(kOfficialSigner));
}

static void InstallSumatraCrashHandler(bool localOnly) {
    if (gIsAsanBuild) {
        return;
    }

    bool testCrashUpload = gIsDebugBuild && gForTesting && gCli && gCli->sendMeAFileUrl && CanUploadCrashFiles();
    TempStr crashInfoDir =
        testCrashUpload ? path::JoinTemp(GetAppDataDirTemp(), StrL("crashinfo")) : GetCrashInfoDirTemp();

    CrashHandlerConfig cfg{};
    cfg.crashDumpPath = path::JoinTemp(crashInfoDir, StrL("sumatrapdfcrash.dmp"));
    cfg.submitUrl = BuildSubmitUrlTemp();
    cfg.fullDumpEnvVar = StrL("SUMATRAPDF_FULLDUMP");
    cfg.localOnly = localOnly && !testCrashUpload;
    cfg.forTesting = gForTesting;
    // a debug build submits to a local test server (see kMinidumpSubmitUrl), so
    // it uploads too, otherwise that path would never be exercised
    cfg.uploadCrashes = !gIsAsanBuild;
    // a debug report carries too much info to send from a release build
    cfg.uploadDebugReports = gIsPreReleaseBuild;
    if (!gIsDebugBuild && !IsOfficialBuild()) {
        log(StrL("InstallSumatraCrashHandler: not signed by us, not uploading\n"));
        cfg.uploadCrashes = false;
        cfg.uploadDebugReports = false;
    }
    // a policy without internet access still gets a local .dmp to attach to
    // an issue; must run after InitializePolicies()
    if (!HasPermission(Perm::InternetAccess | Perm::CrashReports)) {
        log(StrL("InstallSumatraCrashHandler: upload disabled by policy\n"));
        cfg.submitUrl = {};
        cfg.uploadCrashes = false;
        cfg.uploadDebugReports = false;
    }
    cfg.getCrashComment = GetCrashComment;
    cfg.onCrashBegin = OnCrashBegin;
    cfg.showCrashMessage = testCrashUpload ? nullptr : ShowCrashHandlerMessage;
    cfg.canEndCrashedThread = TtsOnEngineCrash;
    if (gCli && !gCli->hwndPluginParent && !cfg.localOnly && cfg.uploadCrashes && CanUploadCrashFiles()) {
        str::Builder args(GetTempArena());
        if (gForTesting) {
            args.Append(StrL("-for-testing"));
        }
        if (gCli->appdataDir) {
            args.Append(fmt(" -appdata %s", QuoteCmdLineArgTemp(gCli->appdataDir)));
        }
        if (gCli->lang) {
            args.Append(fmt(" -lang %s", QuoteCmdLineArgTemp(gCli->lang)));
        }
        if (gCli->sendMeAFileUrl) {
            args.Append(fmt(" -sendmeafile-url %s", QuoteCmdLineArgTemp(gCli->sendMeAFileUrl)));
        }
        if (gCli->sendMeAFileApiKey) {
            args.Append(fmt(" -sendmeafile-api-key %s", QuoteCmdLineArgTemp(gCli->sendMeAFileApiKey)));
        }
        SetupCrashFileLauncher(ToStr(args));
        cfg.onCrashUploaded = LaunchCrashFileDialog;
    }

    auto source = IsInstallerOrUninstallerExe() ? CrashSettingsSource::Defaults : CrashSettingsSource::File;
    InstallConfiguredCrashHandler(cfg, source);
}

int APIENTRY WinMain(_In_ HINSTANCE /*hInstance*/, _In_opt_ HINSTANCE /*hPrevInstance*/, _In_ LPSTR /*lpCmdLine*/,
                     _In_ int /*nCmdShow*/) {
    InitStartupTiming();
    int exitCode = 1; // by default it's error
    int nWithDde = 0;
    MainWindow* win = nullptr;
    bool showStartPage = false;
    bool restoreSession = false;
    HANDLE hMutex = nullptr;
    HWND existingInstanceHwnd = nullptr;
    HWND existingHwnd = nullptr;
    bool openInNewWindow = false;
    WindowTab* tabToSelect = nullptr;
    // per-file flags (-page, -zoom, ...) go to the first file, also after a restored session
    bool openedCmdLineFile = false;
    Str logFilePath;
    bool logFileBecauseDebug = false;

    supressThrowFromNew();
    if (!ConnectToTool()) {
        return 1;
    }

    InitDynCalls();
    InitPerfLog();
    NoDllHijacking();

    DisableDataExecution();
    // ensure that C functions behave consistently under all OS locales
    // (use Win32 functions where localized input or output is desired)
    setlocale(LC_ALL, "C");
    // don't show system-provided dialog boxes when accessing files on drives
    // that are not mounted (e.g. a: drive without floppy or cd rom drive
    // without a cd).
    SetErrorMode(SEM_NOOPENFILEERRORBOX | SEM_FAILCRITICALERRORS);
    SetDefaultWindowIcon(LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(GetAppIconID())));

    srand((unsigned int)time(nullptr));

    LogCommandLine();
    LogOsInfo();
    logf("elevated: %d, admin: %d\n", (int)IsProcessRunningElevated(), (int)IsProcessAdmin());

    if (gIsAsanBuild) {
        TempStr asanOpts = GetEnvVariableTemp(StrL("ASAN_OPTIONS"));
        logf("ASAN_OPTIONS: '%s'\n", asanOpts ? asanOpts : StrL("<not set>"));
    }

    // Before the store-installer return below: everything past this point may
    // uitask::Post(), and posting before Initialize() neither runs nor frees the
    // task (see the guard in uitask::Post). Only needs a message queue, so it can
    // run this early - ahead of Ole/common controls/GDI+/mui.
    uitask::Initialize();
    PdfScriptEventsInit();

    Flags flags;
    if (ExeHasNameOfStoreInstaller()) {
        InitializePolicies(false);
        InstallSumatraCrashHandler(false);
        logf("Running store installer\n");
        flags.install = true;
        flags.silent = true;
        flags.storeInstaller = true;
        gCli = &flags;
        int ret = RunInstaller();
        uitask::Destroy();
        return ret;
    }

    ParseFlags(GetPermArena(), AppCommandLine(), flags, Str(gToolNames));
    gCli = &flags;
    SetSendMeAFileOverrides(flags.sendMeAFileUrl, flags.sendMeAFileApiKey);
    gForTesting = flags.forTesting;
    if (gDrivenByTool) {
        gDontSaveSettings = true;
    }
    if (flags.perfLogFile) {
        SetPerfLogPath(flags.perfLogFile);
    }
    if (flags.startPerfLog) {
        StartPerfLog();
    }
    ApplyHtmlBackendFlag(flags.htmlBackend);
    if (flags.appdataDir) {
        // a path we can't create (e.g. pasted with a stray quote) falls back to the default
        Str dir = path::NormalizeTemp(flags.appdataDir);
        if (dir::Exists(dir) || dir::CreateAll(dir)) {
            SetAppDataDir(dir);
        } else {
            logf("-appdata: can't create '%s', using the default\n", dir);
            LogLastError();
        }
    }
    // must precede InstallSumatraCrashHandler(): it needs to know whether we're
    // allowed to send the report at all
    InitializePolicies(flags.restrictedUse);
    if (len(flags.applyShellOptions) > 0) {
        return ApplyShellOptions(flags.applyShellOptions) ? 0 : 1;
    }
    if (len(flags.crashFiles) == 0) {
        InstallSumatraCrashHandler(flags.forTesting || flags.controlPipeName);
    }

    AutoOleUninitialize ole;
    if (FAILED(ole.hr)) {
        // the UI thread has to be an STA: PrintDlgEx, the shell file dialogs
        // and drag & drop all need one. Without it the Windows 11 unified print
        // dialog hangs inside PrintDlgExW instead of returning
        logf("WinMain: OleInitialize() failed with 0x%08x\n", (uint)ole.hr);
    }
    BlockCrashingShellExtensions();
    InitAllCommonControls();
    AutoGdiPlusShutdown gdiPlus(true);
    if (len(flags.crashFiles) > 0) {
        if (flags.logFile) {
            StartLogToFile(flags.logFile, true);
        }
        trans::SetCurrentLangByCode(flags.lang ? flags.lang : trans::DetectUserLang());
        int res = RunCrashFileDialog(flags.crashFiles);
        uitask::Destroy();
        return res;
    }

    // when running a command-line tool (e.g. `info file.pdf`), keep logging off
    // the console so it doesn't contaminate the tool's stdout (issue #5677)
    bool isTool = IsRunningTool();
    // driven by sumatrapdf-tool, stdout is the tool's
    if (!IsDebuggerPresent() && !isTool && !gDrivenByTool) {
        // VSCode shows both debugger output and console out which doubles the logging
        // TODO: only if AttachConsole() succeeds?
        gLogToConsole = true;
    }
    {
        // the cursor is on the monitor the user launched from. GetForegroundWindow
        // / HWND_DESKTOP report the *primary* monitor, which made the first
        // layout 2.5× too big when starting on a 100% screen next to a 250%
        // primary (discussion #4831).
        POINT pt{};
        if (GetCursorPos(&pt)) {
            int dpi = DpiGetForPoint(pt.x, pt.y);
            DpiSet(dpi, dpi);
        } else {
            DpiSetFromHwnd(GetDesktopWindow());
        }
    }

    bool isInstaller = flags.install || flags.runInstallNow || flags.fastInstall || IsInstallerAndNamedAsSuch();
    if (flags.justExtractFiles) {
        isInstaller = false;
    }
    bool isUninstaller = flags.uninstall;
    bool noLogHere = isInstaller || isUninstaller;

    if (gCli->silent) {
        gLogToConsole = false;
    }

    // in debug build, default
    if (gIsDebugBuild) {
        if (len(flags.logFile) == 0) {
            // from the perm arena like all other flag strings (~Flags frees nothing)
            TempStr dir = GetPathInExeDirTemp(StrL("sumlog.txt"));
            flags.logFile = str::Dup(GetPermArena(), dir);
            flags.log = true;
            logFileBecauseDebug = true;
        }
    }
    if (flags.log && !noLogHere) {
        if (flags.logFile) {
            logFilePath = path::NormalizeTemp(flags.logFile);
            dir::CreateForFile(logFilePath);
        } else {
            logFilePath = GetLogFilePathTemp();
        }
        // logFilePath is used after the message loop exits, long after
        // the temp allocator memory it points into has been reused
        logFilePath = str::Dup(logFilePath);
        if (logFilePath) {
            StartLogToFile(logFilePath, true);
            LogCommandLine();
            LogOsInfo();
            logf("elevated: %d, admin: %d\n", (int)IsProcessRunningElevated(), (int)IsProcessAdmin());
        }
        // gRedrawLog = true;
    }

    if (flags.showHelp && IsInstallerButNotInstalled()) {
        ShowInstallerHelp();
        HandleRedirectedConsoleOnShutdown();
        return 0;
    }

    if (flags.updateSelfTo) {
        logf(" flags.updateSelfTo: '%s'\n", flags.updateSelfTo);
        RedirectIOToExistingConsole();
        UpdateSelfTo(flags.updateSelfTo, flags.sleepMs);
        if (flags.exitWhenDone) {
            fastExit = !gIsDebugBuild;
            goto Exit;
        }
    }

    if (flags.upgradeFrom) {
        logf(" flags.upgradeFrom: '%s'\n", flags.upgradeFrom);
        StartInstallerAutoUpgrade(flags.upgradeFrom);
        fastExit = true;
        goto Exit;
    }

    if (flags.deleteFile) {
        logf(" flags.deleteFile: '%s'\n", flags.deleteFile);
        RedirectIOToExistingConsole();
        DeleteFileAfterDelay(flags.deleteFile, flags.sleepMs);
        if (flags.exitWhenDone) {
            HandleRedirectedConsoleOnShutdown();
            ::ExitProcess(0);
        }
    }

    if (flags.dumpChm) {
        gLogToConsole = false;
        return DumpChm(flags);
    }

    // must check before isInstaller becase isInstaller can be auto-deduced
    // from -installer.exe pattern in the name, so it would ignore explit -uninstall flag
    if (isUninstaller) {
        exitCode = RunUninstaller();
        ::ExitProcess(exitCode);
    }

    if (isInstaller) {
        if (!HasEmbeddedLibsumatrapdf()) {
            ShowNotValidInstallerError();
            return 1;
        }
        exitCode = RunInstaller();
        // exit immediately. for some reason exit handlers try to
        // pull in libsumatrapdf.dll which we don't have access to in the installer
        ScheduleDeleteTempInstaller();
        ::ExitProcess(exitCode);
    }

    // when not a single self-contained exe, a missing sibling libsumatrapdf.dll means
    // we're really the installer; run it (matches pre-single-exe behavior)
    if (!gSingleExe && ForceRunningAsInstaller() && !flags.dumpExif && !flags.dumpChm && !flags.unitTests) {
        logf("forcing running as an installer\n");
        exitCode = RunInstaller();
        // exit immediately. for some reason exit handlers try to
        // pull in libsumatrapdf.dll which we don't have access to in the installer
        ScheduleDeleteTempInstaller();
        ::ExitProcess(exitCode);
    }

#if IS_DEBUG
    if (flags.unitTests) {
        CreateSumatraAcceleratorTable();
        exitCode = RunAppUnitTests(flags.forAi);
        FreeAcceleratorTables();
        ShutdownCommon();
        return exitCode;
    }
#else
    if (flags.unitTests) {
        fprintf(stderr, "-unit-tests is only available in debug builds\n");
        return 1;
    }
#endif

    // -x extract only needs the embedded LzSA archive in the EXE — not a loaded
    // libsumatrapdf.dll. Do this before LoadLibsumatrapdf so Desktop/sandbox
    // Access Denied or AV blocking LoadLibrary cannot abort a pure extract
    // (see crash report 8c10917a4, WDAG/Sandbox + -x).
    // ParseFlags skips flag parsing when argv[1] is a mutool name (poster, …),
    // so poster’s own -x never sets justExtractFiles; MaybeRunMutool still runs
    // for tools after we load the DLL below.
    if (flags.justExtractFiles) {
        bool attached = RedirectIOToExistingConsole();
        auto printExtractErr = [attached](Str msg) {
            logf("%s\n", msg);
            if (attached) {
                fprintf(stderr, "%s\n", CStrTemp(msg));
                fflush(stderr);
            }
        };
        if (!HasEmbeddedLibsumatrapdf()) {
            printExtractErr(StrL("this is not a SumatraPDF installer, -x option not available"));
            HandleRedirectedConsoleOnShutdown();
            return 1;
        }
        exitCode = 0;
        if (!ExtractInstallerFiles(gCli->installDir)) {
            Str err = gFirstError ? gFirstError : StrL("failed to extract files");
            printExtractErr(err);
            LogLastError();
            exitCode = 1;
        }
        HandleRedirectedConsoleOnShutdown();
        return exitCode;
    }

    // load libsumatrapdf.dll eagerly before any code path that might call into it.
    // if we let the delay-load helper do it and it fails, it raises a fatal
    // exception. this must remain after the installer / -x checks above because
    // during installation or extract libsumatrapdf.dll need not be loaded yet
    LogStartupTime(StrL("dll-load-begin"));
    if (!LoadLibsumatrapdf(!flags.silent)) {
        ::ExitProcess(1);
    }
    LogStartupTime(StrL("dll-load-end"));

#if IS_DEBUG
    if (flags.testExtractPage) {
        TestExtractPage(flags);
        ShutdownCommon();
        return 0;
    }
#endif

    if (flags.dumpExif) {
        gLogToConsole = false;
        DumpExif(flags);
        return 0;
    }

#if IS_DEBUG
    if (flags.testPlugin) {
        // in TestPlugin.cpp
        extern void TestPlugin(WStr cmdLine);
        TestPlugin(WStr(AppCommandLine()));
        return 0;
    }
#endif

    {
        int mutoolRes = MaybeRunMutool();
        if (mutoolRes != kNoMutool) {
            exitCode = mutoolRes; // propagate the tool's exit code to the process
            goto Exit;
        }
    }

    DetectExternalViewers();
    ReRegisterFileAssociations();
    LogNonDefaultRegisteredExtensions();

    gRenderCache = new RenderCache();
    gFindTabByEngine = FindTabByEngineForCache;
    gCurrentTabForCache = CurrentTabForCache;
    InstallLayoutNotifHooks();
    InstallFontDownloadNotifHook();

    // TODO: for reasons I don't understand, this must be called before LoadSettings()
    DarkModeInit();

    LogStartupTime(StrL("settings-load-begin"));
    LoadSettings();
    UpdateSettings(flags);
    LogStartupTime(StrL("settings-load-end"));

    // UpdateDocumentColors() keeps it in sync after this
    AtomicBoolSet(&gRenderCache->grayscalePageColors, gSettings->fixedPageUI.grayscale);
    AtomicIntSet(&gRenderCache->nightLight, NightLightStrength());

    SetCurrentLang(flags.lang ? flags.lang : gSettings->uiLanguage);
    if (flags.showPrintersDialog) {
        // -console / -silent: list to stdout only, no dialog window (#5810)
        ShowPrintersDialog(flags.silent || flags.showConsole);
        goto Exit;
    }

    if (flags.testRenderPage) {
        TestRenderPage(flags);
        ShutdownCommon();
        return 0;
    }

    if (flags.showConsole) {
        RedirectIOToConsole();
    }

    if (len(flags.pathsToBenchmark) > 0) {
        BenchFileOrDir(flags.pathsToBenchmark);
    }

    if (flags.exitImmediately) {
        goto Exit;
    }

    gCrashOnOpen = flags.crashOnOpen;

    gRenderCache->textColor = ThemePageRenderColors(gRenderCache->backgroundColor);
    // logf("retrieved doc colors in WinMain: 0x%x 0x%x\n", gRenderCache->textColor, gRenderCache->backgroundColor);

    gIsStartup = true;
    if (!RegisterWinClass()) {
        goto Exit;
    }

    if (!InstanceInit()) {
        goto Exit;
    }

    if (flags.hwndPluginParent) {
        // check early to avoid a crash in MakePluginWindow()
        if (!IsWindow(flags.hwndPluginParent)) {
            MsgBox(nullptr, StrL("-plugin argument is not a valid window handle (hwnd)"), StrL("Error"),
                   MB_OK | MB_ICONERROR);
            goto Exit;
        }
    }

    if (flags.hwndPluginParent) {
        if (!SetupPluginMode(flags)) {
            goto Exit;
        }
    }

    {
        // search only applies if there's 1 file
        auto nFiles = len(flags.fileNames);
        if (nFiles != 1) {
            flags.search = {};
        }
    }

    // -print-dialog takes precedence: if the user explicitly asked for the
    // print dialog, show it (handled after the file loads, below) instead of
    // printing silently, even when -print-to/-print-to-default is also given
    // (fixes #3975)
    if (flags.printerName && !flags.printDialog) {
        // note: this prints all PDF files. Another option would be to
        // print only the first one.
        // exit code is 0 on success, otherwise the category of the first
        // failure (see PrintResult), so an automated caller knows why (#3478)
        PrintResult printRes = PrintResult::Ok;
        for (Str path : flags.fileNames) {
            PrintResult r = PrintFile(path, flags.printerName, !flags.silent, flags.printSettings);
            if (r != PrintResult::Ok && printRes == PrintResult::Ok) {
                printRes = r;
            }
        }
        exitCode = (int)printRes;
        logf("Finished printing, exitCode: %d\n", exitCode);
        goto Exit;
    }

    if (flags.quickLookAgent) {
        RunExplorerQuickLookAgentLoop();
        goto Exit;
    }

    // only call FindExistingSumatraProcessHwnd() once
    if (!gDrivenByTool) {
        existingInstanceHwnd = FindExistingSumatraProcessHwnd(&hMutex, &openInNewWindow);
    }

    if (flags.quickLook && existingInstanceHwnd && !gForTesting) {
        bool ok = false;
        for (Str path : flags.fileNames) {
            if (SendExplorerQuickLookToExisting(existingInstanceHwnd, path)) {
                ok = true;
            }
        }
        if (ok || len(flags.fileNames) == 0) {
            goto Exit;
        }
    }

    // driven by sumatrapdf-tool: a fresh instance, unless -dde asks for the running one
    if (flags.printDialog || flags.stressTestPath || flags.configureRestrictedUse || gPluginMode || gForTesting ||
        (gDrivenByTool && len(flags.dde) == 0)) {
        // TODO: pass print request through to previous instance?
    } else if (flags.reuseDdeInstance || flags.dde) {
        existingHwnd = FindWindowW(kFrameClassName, nullptr);
    } else if (gSettings->reuseInstance) {
        existingHwnd = existingInstanceHwnd;
    }

    if (flags.dde) {
        logf("sending flags.dde '%s', hwnd: 0x%p\n", flags.dde, existingHwnd);
        SendMyselfDDE(flags.dde, existingHwnd);
        goto Exit;
    }

    // every command-line operation has run by now; the rest opens a window,
    // which sumatrapdf-tool (a console front end) doesn't do
    if (gDrivenByTool) {
        fprintf(stderr, "sumatrapdf-tool: not a command-line operation, it would open a window\n");
        fprintf(stderr, "run SumatraPDF.exe to view documents. Operations: the mupdf tools (draw, info, ...),\n");
        fprintf(stderr, "cli <command>, -print-to, -dump-exif, ... (see SumatraPDF's command-line arguments)\n");
        goto Exit;
    }

    if (existingHwnd) {
        int nFiles = len(flags.fileNames);
        // the running instance keeps its settings: hand it ours first
        bool sentSettings = false;
        if (HasSettingsFlags(flags)) {
            WCHAR* cmdLine = AppCommandLine();
            COPYDATASTRUCT cds = {kCopyDataSettings, (DWORD)((wcslen(cmdLine) + 1) * sizeof(WCHAR)), cmdLine};
            sentSettings = SendMessageW(existingHwnd, WM_COPYDATA, 0, (LPARAM)&cds) != 0;
        }
        // reusing an instance whose windows are all on other virtual desktops:
        // open the first file in a new window so it lands on the current desktop
        // (#5630). Subsequent files then open into that (now current) window.
        bool reuseInNewWindow = openInNewWindow && (existingHwnd == existingInstanceHwnd);
        // -new-window: each file in its own window. -new-window-tabs: one new
        // window, remaining files as tabs in that window (issue #5044).
        bool userNewWindowEach = flags.inNewWindow && !flags.inNewWindowTabs;
        bool userNewWindowTabs = flags.inNewWindowTabs;
        bool canBatchOpen = nFiles > 1 && existingHwnd && !flags.reuseDdeInstance && IsSimpleOpenCase(flags, true) &&
                            !userNewWindowEach;
        if (canBatchOpen) {
            StrVec paths;
            for (Str path : flags.fileNames) {
                paths.Append(path::NormalizeTemp(path));
            }
            u32 newWindow = (reuseInNewWindow || userNewWindowTabs) ? 2 : 0;
            if (SendOpenFilesToExistingInstance(existingHwnd, paths, newWindow)) {
                goto Exit;
            }
        }
        for (int n = 0; n < nFiles; n++) {
            Str path = flags.fileNames[n];
            bool isFirstWindow = (0 == n);
            bool savedInNewWindow = flags.inNewWindow;
            if ((reuseInNewWindow && n == 0) || userNewWindowEach) {
                flags.inNewWindow = true;
            } else if (userNewWindowTabs) {
                flags.inNewWindow = (n == 0);
            }
            OpenUsingDDE(existingHwnd, path, flags, isFirstWindow);
            flags.inNewWindow = savedInNewWindow;
        }
        if (0 == nFiles) {
            // https://github.com/sumatrapdfreader/sumatrapdf/issues/2306
            // if -new-window cmd-line flag given, create a new window
            // even if there are no files to open
            if (flags.inNewWindow || flags.inNewWindowTabs) {
                goto ContinueOpenWindow;
            } else if (sentSettings) {
                // e.g. an editor's setup running SumatraPDF -inverse-search "..."
                // to configure it: applying the options is all that was asked
                goto Exit;
            } else {
                // https://github.com/sumatrapdfreader/sumatrapdf/issues/3386
                // e.g. when shift-click in taskbar, open a new window
                SendMyselfDDE(StrL("[NewWindow]"), existingHwnd);
                goto Exit;
            }
        }
        goto Exit;
    }

ContinueOpenWindow:
    if (!gPluginMode && !flags.quickLook) {
        StartOcrDiscovery();
    }
    // keep this data alive until the end of program and ensure it's not
    // over-written by re-loading settings file while we're using it
    // and also to keep TabState forever for lazy loading of tabs
    gInitialSessionData = gSettings->sessionData;
    gSettings->sessionData = new Vec<SessionData*>();

    restoreSession = SettingsRestoreSession() && (len(*gInitialSessionData) > 0) && !NeedsWindowEmbeddingHacks() &&
                     !flags.quickLook && !flags.configureRestrictedUse;
    if (existingInstanceHwnd != nullptr) {
        // the session belongs to the running instance; restoring it would duplicate its documents (#6350)
        restoreSession = false;
        logf("not restoring a session because the same exe is already running\n");
    }

    showStartPage =
        !restoreSession && len(flags.fileNames) == 0 && SettingsRememberOpenedFiles() && gSettings->showStartPage;

    // ShGetFileInfoW triggers ASAN deep in Windows code so probably not my fault
    if (showStartPage) {
        // make the shell prepare the image list, so that it's ready when the first window's loaded
        SHFILEINFOW sfi{};
        uint flg = SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES;
        SHGetFileInfoW(L".pdf", 0, &sfi, sizeof(sfi), flg);
    }

    if (restoreSession) {
        LogStartupTime(
            fmt("session-restore-begin windows=%d lazy=%d", len(*gInitialSessionData), (int)gSettings->lazyLoading));
        // each window goes back to the virtual desktop it was on (#6271)
        ISumatraVirtualDesktopManager* vdm = CreateVirtualDesktopManager();
        // before any window shows: focus changes can switch the desktop
        TempStr startDesktopId = GetCurrentDesktopIdTemp(vdm);
        MainWindow* winOnCurrentDesktop = nullptr;
        int sessionGen = gInitialSessionDataGen;
        bool firstWindow = true;
        for (SessionData* data : *gInitialSessionData) {
            // create window hidden to avoid flashing the about page
            win = CreateAndShowMainWindow(data, false);
            if (!win) {
                // CreateWindowEx failed; the code below creates a window or exits
                logf("WinMain: CreateAndShowMainWindow() failed while restoring the session, stopping\n");
                break;
            }
            int nRestore = 0;
            for (TabState* state : *data->tabStates) {
                if (len(state->filePath) != 0) {
                    nRestore++;
                }
            }
            int restored = 0;
            StripGroupRestore groupsRestore;
            for (TabState* state : *data->tabStates) {
                if (len(state->filePath) == 0) {
                    logf("WinMain: skipping RestoreTabOnStartup() because state->filePath is empty\n");
                    continue;
                }
                restored++;
                int nTabsBefore = win->TabCount();
                RestoreTabOnStartup(win, state, gSettings->lazyLoading, restored != nRestore);
                if (win->TabCount() > nTabsBefore) {
                    StripGroupRestoreTab(win, win->GetTab(win->TabCount() - 1), state, groupsRestore);
                }
            }
            win->currentTabTemp = nullptr;
            // a browser-view (CHM / markdown) tab loads synchronously and is
            // win->ctrl, but AddTabToWindow selected the last restored tab.
            // Select the loaded tab so TabsSelect closes it when switching away
            if (win->ctrl) {
                WindowTab* loaded = FindTabByController(win->ctrl);
                if (loaded) {
                    win->tabsCtrl->SetSelected(win->GetTabIdx(loaded));
                }
            }
            if (nRestore > 0) {
                UpdateTabWidth(win);
            }
            // TabIndex is 1-based among document tabs (home tab is not in TabStates).
            // Also accept legacy sessions that stored a UI index including home.
            {
                auto tabs = win->Tabs();
                int nTabs = len(tabs);
                int selectIdx = 0;
                int want = data->tabIndex; // 1-based
                int docOrdinal = 0;
                int firstDocIdx = -1;
                int matchDocIdx = -1;
                for (int i = 0; i < nTabs; i++) {
                    if (tabs[i]->IsAboutTab()) {
                        continue;
                    }
                    if (firstDocIdx < 0) {
                        firstDocIdx = i;
                    }
                    docOrdinal++;
                    if (docOrdinal == want) {
                        matchDocIdx = i;
                    }
                }
                if (matchDocIdx >= 0) {
                    selectIdx = matchDocIdx;
                } else if (want >= 1 && want <= nTabs && !tabs[want - 1]->IsAboutTab()) {
                    // legacy: UI index including home
                    selectIdx = want - 1;
                } else if (firstDocIdx >= 0) {
                    selectIdx = firstDocIdx;
                }
                TabsSelect(win, selectIdx);
            }
            StripGroupRestoreDone(win, groupsRestore);
            if (gSettings->lazyLoading) {
                // trigger loading of the document
                StartLazyTabLoad(win);
            }
            int windowState = data->windowState;
            TempStr desktopId = str::DupTemp(data->virtualDesktopId);
            HWND hwndFrame = win->hwndFrame;
            if (firstWindow) {
                LogStartupTime(fmt("first-window-tabs-restored attempted=%d", nRestore));
            }
            ShowMainWindow(win, windowState);
            // COM calls to the shell dispatch incoming sent messages: a DDE
            // [CmdExit] can close win and re-save (free) the session data
            MoveWindowToVirtualDesktop(vdm, hwndFrame, desktopId);
            bool onCurrentDesktop = IsWindowOnCurrentDesktop(vdm, hwndFrame);
            if (firstWindow) {
                LogStartupTime(StrL("first-window-virtual-desktop-checked"));
                firstWindow = false;
            }
            if (!IsMainWindowValid(win) || sessionGen != gInitialSessionDataGen) {
                logf("WinMain: window closed or session re-saved while restoring, stopping\n");
                if (!IsMainWindowValid(win)) {
                    win = nullptr;
                }
                break;
            }
            if (onCurrentDesktop) {
                winOnCurrentDesktop = win;
            }
            // Docs were loaded while the frame was hidden (normal windowPos size).
            // After maximize / fullscreen, force DisplayModel to match the
            // final canvas so scroll isn't stuck on the pre-show viewport
            // (related to #5753 / #5823). ShowMainWindow already RelayoutFrame'd
            // a normal window to its restored size.
            if (win->IsDocLoaded() && (windowState == WIN_STATE_MAXIMIZED || windowState == WIN_STATE_FULLSCREEN)) {
                win->canvasRc = {};
                win->UpdateCanvasSize();
            }
        }
        // all windows went to other desktops: keep the user on the launch
        // desktop with an empty window instead of following the last one
        if (!winOnCurrentDesktop && win) {
            MainWindow* emptyWin = CreateAndShowMainWindow(nullptr);
            if (emptyWin) {
                MoveWindowToVirtualDesktop(vdm, emptyWin->hwndFrame, startDesktopId);
                SetForegroundWindow(emptyWin->hwndFrame);
                winOnCurrentDesktop = emptyWin;
                win = emptyWin;
            }
        }
        if (vdm) {
            vdm->Release();
        }
        // the last window shown took the foreground; if it went to another
        // desktop, a window that stayed gets it and the cmd-line files instead
        if (winOnCurrentDesktop && winOnCurrentDesktop != win && IsMainWindowValid(winOnCurrentDesktop)) {
            win = winOnCurrentDesktop;
            SetForegroundWindow(win->hwndFrame);
        }
        LogStartupTime(StrL("session-restore-end"));
    }

    for (Str path : flags.fileNames) {
        if (restoreSession) {
            auto* tab = FindTabByFilePath(path);
            if (tab) {
                tabToSelect = tab;
                openedCmdLineFile = true;
                if (len(flags.forwardSearchOrigin) == 0 || !flags.forwardSearchLine) {
                    continue;
                }
                // the result shows in the window's current tab, which may be another file
                SelectTabInWindow(tab);
                DisplayModel* dm = tab->win ? tab->win->AsFixed() : nullptr;
                if (dm && dm->pdfSync) {
                    int page;
                    Vec<Rect> rects;
                    TempStr srcPath = path::NormalizeTemp(flags.forwardSearchOrigin);
                    int ret = dm->pdfSync->SourceToDoc(srcPath, flags.forwardSearchLine, 0, &page, rects);
                    ShowForwardSearchResult(tab->win, srcPath, flags.forwardSearchLine, 0, ret, page, rects);
                }
                continue;
            }
        }
        // Same path can appear twice on the cmdline (Directory Opus "%1" "%2" …)
        // or already be mid-load from a reuseInstance open that arrived during
        // an earlier password dialog.
        if (IsDocumentOpenOrLoading(path)) {
            if (auto* existing = FindMainWindowByFile(path, true)) {
                win = existing;
                tabToSelect = FindTabByFilePath(path);
                openedCmdLineFile = true;
            }
            continue;
        }
        win = LoadOnStartup(path, flags, !openedCmdLineFile);
        if (!win) {
            exitCode++;
            continue;
        }
        openedCmdLineFile = true;
        if (flags.printDialog) {
            // one dialog per file, one after another: only the classic one is modal
            PrintUI ui = len(flags.fileNames) > 1 ? PrintUI::Classic : PrintUI::Auto;
            PrintCurrentFile(win, flags.exitWhenDone, false, ui);
        }
    }
    if (tabToSelect) {
        SelectTabInWindow(tabToSelect);
        MaybeStartSearch(tabToSelect->win, flags.search);
        MaybeGoTo(tabToSelect->win, flags.namedDest, flags.pageNumber);
        if (tabToSelect->win->IsDocLoaded()) {
            ApplyStartupView(tabToSelect->win, flags);
        }
    }

    nWithDde = len(gDdeOpenOnStartup);
    if (nWithDde > 0) {
        logf("Loading %d documents queued by dde open\n", nWithDde);
        // Windows delivers files multi-opened in Explorer one at a time, in
        // arbitrary arrival order. Sort before creating tabs so that they open
        // in natural name order (lec1, lec2, ... lec10) (issue #6087)
        SortNatural(&gDdeOpenOnStartup);
        for (Str path : gDdeOpenOnStartup) {
            // Always skip paths already open or mid-load (not only when restoring a
            // session). Multi-select of password PDFs from Explorer commonly queues
            // a DDE open for a file that was also already started (fixes #4576).
            if (IsDocumentOpenOrLoading(path)) {
                logf("LoadOnStartup/dde: skipping already open/loading '%s'\n", path);
                continue;
            }
            win = LoadOnStartup(path, flags, !win);
            if (!win) {
                exitCode++;
            }
        }
        gDdeOpenOnStartup.Reset();
    }

    gIsStartup = false;

    if (len(flags.fileNames) > 0 && !win) {
        // failed to create any window, even though there
        // were files to load (or show a failure message for)
        goto Exit;
    }
    if (flags.printDialog && flags.exitWhenDone) {
        goto Exit;
    }

    if (!win) {
        win = CreateAndShowMainWindow();
        if (!win) {
            goto Exit;
        }
    }
    // showing a window can dispatch incoming sent messages: a DDE [CmdExit]
    // handled there closes and frees it
    if (!IsMainWindowValid(win)) {
        logf("WinMain: window closed during startup, windows left: %d\n", len(gWindows));
        if (len(gWindows) == 0) {
            goto Exit;
        }
        win = gWindows[0];
    }
    if (flags.configureRestrictedUse) {
        ShowConfigureRestrictedUseDialog(win);
    }
    if (flags.quickLook && win) {
        win->isQuickLook = true;
        ApplyExplorerQuickLookChrome(win);
    }

    if (len(flags.fileNames) == 0) {
        FlagsEnterFullscreen(flags, win);
    }

    if (flags.stressTestPath) {
        // don't save file history and preference changes
        RestrictPolicies(Perm::SavePreferences);
        RebuildMenuBarForWindow(win);
        StartStressTest(&flags, win);
    }

    // only hide newly missing files when showing the start page on startup
    if (showStartPage && FileHistoryGet(0)) {
        RemoveNonExistentFilesAsync();
    }
    RegenerateMissingThumbnails();
    // call this once it's clear whether Perm::SavePreferences has been granted
    RegisterSettingsForFileChanges();

    // Change current directory for 2 reasons:
    // * prevent dll hijacking (LoadLibrary first loads from current directory
    //   which could be browser's download directory, which is an easy target
    //   for attackers to put their own fake dlls).
    //   For this to work we also have to /delayload all libraries otherwise
    //   they will be loaded even before WinMain executes.
    // * to not keep a directory opened (and therefore un-deletable) when
    //   launched by double-clicking on a file. In that case the OS sets
    //   current directory to where the file is which means we keep it open
    //   even if the file itself is closed.
    //  \Documents is a good directory to use
    ChangeCurrDirToDocuments();

    StartAsyncUpdateCheck(win, UpdateCheck::Automatic);

    if (IsDebuggerPresent()) {
        // helps when running from 10x under debugger
        // BringWindowToTop(win->hwndFrame);
    }

    {
        auto fn = MkFunc0Void(DeleteStaleFilesAsync);
        RunAsync(fn, StrL("DeleteStaleFilesAsync"));
    }

    // needed if RememberOpenedFiles = false
    // https://github.com/sumatrapdfreader/sumatrapdf/issues/5456
    PostForWindow(win, LayoutAndFocusOnStartup, "LayoutAndFocusOnStartup");

    // home-page bottom bar if we lost default-app status for registered extensions
    if (showStartPage) {
        PostForWindow(win, MaybeShowDefaultAppNotification, "MaybeShowDefaultAppNotification");
    }

    StartSumatraControl(flags.controlPipeName);

    // Tests drive us with posted messages, which carry their own MK_CONTROL etc.
    // but don't touch the key state. A new thread inherits the machine's key
    // state, so a Ctrl stuck down (a key-up lost over RDP, which can't be
    // released while the session is disconnected) would chord every posted key,
    // click and wheel notch.
    if (flags.forTesting || flags.controlPipeName) {
        int nDown = ReleaseThreadKeyState();
        if (nDown > 0) {
            logf("WinMain: released %d keys held down on this machine\n", nDown);
        }
    }

    {
        bool detectInPreview = gIsPreReleaseBuild && gSettings->debugDetectBlockedUI;
        if (gIsDebugBuild || detectInPreview) {
            StartUiHangDetector(detectInPreview ? GetLogFilePathTemp() : Str{});
        }
    }

    LogStartupTime(StrL("message-loop-enter"));
    exitCode = RunMessageLoop();
    StopUiHangDetector();
    SafeCloseHandle(&hMutex);
    CleanUpThumbnailCache();

Exit:
    StopOcrDiscovery();
    SavePerfLog();
    // logf("Exiting with exit code: %d\n", exitCode);
    UnregisterSettingsForFileChanges();

    HandleRedirectedConsoleOnShutdown();
    DeleteManualBrowserWindow();

    LogArenaStats(StrL("temp arena"), GetTempArena());
    LogArenaStats(StrL("perm arena"), gPermArena);

    // Only a bare -log opens the log at exit, as a convenience for finding it.
    // -log-to-file says where it goes, so opening it just spawns a stray editor
    // window per run (and, depending on the .txt association, could even launch
    // another non-testing SumatraPDF that saves settings), which is never what
    // an automated test driving the app wants.
    bool openLogAtExit = !logFileBecauseDebug && !gForTesting && len(flags.logFile) == 0;
    if (openLogAtExit) {
        LaunchFileIfExists(logFilePath);
    }
    str::FreePtr(&logFilePath);
    if (AreDangerousThreadsPending()) {
        if (gIsDebugBuild) {
            // in debug builds wait for the threads instead of fast-exiting so
            // that full cleanup runs and leak trackers only report real leaks.
            // Heading-TOC / annot-load workers decrement the counter from a
            // uitask. After the message loop has exited those tasks never run
            // unless we drain here, so a Sleep-only wait never ends.
            log(StrL("waiting for dangerous threads to finish instead of fast exit\n"));
            TimeStamp waitStart = TimeGet();
            while (AreDangerousThreadsPending()) {
                uitask::DrainQueue();
                if (TimeSinceInMs(waitStart) > 10000) {
                    log(StrL("timed out waiting for dangerous threads\n"));
                    break;
                }
                ::Sleep(50);
            }
        } else {
            fastExit = true;
        }
    }
    // Deferred ScheduleSaveSettings posts may still be in the queue, and a
    // fast ExitProcess never drains it. Flush while windows (and FileHistory)
    // are still alive. No-op if OnMenuExit already saved (gDontSaveSettings).
    FlushScheduledSaveSettings();
    if (fastExit) {
        // leave all the remaining clean-up to the OS
        // (as recommended for a quick exit)
        // note: this intentionally skips freeing engines/windows, so leak
        // trackers will report everything still allocated
        log(StrL("fast exit: skipping cleanup, leak reports are expected\n"));
        ::ExitProcess(exitCode);
    }

    if (gInitialSessionData) {
        FreeSessionDataVec(gInitialSessionData);
        delete gInitialSessionData;
        gInitialSessionData = nullptr;
    }
    FreeExternalViewers();
    while (len(gWindows) > 0) {
        DeleteMainWindow(gWindows[0]);
    }
    WebViewShutdown();
    TempStr webViewDataDir = GetWebViewDataDirTemp();
    if (dir::Exists(webViewDataDir)) {
        bool removed = dir::RemoveAll(webViewDataDir);
        logf("WebView shutdown: remove profile '%s' -> %d\n", webViewDataDir, (int)removed);
    }

    DeleteCachedCursors();
    DeleteLaserPointerCursor();
    DeleteAnnotationPlacementCursors();
    DeleteCreatedFonts();
    DeleteBitmap(gBitmapReloadingCue);
    // all frame/canvas windows are destroyed by now
    DeleteBrush(gWinClassBgBrush);

    // must run before uitask::Destroy() (these deletes are queued as ui tasks)
    // and before gRenderCache goes away (the waiting threads use it)
    WaitForPendingControllerDeletes();

    // FreeType faces alias the system-font cache until the engine is destroyed.
    if (EngineMupdfCount() > 0) {
        log(StrL("waiting for engines before freeing system fonts\n"));
        TimeStamp fontWaitStart = TimeGet();
        while (EngineMupdfCount() > 0) {
            uitask::DrainQueue();
            if (TimeSinceInMs(fontWaitStart) > 90000) {
                log(StrL("timed out waiting for engines; leaking system font cache\n"));
                break;
            }
            ::Sleep(50);
        }
    }
    if (EngineMupdfCount() == 0) {
        destroy_system_font_list();
    }

    PlatformFontDestroy();
    uitask::Destroy();
    trans::Destroy();

    FreeAcceleratorTables();

    FileWatcherWaitForShutdown();
    delete gRenderCache;

    // must be after uitask::Destroy() because we might have queued ReloadSettings()
    // which crashes if gSettings is freed
    FileHistorySetStates(nullptr);
    CleanUpSettings();
    FreeAnnotationClipboard();
    DeleteSyncTempFiles();
    ShutdownWin11Printing();
    DeleteAIChatWebViewDataDirs();

    ShutdownCleanup();
    EngineEbookCleanup();
    FreeCustomCommands();
    FreeThemes();

    // it's still possible to crash after this (destructors of static classes,
    // atexit() code etc.) point, but it's very unlikely
    if (!gIsAsanBuild) {
        UninstallCrashHandler();
    }
    DeleteAppTools();
    DestroyPerfLog();
    DestroyLogging();
    DestroyTempArena();
    DestroyPermArena();
    FreeLibsumatrapdfDll();

#if IS_ASAN
    // ExitProcess kills other threads first; one killed inside ASan's free hook
    // leaves its lock held and a DLL detach that frees memory then hangs forever
    fflush(nullptr);
    ::TerminateProcess(GetCurrentProcess(), (UINT)exitCode);
#endif
    return exitCode;
}
