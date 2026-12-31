/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct AIChatAPIRequest;
struct SelectionOnPage;
struct MainWindow;
struct DocController;
struct DisplayModel;
struct ChmModel;
struct MarkdownModel;
struct BrowserDocController;
class EngineBase;
struct TocTree;
struct TabState;
struct Annotation;
struct WatchedFile;
struct HexView;
#if !defined(SUMATRA_NG)
struct LoadArgs;
#endif
struct ReadAloudHighlightMap;

struct PdfSigResult;
struct OcrBatchReport;
struct FindMatch;

// The window owns the controls and workers. A tab moved to another window
// also needs to recover the active match in a new TextSearch.
struct TabFindState {
    Str text;
    Str pages;
    bool visible = false;
    bool matchCase = false;
    bool wholeWord = false;
    bool wildcards = false;
    bool startMarked = false;
    bool pending = false;
    int browserPage = 0;
    int browserHit = 0;
    bool modified = false;
    bool capped = false;
    bool snippets = false;
    u64 activeMatch = 0;
    u64 revision = 0;
    void* engine = nullptr; // identity of a completed count, never dereferenced
    Vec<u64> positions;
    Vec<FindMatch> matches;
    ~TabFindState();
};

#if defined(SUMATRA_NG)
enum class SidebarContent {
    Bookmarks,
    Thumbnails,
    Favorites,
    Signatures,
    Layers,
};
#else

// what a sidebar panel shows
enum class SidebarView {
    Bookmarks,
    Thumbnails,
    Favorites,
    Signatures,
    Layers,
};
constexpr int kSidebarViewCount = 5;
static_assert(kSidebarViewCount == (int)SidebarView::Layers + 1);

SidebarView SidebarViewFromStr(Str s, SidebarView def);
Str SidebarViewToStr(SidebarView);
#endif

// why a started auto-scroll isn't moving; one reason at a time
enum class AutoScrollStop {
    None, // scrolling
    User,
    AtEnd,     // reached the end in the scroll direction
    TimeUp,    // ReadingAutoScrollMinutes ran out
    Minimized, // resumes on restore
};

struct AutoScroll {
    bool on = false;
    AutoScrollStop stop = AutoScrollStop::None;
    int dir = 1;
    float accum = 0;
    i64 lastQpc = 0;
    // seconds scrolled since start, for ReadingAutoScrollMinutes
    float runSec = 0;

    bool IsStopped() const { return stop != AutoScrollStop::None; }
};

struct ReadingBarTab {
    Vec<RectF> paragraphs;
    int focusPage = 0;
    int focusIndex = 0;
    int focusWheel = 0;
    bool on = false;
    float yFrac = 0.40f;
};

// per-tab state of one AI chat provider (see AIChatPanel.cpp)
struct AIChatTabState {
    ~AIChatTabState();
    Str sessionId;
    str::Builder chatLog;
    AIChatAPIRequest* apiRequest = nullptr;
    str::Builder apiMessages;
    str::Builder apiReply;
    Str apiIdentity;
    AIContext apiContext = AIContext::Default;
    Str apiRange;
    Str apiProgress;
    Str apiContextText;
    int apiContextEngine = 0;
    bool apiFailed = false;
    void* process = nullptr;
#if OS_WIN
    void* processJob = nullptr;
#endif
    void CloseProcess(bool terminate);
    // the running turn, 0 if none: its updates are routed by this
    int turnId = 0;
};

struct Pixmap;

struct EpubImagePreview {
    Pixmap* image = nullptr;
    float zoom = 1;
    Point pan{};
    Point start{};
    Point last{};
    bool pressed = false;
    bool dragged = false;

    Rect Bounds(Size viewport);
};

constexpr i64 kTabFileSizeUnknown = -2;

/* Data related to a single document loaded into a tab/window */
/* (none of these depend on MainWindow, so that a WindowTab could
   be moved between windows once this is supported) */
struct WindowTab {
    EpubImagePreview preview;
    enum class FindMode {
        Default,
        Compact,
        Floating,
        Sidebar,
    };
    enum class LoadState {
        None,
        Loading,
        LoadedPending,
        Error,
    };
    enum class Type {
        None,
        About,
        Document,
        Favorites, // full-window favorites list (CmdFavoriteShowInTab)
        HexView,   // filePath's bytes (CmdViewAsHex)
    };
    MainWindow* win = nullptr;
    u64 lifetimeId = 0;
    DocController* ctrl = nullptr;
    HexView* hex = nullptr;
    u64 loadStartedAt = 0;
    // network-drive copy progress while loading (-1 = not in copy phase)
    i64 loadCopyBytesCopied = -1;
    i64 loadCopyBytesTotal = 0;
#if !defined(SUMATRA_NG)
    LoadArgs* pendingLoadArgs = nullptr;
    LoadArgs* pendingFolderLoad = nullptr; // owned by the background load
    void ClearPendingFolderLoad();
#endif
    // FileWatcher token for unsubscribing
    WatchedFile* watcher = nullptr;
    // list of rectangles of the last rectangular, text or image selection
    // (split by page, in user coordinates)
    Vec<SelectionOnPage>* selectionOnPage = nullptr;
    TocTree* currToc = nullptr;    // controller tree or sidebarToc
    TocTree* sidebarToc = nullptr; // owned sidebar copy
    TabState* tabState = nullptr;  // when lazy loading
    Annotation* selectedAnnotation = nullptr;
    int reviewSort = 0;
    int reviewFilter = 0;
    bool reviewDescending = false;
    // selected from the Annotations list: no property row over the page, it
    // would cover the text being read (#6675). A canvas click brings it back.
    bool selectedFromList = false;
#if !defined(SUMATRA_NG)
    HWND hwndPDFInfo = nullptr;
    HWND hwndPDFOutline = nullptr;
#endif
    // file size / mtime seen at the previous kAutoReloadTimerID tick, and when
    // the pending auto-reload was first scheduled. Used to wait out a writer
    // that is still producing the file (see kAutoReloadTimerID in Canvas.cpp)
    i64 autoReloadSize = -1;
    u64 autoReloadStartMs = 0;
    FILETIME autoReloadModTime{};
    // an async auto-reload's engine load is running on a background thread
    bool autoReloadInFlight = false;
#if defined(SUMATRA_NG)
    Countdown autoReload;
#endif
    ReadAloudHighlightMap* readAloudHighlight = nullptr;
    Str filePath;
#if OS_WIN && !defined(SUMATRA_NG)
    struct CrashOpenFile* crashOpenFile = nullptr;
#endif
    // filePath's size for the tab tooltip, looked up once per SetFilePath and
    // unsaved-state change: -1 unreadable, kTabFileSizeUnknown not yet
    i64 tooltipFileSize = kTabFileSizeUnknown;
    bool tooltipFileSizeDirty = false;
    Str displayName;
    Str tabName;       // user override for this tab only
    Str documentTitle; // normalized metadata, cached for tab painting
    // why the load failed, shown under the error message (owned; empty if we
    // couldn't tell). See FileLoadErrorReasonTemp()
    Str loadErrorReason;
    u64 pendingSplitSource = 0;
    int pendingCompareCommand = 0;
    // Keep the presentation even while Find is closed. New searches in other
    // tabs may change the defaults before this tab is shown again.
    FindMode findMode = FindMode::Default;
    Rect findWindowPos;
    TabFindState* savedFind = nullptr;
    StrVec findHistory;
    Str pendingFindText;
    // A Find in Files result selected while a restored tab is still loading.
    struct {
        int page = 0;
        int start = 0;
        int end = 0;
    } pendingFileMatch;
    bool searchScannedPages = false;
    bool autoOcr = false;
    u64 autoOcrRevision = 0;
    Vec<bool> autoOcrAttempted;
    OcrBatchReport* ocrBatchReport = nullptr;
    // text of win->hwndFrame when the tab is selected
    Str frameTitle;
    // an array of ids for ToC items that have been expanded/collapsed by user
    Vec<int> tocState;
    Str readAloudText;
    // per-provider AI chat state, indexed by AIChatBackend
    // (0 = Claude, 1 = Grok, 2 = Codex, 3 = AntiGravity)
    AIChatTabState aiChat[kAIChatProviderCount];
    Type type = Type::None;
    LoadState loadState = LoadState::None;
    // previous View settings, needed when unchecking the Fit Width/Page toolbar buttons
    float prevZoomVirtual{kInvalidZoom};
    DisplayMode prevDisplayMode{DisplayMode::Automatic};
    int prevColumns = 0;
    bool prevAutomaticColumns = false;
    // per-document background color from FileState; kColorUnset = use default
    Color bgColor = kColorUnset;
    // per-document tab color from FileState; kColorUnset = use default
    Color tabColor = kColorUnset;
    // id of the window's StripGroup the tab is in; 0: none
    int stripGroupId = 0;
    bool multiSelected = false;

    // which AI chat sidebar is open for this tab
    // (-1 = none; 0 = Claude, 1 = Grok, 2 = Codex, 3 = AntiGravity)
    int aiChatPanelOpen = -1;
    int readAloudResumePos = -1;
    // utf8 offset in the highlight map where readAloudText[0] maps to
    int readAloudHighlightBase = 0;
    // current chunk within readAloudText (for WinRT-sized TTS segments)
    int readAloudChunkStart = 0;
    int readAloudChunkEnd = 0;
    // next chunk submitted to TtsQueueUtf8; 0 if none
    int readAloudQueuedEnd = 0;
    enum ReadAloudScope {
        ReadAloudScopeSmart = 1,
        ReadAloudScopeViewport = 2,
        ReadAloudScopeSelection = 3,
        ReadAloudScopeCursor = 4,
    };
    // how the current read-aloud session was started (for the playback bar label)
    int readAloudScope = 0;
    // canvas dimensions when the document was last visible
    Rect canvasRc;

    // state of the table of contents
    bool showToc = false;
    bool showTocPresentation = false;
#if defined(SUMATRA_NG)
    SidebarContent sidebarContent = SidebarContent::Bookmarks;
#else
    // what the sidebar's top panel shows (showToc: whether it does)
    SidebarView sidebarView = SidebarView::Bookmarks;
#endif
    // what checking the signatures found; set by a background job. Owned
    PdfSigResult* signatures = nullptr;
    // whether to auto-reload the document when the tab is selected
    bool reloadOnFocus = false;
    // opened via CmdOpenFileNoHistory: do not write File History / Windows Recent
    bool skipHistory = false;
    // a Home tab from the "+" button: an ordinary tab, unlike the pinned first one
    bool isExtraHome = false;
    // the temporary-folder notification was shown for filePath (#6437)
    bool temporaryFileNotified = false;

    // TODO: terrible hack
    bool askedToSaveAnnotations = false;
    bool didScrollToSelectedAnnotation = false; // only automatically scroll once
    bool pendingShowSelectedAnnotation = false;
    bool pendingAutoOpenAnnotList = false;
    bool hideAnnotations = false;
    // true if per-document background is explicitly set to checkered pattern
    bool bgColorCheckered = false;
    // a page of this tab has been painted from the render cache at least
    // once. Until then page placeholders paint in the theme background color
    // instead of the (possibly white) page color, so e.g. restoring a session
    // into a maximized window doesn't flash white in dark themes while the
    // first render is in flight
    bool everPaintedPage = false;
    // Skip the next file-watcher auto-reload (e.g. after we save annotations
    // and already call ReloadDocument ourselves). Consumed by kAutoReloadTimerID.
    bool ignoreNextAutoReload = false;
    // The file as our save left it, -1 while the save is running. When it no
    // longer matches, another program changed the file and the reload isn't skipped.
    i64 ownSaveSize = -1;
    FILETIME ownSaveModTime{};
    // follow the spoken word while reading; disabled when the user scrolls away
    bool readAloudAutoScroll = false;
    AutoScroll autoScroll;
    ReadingBarTab readingBar;

    explicit WindowTab(MainWindow* win);
    WindowTab(const WindowTab&) = delete;
    WindowTab& operator=(const WindowTab&) = delete;
    ~WindowTab();
#if !defined(SUMATRA_NG)
    void DropPendingLoad();
#endif

    bool IsAboutTab() const;
    bool IsPinnedHomeTab() const;
    bool IsFavoritesTab() const;
    bool IsHexTab() const;
    bool IsNonDocumentTab() const;

    DisplayModel* AsFixed() const;

    void SetFilePath(Str path);
    void SetDisplayName(Str name);

    EngineBase* GetEngine() const;
    Kind GetEngineType() const;

    ChmModel* AsChm() const;
    MarkdownModel* AsMarkdown() const;
    bool IsReadMode() const;
    bool CanToggleReadMode() const;
    void ResumeReadTranslation();
    BrowserDocController* AsBrowser() const;

    Str GetTabTitle() const;
    void UpdateDocumentTitle();
    TempStr BuildFrameTitleTemp() const;
    bool IsDocLoaded() const;
    void MoveDocBy(int dx, int dy) const;
    float NextToggleZoom() const;
    void ToggleZoom() const;
};

#if !defined(SUMATRA_NG)
bool SaveDataToFile(HWND hwndParent, Str fileName, Str data);
#endif

bool IsPdfDoc(WindowTab* tab);
bool IsEpubDoc(WindowTab* tab);
bool IsMupdfNonPdfDoc(WindowTab* tab);
bool ReadDisplayChecked(MainWindow* win, int cmdId);
bool IsCajDoc(WindowTab* tab);
TempStr LoadingMessageTemp(WindowTab* tab, Str path = {});

enum class AutoReloadTrigger {
    TabFocus,
    Timer,
    TimerInMenu,
};
enum class AutoReloadAction {
    Nothing,
    Retry,
    Reload,
};
AutoReloadAction DecideAutoReload(WindowTab* tab, AutoReloadTrigger trigger);
void BeginOwnSave(WindowTab* tab);
void EndOwnSave(WindowTab* tab);
