/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "Slideshow.h"

struct DoubleBuffer;
struct LaserTrail;
struct ContentEditState;
struct TabGroup;
struct StripGroup;
struct Edit;
struct WebviewWnd;
struct LinkHandler;
struct StressTest;
class SumatraUIAutomationProvider;
struct FrameRateWnd;
struct ReadAloudPlaybackBar;
struct ReadingAutoScrollBar;
struct VirtText;
struct VirtCloseButton;
struct PageThumbnailsCtrl;
struct SignaturesCtrl;
struct LayersCtrl;
struct SigBar;
struct PageInfoBar;
struct SidebarPanel;
struct VirtRoot;
struct VirtSplitter;
struct HBox;
struct Splitter;
struct Tooltip;
struct AnnotationHoverOverlay;
struct AnnotTextPopup;
struct CommentHover;
struct TreeView;
struct SelectionToolbar;
struct AnnotEditToolbar;
struct AnnotFilterToolbar;
struct ILayout;
struct Spacer;
struct HwndSlot;
struct VBox;
struct VirtCaptionButton;
struct DropDown;
struct Checkbox;
struct VirtButton;
struct VirtIconButton;
struct TabsCtrl;
struct TocTree;
struct TocItem;
struct FindBarWnd;
struct FindWindowWnd;
struct ToolbarVirt;
struct MeasurementToolbar;

constexpr int kMaxKeyboardLinkHintLength = 9;

// One link labeled by keyboard link following (CmdToggleKeyboardLinkFollowing).
// Stored in page coordinates so the badges stay glued to their links while
// scrolling, between the debounced recomputes.
struct KeyboardLinkTarget {
    int pageNo = 0;
    RectF rect;
    char hint[kMaxKeyboardLinkHintLength + 1]{};
    int hintLen = 0;
};

// one search match with a text snippet around it, for the floating results list
struct FindMatch {
    int startPage = 0;
    int startGlyph = 0;
    int endPage = 0;
    int endGlyph = 0;
    Str snippet;     // UTF-8, owned (freed when findMatches is rebuilt)
    Str wildcardHit; // actual text to highlight in the snippet, owned
};

// gap in pixels between top of caption and tabs; this area allows dragging the window
constexpr int kCaptionTopPadding = 8;

enum CaptionButtons {
    CB_BTN_FIRST = 0,
    CB_MINIMIZE = 0,
    CB_MAXIMIZE = 1,
    CB_RESTORE = 2,
    CB_CLOSE = 3,
    CB_MENU = 4,
    CB_SYSTEM_MENU = 5,
    CB_BTN_COUNT = 6
};

struct ButtonInfo {
    int id = -1; // CaptionButtons value
    Rect rect;
    bool highlighted = false;
    bool pressed = false;
    bool inactive = false;
    bool visible = true;
    ButtonInfo() = default;
};

struct IPageElement;
struct PageDestination;
struct TocItem;
struct DocController;
struct DocControllerCallback;
struct ChmModel;
struct MarkdownModel;
struct BrowserDocController;
struct DisplayModel;
struct WindowTab;

struct Annotation;
struct ILinkHandler;
struct RefHoverState;

// Current action being performed with a mouse
enum class MouseAction {
    None = 0,
    Dragging,
    Selecting,
    Scrolling,
    SelectingText
};

enum class ReadingBarDrag {
    None = 0,
    Move,
    ResizeTop,
    ResizeBottom,
};

// Edge / corner / interior of a rectangular selection for move/resize
// (mirrors crop handles in the save-crop-resize image dialog).
enum class SelectionDragEdge {
    None = 0,
    Left,
    Right,
    Top,
    Bottom,
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
    Move,
};

// One mode at a time: fullscreen and presentation used to be two fields, so
// both could be set. The PresentationBlack / White modes hide the page.
enum class WindowMode {
    Normal,
    FullScreen,
    Presentation,
    PresentationBlack,
    PresentationWhite,
};

// WM_GESTURE handling
struct TouchState {
    bool panStarted = false;
    POINTS panPos{};
    int panScrollOrigX = 0;
    float zoomIntermediate = 0;

    // long-press detection (issue #538). A finger resting on the glass streams
    // GID_PAN at the same spot -- that, not WM_CONTEXTMENU, is what a hold
    // looks like to an app that has gestures enabled. The gesture engine
    // reports a jump of tens of pixels when it first decides the contact is a
    // pan, so what counts is that the finger has come to rest, not that it
    // never moved: restPos/restTime are pushed forward on every move and the
    // press fires once they stop changing for long enough.
    POINTS pressRestPos{};
    DWORD pressRestTime = 0;
    bool longPressFired = false;
    // The engine's first jump is ignored. A second move means this contact is
    // scrolling, so a later pause must not select (issue #6006).
    bool panMovedOnce = false;
    bool panDidScroll = false;
};

// Which end of a touch text selection a finger is dragging (issue #538).
// A long press over a word selects it and shows a handle under each end;
// dragging a handle extends the selection from the other end.
enum class TouchSelHandle {
    None = 0,
    Start,
    End,
};

// One in-progress annotation placement. Only one kind is active at a time;
// starting a new placement finishes or cancels the previous one.
enum class AnnotPlacementKind {
    None = 0,
    Text,
    FreeText,
    Stamp,
    Caret,
    FileAttachment,
    Line,
    PolyLine,
    Shape,
    Ink,
    // not placed: each text selection made while it's on is highlighted
    Highlighter,
    // removes the ink strokes it is dragged over
    Eraser,
};

struct AnnotPlacement {
    AnnotPlacementKind kind = AnnotPlacementKind::None;
    int cmdId = 0;
    int pageNo = -1;
    Point pos;
    PointF start;
    Point end;
    RectF rect;
    Vec<PointF> points;
    Vec<int> strokeCounts;
    u64 inkGroupId = 0;
    u64 inkReleasedAt = 0;
    bool circle = false;
    bool mouseDown = false;
    bool didDrag = false;
    bool constrain = false;
    // an erase drag is under way, as one undo step
    bool erasing = false;
    // holding the pen still at the end of an ink stroke snaps it to a clean
    // shape (InkShapes.cpp): where the hold started and for how long (ng)
    Point inkHoldAnchor;
    int inkHoldMs = 0;
    // the InkShapeKind it snapped to (0: still freehand), in page coordinates
    int inkShape = 0;
    Vec<PointF> inkShapePoints;

    void Reset();
};

/* Describes position, the target (URL or file path) and infotip of a "hyperlink" */
/* Describes information related to one window with (optional) a document
   on the screen */
// Resize handle positions used when resizing annotations
enum class ResizeHandle {
    None = 0,
    TopLeft,
    Top,
    TopRight,
    Right,
    BottomRight,
    Bottom,
    BottomLeft,
    Left,
    LineStart,
    LineEnd,
    Vertex,
};

struct MainWindow { // NOLINT(clang-analyzer-optin.performance.Padding)
    explicit MainWindow(HWND hwnd);
    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;
    ~MainWindow();
    u64 lifetimeId = 0;

    // TODO: error windows currently have
    //       !IsAboutWindow() && !IsDocLoaded()
    //       which doesn't allow distinction between PDF, XPS, etc. errors
    bool IsCurrentTabAbout() const;
    bool IsDocLoaded() const;

    DisplayModel* AsFixed() const;
    ChmModel* AsChm() const;
    MarkdownModel* AsMarkdown() const;
    BrowserDocController* AsBrowser() const;

    // TODO: use CurrentTab()->ctrl instead
    DocController* ctrl = nullptr; // owned by CurrentTab()

    WindowTab* currentTabTemp = nullptr; // points into tabs
    WindowTab* CurrentTab() const;
    int TabCount() const;
    Vec<WindowTab*> Tabs() const;
    WindowTab* GetTab(int idx) const;
    int GetTabIdx(WindowTab*) const;

    HWND hwndFrame = nullptr;
    HWND hwndCanvas = nullptr;
    HWND hwndSplit = nullptr;
    bool draggingSplit = false;
    // ShowScrollBar sends WM_SIZE; ignore it until UpdateScrollbars finishes (issue #5969)
    bool suppressCanvasSizeUpdate = false;
    // popups in screen coords (find bar, overlay scrollbars, selection toolbar, ...)
    Func1List<MainWindow*>* onWindowMoved = nullptr;
    // MainWindow-owned node so overlay scrollbars follow the frame
    Func1List<MainWindow*> overlayScrollOnMoved;

    HWND hwndToolbar = nullptr;
    ToolbarVirt* toolbarVirt = nullptr;
    HWND hwndMenuReBar = nullptr;
    HWND hwndMenuToolbar = nullptr;
    Vec<int> menuBarWidths;
    int menuBarVisible = 0;
    // the search input of the active find UI (compact bar or floating window)
    DropDown* findEdit = nullptr;
    // optional "10-25" page-range field of the active find UI (issue #5694)
    Edit* findPagesEdit = nullptr;
    FindBarWnd* findBar = nullptr;       // compact toolbar overlay
    FindWindowWnd* findWindow = nullptr; // floating window variant (SearchUI)
    // owned by the toolbar layout
    Edit* pageEdit = nullptr;
    // chapter number edit, next to pageEdit; only for HasChapters() docs
    Edit* chapterEdit = nullptr;

    // the sidebar's panels, top, middle and bottom, and the full-window
    // Favorites tab's; each shows one of the views below (see SidebarPanel.h)
    SidebarPanel* sidebarTop = nullptr;
    SidebarPanel* sidebarMiddle = nullptr;
    SidebarPanel* sidebarBottom = nullptr;
    SidebarPanel* favoritesTabPanel = nullptr;

    // the Bookmarks view (PDF bookmarks etc.): VBox(filter edit, tree), owns them
    ILayout* tocViewLayout = nullptr;
    Edit* tocFilterEdit = nullptr;
    TreeView* tocTreeView = nullptr;
    // the Thumbnails view: the document's page thumbnails
    PageThumbnailsCtrl* pageThumbs = nullptr;
    SignaturesCtrl* signaturesCtrl = nullptr;
    // the Layers view: the PDF's optional content groups
    LayersCtrl* layersCtrl = nullptr;
    SigBar* sigBar = nullptr;
    // PageInfoLocation = bottom / bottom-overlay
    PageInfoBar* pageInfoBar = nullptr;
    TocTree* tocFilteredTree = nullptr;

    // whether the current tab's ToC has been loaded into the tree
    bool tocLoaded = false;
    // set to temporarily disable UpdateTocSelection
    bool tocKeepSelection = false;
    // Non-owning TOC items that match the current page (same page as best match
    // plus ancestors). Used when gShowAllMatchingTOC to multi-highlight; the
    // tree still has a single selection (the best match). Cleared with the TOC.
    Vec<TocItem*> tocMatchingItems;
    // Explicit PDF bookmark selection, separate from current-page highlights.
    Vec<u8> tocBookmarkSelection;
    int tocBookmarkAnchor = 0;
    // width of the toc/favorites sidebar; the source of truth for layout
    // (the toc box window can be hidden and its rect stale, e.g. when only
    // favorites are showing). 0 = not laid out yet
    int sidebarDx = 0;
    // extra frame width added so showing the sidebar does not shrink the canvas
    int sidebarGrewFrameDx = 0;
    bool sidebarHidden = false;

    // the Favorites view: VBox(filter edit, tree), owns them
    ILayout* favViewLayout = nullptr;
    Edit* favFilterEdit = nullptr;
    TreeView* favTreeView = nullptr;
    Vec<FileState*> expandedFavorites;

    // AI chat sidebar (right side); a single set of controls shared by all
    // providers (Claude Code, Grok Build, OpenAI Codex), see AIChatPanel.cpp
    HWND hwndAiChatBox = nullptr;
    UINT_PTR aiChatBoxSubclassId = 0;
    VirtText* aiChatLabel = nullptr;
    // HBox(label, close button), the panel's header row
    HBox* aiChatHeader = nullptr;
    VirtRoot* aiChatRoot = nullptr;
    DropDown* aiChatSessionCombo = nullptr;
    DropDown* aiChatModelCombo = nullptr;
    VirtText* aiChatModelLabel = nullptr;
    DropDown* aiChatOptionCombo = nullptr; // effort / sandbox
    Checkbox* aiChatContext[4]{};
    Edit* aiChatRange = nullptr;
    Checkbox* aiChatCheckbox = nullptr; // skip permissions / always approve / skip sandbox
    VirtButton* aiChatStopBtn = nullptr;
    VirtIconButton* aiChatSettingsBtn = nullptr;
    Edit* aiChatInput = nullptr;
    WebviewWnd* aiChatWebView = nullptr;
    bool aiChatWebViewReady = false;
    VirtSplitter* aiChatSplitter = nullptr;
    // VBox(label, session combo, webview slot, input row, options row);
    // owns those controls and lays them out in hwndAiChatBox
    ILayout* aiChatLayout = nullptr;
    // the webview is created lazily; this spacer reserves its area in the layout
    Spacer* aiChatWebViewSlot = nullptr;
    // provider (AIChatBackend value) the panel content is configured for; -1 = none
    int aiChatProvider = -1;

    // width of the AI chat sidebar
    int aiChatDx = 0;

    // vertical splitter for resizing left side panel
    // the splitters are virtual controls living in the frame's own tree
    // (frameRoot), not child windows
    VirtSplitter* sidebarSplitter = nullptr;

    // horizontal splitter between the sidebar's top and bottom panels
    VirtSplitter* sidebarPanelsSplitter = nullptr;
    // horizontal splitter between the middle and bottom panels
    VirtSplitter* sidebarMiddleSplitter = nullptr;

    TabsCtrl* tabsCtrl = nullptr;
    bool tabsVisible = false;
    bool tabsInTitlebar = false;

    // per-monitor DPI of hwndFrame (from WM_DPICHANGED wParam). Used so UI
    // chrome can refresh at the destination scale even while GetDpiForWindow
    // still lags during a cross-monitor drag.
    int frameDpi = 0;
    // defer expensive chrome rebuild while the user is dragging/resizing;
    // finish on WM_EXITSIZEMOVE via a uitask
    bool deferDpiChromeRefresh = false;
    bool dpiChromeRefreshPending = false;
    bool dpiChromeRefreshPosted = false;
    // keeps the sequence of tab selection. This is needed for restoration
    // of the previous tab when the current one is closed. (Points into tabs.)
    Vec<WindowTab*>* tabSelectionHistory = nullptr;
    // groups of tabs in the tab strip (owned), in strip order
    Vec<StripGroup*> stripGroups;

    ButtonInfo captionBtn[CB_BTN_COUNT];
    // where a caption button was pressed (client coords): dragging the app icon
    // from there moves the window
    Point captionPressPt;
    bool isMenuOpen = false;
    Rect captionRect;
    HWND hwndCaptionOverlay = nullptr;
    bool captionOverlayShown = false;
    // docked toolbar's y before the revealed caption pushed it down; -1 if not
    int toolbarYBeforeCaption = -1;
    // SidebarAutoHide: the sidebar floats over the canvas in sidebarOverlayRc
    // (frame client coords), shown while the mouse or the focus is in it
    bool sidebarOverlayShown = false;
    bool sidebarOverlayByMouse = false;
    Rect sidebarOverlayRc;
    int sidebarOverlayTopDy = 0;
    int sidebarOverlayMiddleDy = 0;
    // a 1px edge between the floating sidebar and the document
    HWND hwndSidebarOverlayEdge = nullptr;

    Tooltip* infotip = nullptr;

    HMENU menu = nullptr;
    // Read Aloud submenu of `menu`; per-window so WM_INITMENUPOPUP can rebuild it
    HMENU menuReadAloud = nullptr;

    DoubleBuffer* buffer = nullptr;

    MouseAction mouseAction = MouseAction::None;
    bool dragRightClick = false; // if true, drag was initiated with right mouse click
    bool dragStartPending = false;
    bool textDragPending = false;  // true when mouse down on selected text, waiting for drag
    bool imageDragPending = false; // true when mouse down on image, waiting for drag
    // MouseMode zoom: the press started a marquee zoom rectangle; with Ctrl a
    // click zooms out and a drag is a rectangle selection
    bool marqueeZoomPending = false;
    bool marqueeZoomCtrl = false;
    IPageElement* imageDragElement = nullptr;
    int imageDragElementGen = 0; // engine's elementsGeneration when it was taken
    int imageDragPageNo = -1;    // page of imageDragElement for screen-rect / hotspot

    /* when dragging the document around, this is previous position of the
       cursor. A delta between previous and current is by how much we
       moved */
    Point dragPrevPos;
    // presentation just started: the next mouse move hides the cursor at once
    bool hideCursorOnNextMove = false;
    /* when dragging, mouse x/y position when dragging was started */
    Point dragStart;

    Size annotationBeingMovedSize;
    Point annotationBeingMovedOffset;
    HBITMAP bmpMovePattern = nullptr;
    HBRUSH brMovePattern = nullptr;
    Annotation* annotationBeingDragged = nullptr;

    // Vars for resizing annotations
    int resizeHandle = 0; // ResizeHandle enum casted to int
    bool annotationBeingResized = false;
    RectF annotationOriginalRect;
    PointF annotationOriginalLineStart;
    PointF annotationOriginalLineEnd;
    PointF annotationLinePreviewStart;
    PointF annotationLinePreviewEnd;
    Vec<PointF> annotationVertexPreview;
    int annotationResizeVertexIndex = -1;
    float annotationResizeAspectRatio = 0;
    UINT_PTR annotationResizeRerenderTimer = 0;
    // where arrow keys moved an annotation; re-rendered once the keys pause
    WindowTab* annotationNudgeTab = nullptr;
    int annotationNudgePageNo = 0;
    // free text is re-laid out on every write, which is too slow to do per
    // mouse move: only the outline follows the pointer and the annotation is
    // rewritten once, on mouse up
    bool annotationResizeOutlineOnly = false;
    RectF annotationResizePreviewRect;

    /* when moving the document by middle-click auto-scroll, this keeps track of
       the speed (in pixels per 20ms) at which we should scroll, which depends on
       the distance of the mouse from the point where the user middle clicked.
       xScrollAccum/yScrollAccum carry the fractional pixels between timer ticks
       so the movement is smooth (issue #2693). */
    float xScrollSpeed = 0;
    float yScrollSpeed = 0;
    float xScrollAccum = 0;
    float yScrollAccum = 0;

    // true while selecting and when CurrentTab()->selectionOnPage != nullptr
    bool showSelection = false;
    // true while a text selection started by double-clicking a word is being
    // dragged, so the selection extends a word at a time instead of a glyph
    bool selectingByWord = false;
    // a long press with a finger selected a word and put a drag handle under
    // each end of the selection; moving the mouse takes them away again and
    // leaves the selection alone (issue #538)
    bool touchSelHandles = false;
    // the handle a finger currently has hold of, if any
    TouchSelHandle touchSelDragging = TouchSelHandle::None;
    // whether the input sequence in progress came from a finger. Recorded at
    // button-down, where GetMessageExtraInfo() is reliable, because
    // WM_CONTEXTMENU (what a long press turns into) doesn't carry it
    bool lastInputWasTouch = false;
    // where and when the finger went down, to tell a long press from a tap
    Point touchDownPos;
    DWORD touchDownTime = 0;
    // the contact being timed, -1 when no finger is down; a second finger
    // means a gesture, not a press
    int touchPointerId = -1;
    // when a finger was last heard from, to tell a real mouse move from the
    // ones Windows synthesizes around a touch
    DWORD touchLastActivityTime = 0;
    // the hold already selected a word, so the rest of this contact adjusts it
    bool touchLongPressDone = false;
    // Windows raises its own context menu for a held finger after we've acted
    // on the hold; this swallows exactly that one
    bool touchSuppressContextMenu = false;
    // selection rectangle in screen coordinates (only needed while selecting)
    Rect selectionRect;
    // size of the current rectangular selection in document units
    SizeF selectionMeasure;
    // move/resize of an existing rectangular selection (Ctrl+drag region)
    SelectionDragEdge selectionDragEdge = SelectionDragEdge::None;
    // screen rect when the move/resize started (normalized)
    Rect selectionEditOrig;
    bool lockSelectionRatio = false;

    // virtual controls of the home page (header, view buttons, links, ...)
    struct VirtRoot* homeRoot = nullptr;
    // this window's home page layout, built by HomePageRelayout (owned).
    // homeRoot's entries paint from it, so it cannot be shared with another
    // window
    struct HomePageLayoutCache* homeLayout = nullptr;
    // the frame's virtual controls: the three splitters. The frame paints
    // them and hands them its mouse input
    VirtRoot* frameRoot = nullptr;

    // chrome VBox: caption / tabs / menu / toolbar + the content row. Owns
    // the slots; HwndSlot::SetBounds moves each HWND (batched via winPos)
    VBox* chromeLayout = nullptr;
    // content row: sidebar | splitter | (canvas / full-window favorites) |
    // splitter | AI chat
    HBox* frameLayout = nullptr;
    HwndSlot* sidebarTopSlot = nullptr;
    HwndSlot* sidebarMiddleSlot = nullptr;
    HwndSlot* sigBarSlot = nullptr;
    HwndSlot* sidebarBottomSlot = nullptr;
    // favoritesTabPanel; shown instead of the canvas when the Favorites tab is
    // selected
    HwndSlot* favoritesTabSlot = nullptr;
    HwndSlot* findSidebarSlot = nullptr;
    HwndSlot* canvasSlot = nullptr;
    HwndSlot* aiChatSlot = nullptr;
    HwndSlot* tabsSlot = nullptr;
    HwndSlot* tabColumnSlot = nullptr;
    VirtSplitter* tabColumnSplitter = nullptr;
    HwndSlot* menuSlot = nullptr;
    HwndSlot* toolbarTopSlot = nullptr;
    HwndSlot* toolbarBottomSlot = nullptr;
    HwndSlot* pageInfoBarSlot = nullptr;
    // tabs-in-titlebar caption: VirtCtrl buttons + HwndSlots for tabs/menu
    VBox* captionLayout = nullptr;
    HBox* captionRow1 = nullptr;
    HBox* captionRow2 = nullptr;
    VirtCaptionButton* capBtn[CB_BTN_COUNT]{};
    HwndSlot* capMenuSlot = nullptr;
    HwndSlot* capTabsRow1 = nullptr;
    HwndSlot* capTabsRow2 = nullptr;
    Spacer* capGap = nullptr;
    Spacer* capDrag1 = nullptr;
    Spacer* capRow2Lead = nullptr;
    Spacer* capRow2Trail = nullptr;

    // home page thumbnail scrolling
    int homePageScrollY = 0;
    // "Open in hex view" on the load error page; empty when not shown
    Rect loadErrorHexLinkRc;
    // keyboard-selected home page entry (index into the filtered list),
    // -1 when there's nothing to select. Enter opens it (issue #1136)
    int homePageSelIdx = 0;
    // grid column remembered when Up moves focus from the first thumbnail row
    // into the search box; Down restores it (clamped to the current column count)
    int homePageSearchReturnCol = 0;

    // home page search filter. The layout owns the edit and is what places it
    // inside the search box the home page draws
    Edit* homeSearch = nullptr;
    ILayout* homeSearchLayout = nullptr;
    // remembers the search query if the edit is destroyed (window teardown)
    Str homeSearchQuery;

    bool isToolbarVisible = false;
    bool pdfAnnotationsToolbarEnabled = false;
    // Add Comment turned Edit PDF on for the comment editor: off when it closes
    bool leaveEditPdfAfterContentsEdit = false;
    AnnotPlacement annotPlacement;
    // "Edit page content" mode (ContentEditCommon.cpp); made on first use
    ContentEditState* contentEdit = nullptr;
    // the laser pointer's fading strokes (LaserPointerCursor.h); made on first use
    LaserTrail* laserTrail = nullptr;
    // overlay toolbar mode: the toolbar floats over the page (doesn't reserve
    // space) and is only revealed when the mouse is near the top
    bool isToolbarOverlay = false;
    bool toolbarOverlayShown = false;
    // a hide of the overlay toolbar is scheduled (after kDelayToolbarHide)
    bool toolbarOverlayHidePending = false;
    // chrome-less always-on-top preview from Explorer Space (issue #2568)
    bool isQuickLook = false;
    WindowMode windowMode = WindowMode::Normal;
    SlideshowState slideshow;
    int windowStateBeforePresentation = 0;
    bool suppressFrameRedraw = false;
    // whether BeginFrameRedrawSuppression sent WM_SETREDRAW FALSE (it doesn't
    // for a hidden frame: WM_SETREDRAW TRUE would show the window)
    bool frameRedrawSuppressSent = false;

    long nonFullScreenWindowStyle = 0;
    Rect nonFullScreenFrameRect;

    Rect splitFullRc;
    Rect canvasRc; // size of the canvas (excluding any scroll bars)

    // deferred, coalesced UI update (see ScheduleUiUpdate): multiple
    // relayout/repaint requests before the uitask runs are handled in one
    // pass. `layout` is a snapshot of everything that affects frame layout;
    // RelayoutFrame skips when it's unchanged (force a relayout by resetting
    // it to {})
    struct UIState {
        struct Layout {
            Rect rc;
            WindowMode windowMode = WindowMode::Normal;
            bool tabsInTitlebar = false;
            bool tabsVisible = false;
            int tabColumnDx = 0;
            bool isToolbarVisible = false;
            bool isToolbarOverlay = false;
            bool sidebarTopVisible = false;
            bool sidebarMiddleVisible = false;
            bool sidebarBottomVisible = false;
            // full-window Favorites tab vs. sidebar panel: different geometry
            bool favoritesAsTab = false;
            bool splitVisible = false;
            bool sigBarVisible = false;
            // 0: no page info bar, else 1 + PageInfoBarMode
            int pageInfoBar = 0;
            bool showMenuBarRebar = false;
            bool aiChatVisible = false;
            int aiChatDx = 0;
            bool sidebarOnOppositeSide = false;
            bool sidebarAutoHide = false;
        };
        Layout layout; // last applied layout state
        // desired visibility of the sidebar / AI chat panels; applied
        // (HwndSetVisible) by RelayoutFrame
        bool sidebarTopVisible = false;
        bool sidebarMiddleVisible = false;
        bool sidebarBottomVisible = false;
        bool aiChatVisible = false;
        bool updatePending = false; // a FrameUpdateUi uitask is queued
        bool toolbarDirty = false;  // repaint the toolbar on the next update
        bool tabsDirty = false;     // repaint the tab bar on the next update
        bool sidebarDirty = false;  // repaint the sidebar panels on the next update
        bool panelsDrag = false;    // the pending update is a sidebar panels splitter drag
        // RelayoutFrame args for the pending update: updateToolbars is the OR
        // of all pending requests, sidebarDx is last-request-wins (-1 = keep
        // the current sidebar width)
        bool updateToolbars = false;
        int sidebarDx = -1;
    };
    UIState uiState;

    int currPageNo = 0; // cached value, needed to determine when to auto-update the ToC selection

    // User wants the page-info tip (I key / CmdTogglePageInfo). Survives tab
    // switches and visits to Home/About where the notification cannot show
    // (issue #4454); restored when a document tab is active again.
    bool pageInfoWanted = false;
    // CmdTogglePageBoxes: outline PDF Media/Crop/Bleed/Trim/Art boxes
    bool showPageBoxes = false;

    // overlay scrollbars (used when scrollbars mode is "smart" or "overlay")
    struct OverlayScrollbar* overlayScrollV = nullptr;
    struct OverlayScrollbar* overlayScrollH = nullptr;

    int wheelAccumDelta = 0;
    // travel since the last wheel scroll that moved; turns the page at an edge
    int wheelEdgeAccumDelta = 0;
    // last wheel delta that was a fraction of a notch (a precision touchpad)
    LARGE_INTEGER wheelFineDeltaTime{};
    LARGE_INTEGER wheelPageTurnTime{};
    UINT_PTR delayedRepaintTimer = 0;

    ThreadHandle printThread = nullptr;
    // set on the UI thread, read by the print thread
    AtomicBool printCanceled = 0;

    ThreadHandle findThread = nullptr;
    // set on the UI thread, read by the find thread
    AtomicBool findCancelled = 0;
    bool findMatchCase = false;
    bool findMatchWholeWord = false;
    bool findWildcards = false;
    // find-as-you-type is debounced: a WM_TIMER on hwndFrame fires the actual
    // search a short while after the last keystroke (see SearchAndDDE.cpp).
    // true while that timer is armed and hasn't fired yet.
    bool findDebouncePending = false;
    // the current find session already recorded its start view (see
    // MarkSearchStart in SearchAndDDE.cpp)
    bool searchStartMarked = false;

    // find bar "n / m" match counter (see SearchAndDDE.cpp). The positions of all
    // matches for findCountText are cached so prev/next is instant; a background
    // thread (re)builds the cache when the search term or match-case changes.
    ThreadHandle findCountThread = nullptr;
    AtomicInt findCountEpoch = 0;
    Str findCountText;
    Str findPageRangeText; // last applied Pages box text (issue #5694)
    Str findCountRangeText;
    bool findCountMatchCase = false;
    bool findCountMatchWholeWord = false;
    bool findCountWildcards = false;
    bool findCountValid = false;
    // the scan stopped at kMaxFindCount matches; the real total is higher
    // (shown as "n / m+")
    bool findCountCapped = false;
    void* findCountEngine = nullptr; // engine the cache was built for (compared, never deref'd)
    // (page<<32 | startOffset) of each match, in scan order (the scan starts
    // at the page current at the time and wraps around)
    Vec<u64> findCountPositions;
    // a newer count request that arrived while a scan was running; the running
    // worker picks it up when it finishes (coalesces rapid typing to one scan)
    Str findCountPendingText;
    bool findCountPendingMatchCase = false;
    bool findCountPendingMatchWholeWord = false;
    // per-match positions (and optional snippets for the floating results list);
    // also used by PaintAllFindMatches to highlight every find hit (see SearchAndDDE.cpp)
    Vec<FindMatch> findMatches;
    bool findCountHasSnippets = false;

    // state of in-page find in a browser-hosted (chm / markdown) webview (see
    // SearchAndDDE.cpp BrowserFind* functions); findMatches then holds (page,
    // in-page match index, snippet) built from the webview's all-pages sweep
    int browserFindGen = 0;         // generation; JS echoes it so stale async results are dropped
    int browserFindPageCurrent = 0; // 1-based current match on the current page (0: none)
    int browserFindCurrent = -1;    // index into findMatches of the current match (-1: none)
    int browserFindTotal = -1;      // total matches across all pages (-1: sweep not done)
    Str browserFindTerm;            // owned; the term the current md find ran with

    ILinkHandler* linkHandler = nullptr;
    // keyboard link following: type the letter hint shown on a visible link
    // to follow it (see LinkFollow.cpp)
    bool linkFollowActive = false;
    Vec<KeyboardLinkTarget> linkFollowTargets;
    char linkFollowInput[kMaxKeyboardLinkHintLength + 1]{};
    int linkFollowInputLen = 0;

    // keyboard text selection: a caret you move with the arrow keys to select
    // text without the mouse (see SelectTextKeyboard.cpp)
    bool textSelectModeActive = false;
    // in visual mode plain movement extends the selection (like Shift+arrows)
    bool textSelectModeVisual = false;
    bool textSelectCaretVisible = true; // toggled by the blink timer
    int textSelectPage = 0;             // caret position, 0 if not set yet
    int textSelectGlyph = 0;
    int textSelectAnchorPage = 0; // where the selection started
    int textSelectAnchorGlyph = 0;

    IPageElement* linkOnLastButtonDown = nullptr;
    int linkOnLastButtonDownGen = 0; // engine's elementsGeneration when it was taken
    Str urlOnLastButtonDown;
    Annotation* annotationUnderCursor = nullptr;
    // a gesture that writes to the PDF as it goes (a resize drag) has a journal
    // operation open, so Undo takes the whole gesture back in one step
    bool pdfEditOperationActive = false;
    RefHoverState* refHover = nullptr;
    // highlight rectangle for element under cursor during context menu (in page coordinates)
    RectF contextMenuHighlightRect;
    int contextMenuHighlightPageNo = 0;
    // the element is text markup's comment: the marker hugs its lines
    Annotation* contextMenuHighlightAnnot = nullptr;
    Point contextMenuPt;
    bool contextMenuPtValid = false;
    // where the click was on the page. Read aloud scrolls while the menu's
    // message loop runs, so a screen point no longer hits the clicked line
    int contextMenuPageNo = 0;
    PointF contextMenuPagePt{};
    int contextMenuReadPage = 0;
    int contextMenuReadGlyph = -1;
    HBRUSH brControlBgColor = nullptr;

    DocControllerCallback* cbHandler = nullptr;

    // Smooth mouse-wheel scrolling to scrollTargetY (SmoothScrollStep).
    // scrollAnimY is sub-pixel; only integer steps are applied to the view.
    int scrollTargetY = 0;
    double scrollAnimY = 0;
    double scrollAnimVelocity = 0; // pixels per second
    LARGE_INTEGER scrollAnimLastTime{};
    bool scrollAnimActive = false;
    // the document and DisplayModel::viewChanges scrollTargetY was computed for
    DisplayModel* scrollAnimDm = nullptr;
    int scrollAnimViewChanges = 0;

    // suppress Read Aloud user-scroll detection during programmatic follow scrolling
    mutable bool readAloudScrollFromCode = false;

    /* when doing a forward search, the result location is highlighted with
     * rectangular marks in the document. These variables indicate the position of the markers
     * and whether they should be shown. */
    struct {
        bool show = false; // are the markers visible?
        Vec<Rect> rects;   // location of the markers in user coordinates
        int page = 0;
        int hideStep = 0; // value used to gradually hide the markers
    } fwdSearchMark;

    // ring blinked around the match Find Next/Prev landed on (FlashFindMatch)
    struct {
        bool show = false; // ring visible in the current blink step
        Vec<Rect> rects;   // match in user coordinates
        int page = 0;
        int step = 0;
    } findFlash;

    StressTest* stressTest = nullptr;

    TouchState touchState;

    // debugging aid; created on first use, see MainWindow::ShowFrameRateDur()
    FrameRateWnd* frameRateWnd = nullptr;

    ReadAloudPlaybackBar* readAloudPlaybackBar = nullptr;
    ReadingAutoScrollBar* readingAutoScrollBar = nullptr;
    // the tab the bar scrolls, null while it is hidden
    WindowTab* readingAutoScrollTab = nullptr;

    ReadingBarDrag readingBarDrag = ReadingBarDrag::None;
    int readingBarDragOff = 0;
    bool readingBarHover = false;

    // small floating toolbar shown after a text selection in fixed-page
    // floating selection actions bar (controlled by the SelectionToolbar setting)
    SelectionToolbar* selectionToolbar = nullptr;
    // an action was picked for the current selection: stay hidden until it changes
    bool selectionToolbarDismissed = false;
    // a debounced show of the selection toolbar is waiting on its timer
    bool selectionToolbarShowPending = false;

    // compact property row under the selected annotation in Edit PDF mode
    AnnotEditToolbar* annotEditToolbar = nullptr;
    MeasurementToolbar* measurementToolbar = nullptr;
    // filter box on the Edit PDF toolbar and its dropdown list
    AnnotFilterToolbar* annotFilterToolbar = nullptr;
    // session-only: pop the annotation list into a floating window (not saved)
    Rect annotListFloatPos;
    bool annotListFloatPosUserSet = false;

    // annotation details shown next to a hovered annotation in Edit PDF mode
    AnnotationHoverOverlay* annotationHoverOverlay = nullptr;

    // read-only card with a clicked annotation's whole text
    AnnotTextPopup* annotTextPopup = nullptr;
    // hovering a commented highlight shows its card (AnnotTextPopup.h)
    CommentHover* commentHover = nullptr;

    // set at the beginning of CloseWindow() to prevent
    // processing commands while closing (e.g. reentrancy
    // via modal dialogs pumping messages)
    bool isBeingClosed = false;
    // the AutoSync tab group that follows this window's tabs; not owned
    TabGroup* syncedTabGroup = nullptr;
    // CloseAllTabs is already on the stack (nested DDE CmdCloseAllTabs)
    bool inCloseAllTabs = false;

    SumatraUIAutomationProvider* uiaProvider = nullptr;

    void UpdateCanvasSize();
    Size GetViewPortSize() const;
    void RedrawCanvas() const;
    void RedrawAll(bool update = false) const;
    void RedrawAllIncludingNonClient() const;

    // no-op unless gShowFrameRate is set
    void ShowFrameRateDur(double durMs);

    void ChangePresentationMode(WindowMode mode);
    bool InPresentation() const;
    bool IsFullScreen() const { return windowMode == WindowMode::FullScreen; }
    bool IsFullScreenOrPresentation() const { return windowMode != WindowMode::Normal; }
    // presentation with the page hidden behind a black / white screen
    bool InBlankPresentation() const {
        return windowMode == WindowMode::PresentationBlack || windowMode == WindowMode::PresentationWhite;
    }

    void Focus() const;

    void ToggleZoom() const;
    void MoveDocBy(int dx, int dy) const;

    void ShowToolTip(Str text, Rect& rc, bool multiline = false) const;
    void ShowToolTipAt(Str text, const Rect& rc, Point screenPos, bool multiline = false, int maxRightScreen = 0) const;
    void DeleteToolTip() const;

    bool CreateUIAProvider();

    void RegisterOnWindowMoved(Func1List<MainWindow*>* cb);
    void UnregisterOnWindowMoved(Func1List<MainWindow*>* cb);
    void NotifyWindowMoved();
};

bool HasOpenedDocuments(MainWindow*);
void UpdateControlsColors(MainWindow*);
void ScheduleRepaint(MainWindow*, int delay);
void CreateMovePatternLazy(MainWindow*);
void ClearMouseState(MainWindow*);
bool IsRightDragging(MainWindow*);
MainWindow* FindMainWindowByTab(WindowTab*);
#if OS_WIN
HWND MainWindowHwnd(MainWindow*);
MainWindow* FindMainWindowByHwnd(HWND);
#endif
bool IsMainWindowValid(MainWindow*);
bool IsMainWindowValidAndNotClosing(MainWindow*);
bool IsCurrentTab(MainWindow* win, WindowTab* tab);
bool IsWindowTabValid(WindowTab*);
void PostForWindow(MainWindow*, void (*fn)(MainWindow*), Kind kind);
void PostForWindow(MainWindow*, u64 lifetimeId, void (*fn)(MainWindow*), Kind kind);
void PostForTab(WindowTab*, void (*fn)(WindowTab*), Kind kind);
extern Vec<MainWindow*> gWindows;
extern bool gShowFrameRate;
void HighlightTab(MainWindow*, WindowTab*);
HWND GetHwndForNotification();

void RelayoutCaption(MainWindow* win);
void OpenSystemMenu(MainWindow* win);

void CleanRemoteDestNameInPlace(Str& destName);
