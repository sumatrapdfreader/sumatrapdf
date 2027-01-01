/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct AnnotCreateArgs;
struct CustomCommand;
struct IPageElement;
enum class FileType : u8;

#include "OverlayScrollbar.h"

constexpr const WCHAR* kFrameClassName = L"SUMATRA_PDF_FRAME";

constexpr int kFrameResizeHitTest = 5;

extern bool gRedrawLog;
extern bool gTestFailSavePrompt;

constexpr const char* kWebsiteURL = "https://www.sumatrapdfreader.org/";
constexpr const char* kManualURL = "https://www.sumatrapdfreader.org/manual";
constexpr const char* kContributeTranslationsURL = "https://www.sumatrapdfreader.org/docs/Contribute-translation";

#ifndef kCrashReportUrl
#define kCrashReportUrl "https://www.sumatrapdfreader.org/docs/Contribute-to-SumatraPDF"
#endif

// scrolls half a page down/up (needed for Shift+Up/Down)
constexpr int kSbHalfPageUp = (WM_USER + 102);
constexpr int kSbHalfPageDown = (WM_USER + 103);

constexpr int kHideCursorTimerID = 3;
constexpr int kHideCursorDelayInMs = 3000;

constexpr int kRepaintTimerID = 1;

constexpr int kAutoReloadTimerID = 5;

// polls the mouse for the floating sidebar (SidebarAutoHide)
constexpr UINT_PTR kSidebarOverlayTimerID = 18;
enum class SidebarOverlayUpdate {
    Layout,
    Mouse
};

// debounce: coalesce bursts of file-change notifications (a single save can
// fire several) into one reload. SetTimer() with the same id resets it, so the
// reload only happens once the file has been quiet for this long (#5690).
// The timer also re-arms itself while the file keeps changing, so a slow
// writer doesn't get us to load a half-written document
constexpr int kAutoReloadDelayInMs = 500;
// stop waiting for the writer after this long and reload whatever is there
constexpr u64 kAutoReloadMaxWaitMs = 5000;

#include "Permissions.h"
#include "SidebarMetrics.h"

struct FileHistory;
struct MainWindow;
extern Func1<MainWindow*> gAfterLayout;
extern Func0 gOnSessionRestored;
void ShowWinScrollBar(HWND hwnd, int bar, BOOL show);
void CancelDrag(MainWindow* win);
void NotifySessionRestoreFinished();
bool IsSessionRestoreFinished();
void LogFirstPageBitmap();
bool HasPendingDocumentLoads();
bool AreLoadThreadsActive();
// tells the frame's virtual tree which splitters exist (they are created
// with their panes)
void FrameSyncSplitters(MainWindow*);
void UpdateSidebarOverlay(MainWindow*, SidebarOverlayUpdate);
void SetSidebarTestCursor(Point pt);
void SetAnnotCreateArgs(AnnotCreateArgs&, CustomCommand*);
// how warm the night light makes pages, 0 when it is off
int NightLightStrength();
void SetInsertTextCreateArgs(AnnotCreateArgs&, CustomCommand*);
void SetCommentHighlightArgs(AnnotCreateArgs&, CustomCommand*);
void BeginPdfEditOperation(MainWindow*, const char* name);
void EndPdfEditOperation(MainWindow*);
struct NotificationWnd;
struct RenderCache;
struct WindowTab;
struct SessionData;
struct Flags;

// all defined in SumatraPDF.cpp
extern Flags* gCli;

extern Str gPluginURL;
extern bool gMyWindowWasEmbedded;
extern RenderCache* gRenderCache;
extern AtomicInt gTestLoadDelayMs;

extern bool gSupressNextAltMenuTrigger;
extern HBITMAP gBitmapReloadingCue;
extern HCURSOR gCursorDrag;
extern HWND gLastActiveFrameHwnd;

struct DocController;
extern DocController* gMostRecentlyOpenedDoc;

struct DocControllerCallback;
DocControllerCallback* CreateControllerCallbackHandler(MainWindow* win);

#define gPluginMode ((bool)gPluginURL)

bool SettingsUseTabs();
void ApplyMenuBarVisibility(MainWindow* win);
bool SettingsRememberOpenedFiles();

struct Settings;
void CrashHandlerSetSettings(const Settings* settings);

void InitializePolicies(bool restrict);
bool HasPermission(Perm permission);
bool CanAccessDisk();
TempStr PickImageFilePathTemp(HWND hwnd);
TempStr PickPdfFilePathTemp(HWND hwnd);
TempStr AskForFolderTemp(HWND owner, Str title, Str startDir);
bool AnnotationsAreDisabled();
bool IsUIRtl();
bool SumatraLaunchBrowser(Str url);
void LaunchDocumentation(Str docURI);
bool MaybeLaunchDocumentation(Str url);
bool OpenFileExternally(Str path);
void CloseCurrentTab(MainWindow* win, bool quitIfLast);
void CloseTab(WindowTab* tab, bool quitIfLast);
bool MaybeSaveAnnotations(WindowTab* tab);
bool SaveAnnotationsToExistingFile(WindowTab*);
bool SaveAnnotationsToMaybeNewPdfFile(WindowTab*);
enum class UnsavedChangesAction {
    Discard,
    SaveExisting,
    SaveNew
};
bool ResolveUnsavedChanges(WindowTab* tab, UnsavedChangesAction action, Str newPath = {});
void DeleteFileFromDiskAndHistory(Str path);
WindowTab* FindTabByFilePath(Str path, MainWindow* limitWin = nullptr);
WindowTab* FindTabInWindow(Str path, MainWindow* win);
// the tab that currently owns this controller, null if it is no longer shown
WindowTab* FindTabByController(DocController*);
bool CanCloseWindow(MainWindow* win);
void CloseWindow(MainWindow* win, bool quitIfLast, bool forceClose = false);
void PostAppExit();
enum class SidebarResizeFrame {
    Keep,
    Adjust
};
void SetSidebarVisibility(MainWindow* win, bool topVisible, bool bottomVisible,
                          SidebarResizeFrame = SidebarResizeFrame::Keep);
void SetTocVisibility(MainWindow* win, bool tocVisible, SidebarResizeFrame = SidebarResizeFrame::Keep);
void RememberFavTreeExpansionState(MainWindow* win);
void AdvanceFocus(MainWindow* win);
void SetCurrentLanguageAndRefreshUI(Str langCode);
void RefreshUIForLanguage();
#if OS_WIN
// SumatraPDFCommon.cpp: a reused instance gets the launch's settings options
void ApplySettingsFlagsFromCmdLine(WStr cmdLine);
#endif
void UpdateDocumentColors();
void MaybeRedrawHomePage();
Str NextCursorPositionUnitName(MainWindow*);
void UpdateFixedPageScrollbarsVisibility();

// scrollbar mode values: "windows\0smart\0overlay\0hidden\0"
constexpr int kScrollbarWindows = 0;
constexpr int kScrollbarSmart = 1;
constexpr int kScrollbarOverlay = 2;
constexpr int kScrollbarHidden = 3;
extern SeqStrings gScrollbarModeNames;
int ScrollbarModeFromPrefs();

bool ScrollbarsAreHidden();
bool ScrollbarsUseOverlay();
OverlayScrollbar::Mode ScrollbarsOverlayMode();

// toolbar mode values: "show\0hide\0overlay\0" (Toolbar and Fullscreen.Toolbar)
constexpr int kToolbarShow = 0;
constexpr int kToolbarHide = 1;
constexpr int kToolbarOverlay = 2;
extern SeqStrings gToolbarModeNames;
int ToolbarModeFromPrefs();
bool ToolbarModeIsHidden();
void SetToolbarMode(int mode);
int FullscreenToolbarModeFromPrefs();
void SetFullscreenToolbarMode(int mode);
void SyncLegacyToolbarSettings();
// the modes in the order of the menu
constexpr int kToolbarModesInMenu[] = {kToolbarShow, kToolbarOverlay, kToolbarHide};
void CreateToolbarModeCommands();
int ToolbarModeCmdId(int mode);
Str ToolbarModeDisplayName(int mode);
void RunSetToolbarModeCmd(MainWindow* win, CustomCommand* cmd);

// toolbar position values: "top\0bottom\0"
constexpr int kToolbarTop = 0;
constexpr int kToolbarBottom = 1;
extern SeqStrings gToolbarPositionNames;
int ToolbarPositionFromPrefs();
bool ToolbarAtBottom();
void UpdateTabFileDisplayStateForTab(WindowTab* tab);
void ReloadDocument(MainWindow* win, bool autoRefresh, bool canAskForPassword = true);
void AutoReloadDocument(MainWindow* win, bool canAskForPassword);
void DeleteControllerAsync(DocController* ctrl);
void ToggleFullScreen(MainWindow* win, bool presentation = false);

// flags for ScheduleUiUpdate
// relayout unless nothing layout-affecting changed (RelayoutFrame compares
// against MainWindow::uiState.layout)
constexpr u32 kUiRelayout = 0x1;
// relayout even when the tracked layout state looks unchanged (something
// outside of it changed: fonts, tab width, menu bar height, ...)
constexpr u32 kUiForceRelayout = 0x2;
constexpr u32 kUiToolbarDirty = 0x4; // repaint the toolbar
constexpr u32 kUiTabsDirty = 0x8;    // repaint the tab bar
// this request doesn't need the toolbars re-fit (sidebar/splitter changes);
// ignored if another pending request wants them updated
constexpr u32 kUiNoToolbars = 0x10;
constexpr u32 kUiSidebarDirty = 0x20; // repaint toc/favorites boxes and their splitters
constexpr u32 kUiPanelsDrag = 0x40;   // live drag of the splitter between the sidebar panels

void ScheduleUiUpdate(MainWindow* win, u32 flags = kUiRelayout, int sidebarDx = -1);
void DuplicateTabInNewWindow(WindowTab* tab);
void DuplicateTabInNewTab(WindowTab* tab);
void CopyFilePath(WindowTab*);
void CopyLocationToClipboard(WindowTab*);

MainWindow* FindMainWindowByFile(Str file, bool focusTab, MainWindow* limitWin = nullptr);
MainWindow* FindMainWindowToActivate(Str file, MainWindow* limitWin = nullptr);
MainWindow* FindMainWindowBySyncFile(Str path, bool focusTab);
void ExecuteCmd(MainWindow* win, int cmdId);
void OpenNextPrevFileInFolder(MainWindow* win, bool forward, Str pathToDelete = {});
void SelectTabInWindow(WindowTab*);

bool IsDocumentOpenOrLoading(Str file);
void BeginDocumentLoad(Str file);
void EndDocumentLoad(Str file);

class EngineBase;
struct DocController;
struct FileArgs;
enum class NotifCorner : int; // full definition in Notifications.h

enum class LoadResult {
    Loaded,
    Failed,
    Canceled
};

// LoadDocument carries a lot of state, this holds them in one place
struct LoadArgs {
    explicit LoadArgs(Str origPath, MainWindow* win);
    ~LoadArgs();

    Str FilePath() const;
    void SetFilePath(Str path);
    Str DisplayName() const;
    void SetDisplayName(Str name);
    LoadArgs* CloneForAsync();
    void NotifyFinished(LoadResult);

    // an already-open engine to show instead of loading the file. Owned:
    // ~LoadArgs releases it unless a controller took it
    EngineBase* engine = nullptr;
    // we don't own those values
    MainWindow* win = nullptr;
    // HWND only (not MainWindow*): password UI parent for the load thread. The
    // window may close while loading; never dereference win on the load thread.
    HWND hwndPwdParent = nullptr;

    bool showWin = true;
    bool forceReuse = false;
    // do not add as a tab of an existing window (-new-window with several files)
    bool forceNewWindow = false;
    // over-writes placeWindow and other flags and forces no changing
    // of window location after loading
    bool noPlaceWindow = false;

    // for internal use
    bool isNewWindow = false;
    bool placeWindow = true;
    // TODO: this is hacky. I save prefs too frequently. Need to go over
    // and rationalize all SaveSettings() calls
    bool noSavePrefs = false;

    bool lazyLoad = false;
    bool deferTabUpdate = false;
    bool async = false;
    bool deferLoadingUi = false;
    bool activateExisting = false;
    // do not add to File History / Windows Recent (CmdOpenFileNoHistory)
    bool skipHistory = false;
    // with activateExisting: only switch to an existing tab in args->win (UI
    // open paths). DDE and other global lookups leave this false.
    bool activateExistingInWindow = false;

    DisplayMode initialDisplayMode = DisplayMode::Automatic;
    float initialZoom = kInvalidZoom;
    float ebookLayoutAspect = 0;

    DocController* ctrl = nullptr;

    FileArgs* fileArgs = nullptr;

    TabState* tabState = nullptr;
    // Clone() deep-copies tabState so an async or parked load never reads a
    // session snapshot that SaveSettings() has since rebuilt
    bool ownsTabState = false;
    WindowTab* targetTab = nullptr;

    Func1<LoadResult> onFinished;

  private:
    Str fileName;
    Str displayName;
};

TempStr FolderLoadingMessageTemp(WindowTab* tab);

struct PasswordUI;

MainWindow* LoadDocument(LoadArgs* args);
MainWindow* LoadDocument(MainWindow* win, Str path);
void RememberDefaultWindowPosition(MainWindow* win);
MainWindow* LoadDocumentFinish(LoadArgs* args);
void StartLoadDocument(LoadArgs* args);
void StartLoadDocuments(StrVec& paths, MainWindow* win, bool skipHistory = false);
MainWindow* CreateAndShowMainWindow(SessionData* data = nullptr, bool showWin = true);
void ShowMainWindow(MainWindow* win, int windowState);
DocController* CreateControllerForEngineOrFile(EngineBase* engine, Str path, PasswordUI* pwdUI, MainWindow* win);
bool OpenDocumentFromMemory(MainWindow* win, Str data, Str nameHint);

uint MbRtlReadingMaybe();
void MessageBoxWarning(HWND hwnd, Str msg, Str title = {});
void UpdateCursorPositionHelper(MainWindow* win, Point pos, NotificationWnd* wnd);
void EnterFullScreen(MainWindow* win, bool presentation = false);
void ExitFullScreen(MainWindow* win);
void SwitchToFullScreen(MainWindow* win, bool presentation);
void SetCurrentLang(Str langCode);
void RebuildMenuBarForWindow(MainWindow* win);
void DeleteMainWindow(MainWindow* win);

// snapshot of settings whose changes need explicit handling beyond a settings
// reload (used by the advanced settings dialog to apply changes on Save)
struct SettingsApplyState {
    bool useTabs = false;
    bool showMenubar = false;
    bool disableAntiAlias = false;
    bool chmUseFixedPageUI = false;
    bool explorerQuickLook = false;
    // owned copy of the ebook layout inputs; ApplyChangedSettingsAndRelayout frees it
    Str ebookLayout;
    Str markdownLayout;
    Str htmlLayout;
    // owned copy of the AI chat look (AIChat section, BgColor); freed the same way
    Str aiChatStyle;
    // owned copy of ThumbnailsType; freed the same way
    Str thumbnailsType;
};
SettingsApplyState GetSettingsApplyState();
void ApplyChangedSettingsAndRelayout(const SettingsApplyState& before);

void SwitchToDisplayMode(MainWindow* win, DisplayMode displayMode, bool keepContinuous = false);
void SwitchPageLayout(MainWindow* win, DisplayMode mode, int columns, bool automatic);
void OnDocumentVerticalScrollIntent(MainWindow* win, bool down);
void DismissNextFileScrollHint(MainWindow* win);
void MainWindowRerender(MainWindow* win, bool includeNonClientArea = false);
void RerenderTabPage(WindowTab*, int pageNo);
void GetFrameNcStrips(MainWindow*, Vec<Rect>& out);
bool GetFrameTopEdge(MainWindow*, Rect& rc, Color& col);
void ForceFrameTopEdge(MainWindow*);
EngineBase* CreatePdfEngineForDialog(Str path, HWND hwnd);

TempStr PageInfoOverlayResultTemp(Str pathTwoPages, Str pathOnePage, int* exitCodeOut = nullptr);
TempStr WindowStateDuringLoadResultTemp(int* exitCodeOut = nullptr);
TempStr SaveFileAsResultTemp(Str dstPath, int* exitCodeOut);
TempStr RenameFileResultTemp(Str dstPath, int* exitCodeOut);
void ShowErrorLoadingNotification(MainWindow* win, Str path, bool noSavePrefs, bool showWin = true);
void ShowFileInFolder(MainWindow* win, Str path);
void SmartZoom(MainWindow* win, float factor, Point* pt, bool smartZoom);
TempStr GetSumatraDataDirTemp();
TempStr GetSumatraBuildSpecificDirTemp();

extern Kind kNotifTemporaryFile;
