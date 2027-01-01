/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// define the following if you want shadows drawn around the pages
// #define DRAW_PAGE_SHADOWS

#include "SmartMargins.h"

constexpr int kInvalidPageNo = -1;

// edges of a page, for the smart trim of its top and bottom
constexpr int kPageEdgeTop = 1;
constexpr int kPageEdgeBottom = 2;
constexpr int kPageEdgesAll = kPageEdgeTop | kPageEdgeBottom;

struct Annotation;
struct PageRenderRequest;
enum class AnnotationType;

// a media box we haven't measured yet. Measuring a page of an image collection
// means reading the image's header off disk, which is slow on network drives,
// so continuous layout estimates the size of un-measured pages instead
// (see DisplayModel::PageMediaBoxForLayout)
inline bool IsMediaBoxKnown(const RectF& r) {
    return r.dx >= 0 && r.dy >= 0;
}

/* Describes many attributes of one page in one, convenient place */
struct PageInfo {
    /* data that is constant for a given page. page size in document units.
       {-1, -1} size means "not measured yet" (see IsMediaBoxKnown) */
    RectF mediaBox{0, 0, -1, -1};
    PageInfoState state = PageInfoState::Unknown;
    /* set by Relayout() when this page was laid out with the estimated media
       box because its own wasn't measured yet */
    bool usedEstimatedMediaBox = false;

    /* data that is calculated when needed. actual content size within a page (View target) */
    RectF contentBox;
    bool contentBoxCalculated = false;
    // Read Columns: x of the gutter between the page's two columns, in page units
    float columnGutterX = 0;
    bool columnGutterKnown = false;

    /* data that changes when zoom and rotation changes */
    /* position and size within total area after applying zoom and rotation.
       Represents display rectangle for a given page.
       Calculated in DisplayModel::Relayout() */
    Rect pos;

    /* data that changes due to scrolling. Calculated in DisplayModel::RecalcVisibleParts() */
    float visibleRatio; /* (0.0 = invisible, 1.0 = fully visible) */
    /* position of page relative to visible view port: pos.Offset(-viewPort.x, -viewPort.y) */
    Rect pageOnScreen;

    // when zoomVirtual in DisplayMode is kZoomFitPage, kZoomFitWidth
    // or kZoomFitContent, this is per-page zoom level
    float zoomReal;

    bool isShown = false;

    // set to true if rendering this page failed (e.g. corrupt image data)
    bool failedToRender = false;

    // chapter-aware equivalent of this page's flat pageNo; set in BuildPagesInfo()
    Location loc;
};

/* The current scroll state (needed for saving/restoring the scroll position) */
/* coordinates are in user space units (per page) */
struct ScrollState {
    ScrollState() = default;
    ~ScrollState() = default;
    ScrollState(int page, double x, double y);
    bool operator==(const ScrollState& other) const;

    double x = 0;
    double y = 0;
    int page = 0;
    // zoom to restore along with the position, 0 for "leave the zoom alone".
    // Only navigation history sets it (AddNavPoint(rememberZoom)), so restoring
    // a scroll state for any other reason doesn't touch the zoom.
    float zoom = 0;
    // chapter-aware equivalent of page; lets SetScrollState() find the right
    // page again after a chapter shifted the flat numbering
    Location loc;
};

struct TextSelection;
struct TextSearch;
struct TextSel;
struct Synchronizer;

// TODO: in hindsight, zoomVirtual is not a good name since it's either
// virtual zoom level OR physical zoom level. Would be good to find
// better naming scheme (call it zoomLevel?)

/* Information needed to drive the display of a given document on a screen.
   You can think of it as a model in the MVC pardigm.
   All the display changes should be done through changing this model via
   API and re-displaying things based on new display information */
enum class HeadingTocStart;

struct PdfComparison;

struct DisplayModel : DocController {
  private:
    DisplayModel(EngineBase* engine, DocControllerCallback* cb, bool preview = false);

  public:
    static DisplayModel* Create(EngineBase* engine, DocControllerCallback* cb);
    DisplayModel(DisplayModel const&) = delete;
    DisplayModel& operator=(DisplayModel const&) = delete;

    ~DisplayModel() override;
    void Retire();

    PdfComparison* comparison = nullptr;
    DisplayModel* splitCopy = nullptr; // owned second view, sharing this document's engine
    u64 splitPeer = 0;                 // alternatively, the lifetimeId of the other tab
    bool splitPreview = false;
    bool splitStacked = false;
    bool splitSecond = false; // active canvas is on the right or bottom
    int splitRatio = 500;     // first pane's share in thousandths
    bool CanSplit() const;
    void OpenSplit(bool stacked);
    void CloseSplit();
    void SwitchSplit();
    TempStr SplitStateTemp();
    void RestoreSplit(Str value);

    // meta data
    Str GetFilePath() const override;
    Str GetDefaultFileExt() const override;
    int PageCount() const override;
    TempStr GetPropertyTemp(DocProp prop) override;

    // page navigation (stateful)
    int CurrentPageNo() const override;
    void GoToPage(int pageNo, bool addNavPoint) override;
    bool CanNavigate(int dir) const override;
    void Navigate(int dir) override;

    // view settings
    void SetDisplayMode(DisplayMode mode, bool keepContinuous = false) override;
    DisplayMode GetDisplayMode() const override;
    void SetInPresentation(bool enable) override;
    void ApplyFullscreenDisplayMode(bool enable);
    void SetZoomVirtual(float zoom, Point* fixPt) override;
    float GetZoomVirtual(bool absolute = false) const override;
    float GetNextZoomStep(float towards) const override;
    void SetViewPortSize(Size size) override;

    // table of contents
    bool HasToc() override;
    TocTree* GetToc() override;
    void ScrollTo(int pageNo, RectF rect, float zoom) override;
    bool HandleLink(IPageDestination*, ILinkHandler*) override;
    IPageDestination* GetNamedDest(Str name) override;

    void GetDisplayState(FileState* fs) override;
    // asynchronously calls saveThumbnail (fails silently)

    bool HasPageLabels() const override;
    TempStr GetPageLabelTemp(int pageNo) const override;
    int GetPageByLabel(Str label) const override;
    int LogicalPageCount() const;

    bool ValidPageNo(int pageNo) const override;
    bool GoToNextPage() override;
    bool GoToPrevPage(bool toBottom = false) override;
    bool GoToFirstPage() override;
    bool GoToLastPage() override;

    // chapter-aware page addressing (forwards to the engine)
    int ChapterCount() override;
    int ChapterPageCount(int chapter) override;
    Location CurrentLocation() override;
    void GoToLocation(Location loc, bool addNavPoint) override;
    Location LocationFromPageNo(int pageNo) override;
    int PageNoFromLocation(Location loc) override;
    Location ResolveDest(IPageDestination* dest) override;
    TempStr MakeBookmarkTemp(Location loc) override;
    Location LookupBookmark(Str s) override;
    Location ClampLocation(Location loc) override;

    DisplayModel* AsFixed() override;

    EngineBase* GetEngine() const;
    Kind GetEngineType() const;

    // controller-specific data (easier to save here than on MainWindow)
    Kind engineType = nullptr;

    Synchronizer* pdfSync = nullptr;

    TextSelection* textSelection = nullptr;
    // access only from Search thread
    TextSearch* textSearch = nullptr;

    PageInfo* GetPageInfo(int pageNo) const;
    RectF PageMediaBox(int pageNo) const;
    RectF PageMediaBoxForLayout(int pageNo) const;
    // the same for a page shown with rotation rot (0: the upright page)
    RectF PageVerticalTrimBox(int pageNo, int rot) const;
    // the box PageMediaBoxForLayout starts from, before the top / bottom trims:
    // the zoom is computed from it so those never change how large text renders
    RectF PageZoomBox(int pageNo) const;
    void UpdateEstimatedMediaBox();
    bool EnsureMediaBoxesForVisiblePages();
    void EnsureMediaBoxForRender(int pageNo);
    void RelayoutKeepingView();
    void StartHeadingToc(HeadingTocStart start);

    int GetRotation() const;
    int PageRotation(int pageNo) const;
    bool AutoRotatesWidePages() const;
    float GetZoomReal(int pageNo) const;
    float GetRenderZoom(int pageNo) const;
    float ComputeZoomReal(int pageNo) const;
    float MaxZoomForDocument() const;
    void Relayout(float zoomVirtual, int rotation);
    bool ViewportReadyForRelayout() const;
    // bumped when the user changes display mode, zoom, rotation or trim: canvas
    // offsets computed before (e.g. a smooth scroll's target) no longer apply
    int viewChanges = 0;

    Rect GetViewPort() const;
    bool NeedHScroll() const;
    bool NeedVScroll() const;
    // The vertical scrollbar tracks page numbers instead of a pixel offset.
    bool UsesPageScrollbar() const;
    bool CanScrollRight() const;
    bool CanScrollLeft() const;
    bool CanScrollDown() const;
    bool CanScrollUp() const;
    bool IsAtDocumentEnd() const;
    Size GetCanvasSize() const;
    int UnusedCanvasDx() const;

    bool PageShown(int pageNo) const;
    bool PageVisible(int pageNo) const;
    bool PageVisibleNearby(int pageNo) const;
    int FirstVisiblePageNo() const;
    bool FirstBookPageVisible() const;
    bool LastBookPageVisible() const;

    void ScrollXTo(int xOff);
    void ScrollXBy(int dx);
    void ScrollYTo(int yOff);
    void ScrollYBy(int dy, bool changePage);
    void ScrollToPage(int pageNo);
    void ScrollToAdjacentPage(bool forward, ScrollPageTurn turn = ScrollPageTurn::Normal) override;
    // Session-local identity, never a pointer into reloadable settings.
    int floatingFavoriteId = 0;
    bool ScrollFollowsRotation() const;
    bool ContentScrollHorizontal() const;
    int ContentScrollSign() const;
    int ContentScrollPos() const;
    bool AtContentEdge(int forward) const;
    void ScrollContentBy(int forward, bool changePage);
    void ScrollContentToEdge(bool toEnd);

    int yOffset();

    void RotateBy(int rotation);

    Str GetTextInRegion(int pageNo, RectF region) const;
    bool IsOverText(Point pt);
    IPageElement* GetElementAtPos(Point pt, int* pageNoOut);
    // annotation marks are drawn this many pixels outside the bounds
    static constexpr int kAnnotMarkPadding = 4;
    Annotation* GetAnnotationAtPos(Point pt, Annotation*);
    Annotation* GetWidgetAtPos(Point pt);

    int GetPageNoByPoint(Point pt);
    Point CvtToScreen(int pageNo, PointF pt);
    Rect CvtToScreen(int pageNo, RectF r);
    PointF CvtFromScreen(Point pt, int pageNo = kInvalidPageNo);
    RectF CvtFromScreen(Rect r, int pageNo = kInvalidPageNo);

    bool ShowResultRectToScreen(Vec<TextSel>* res);
    bool ScrollScreenToRect(int pageNo, Rect rec);

    ScrollState GetScrollState();
    // how SetScrollState() treats a view panned past the page edges (free pan)
    enum class RestorePan {
        Exact,
        WithinPages
    };
    void SetScrollState(const ScrollState& state, RestorePan pan = RestorePan::Exact);

    void CopyNavHistory(DisplayModel& orig);

    void SetInitialViewSettings(DisplayMode displayMode, int newStartPage, Size viewPort, int screenDPI);
    void SetUiDpi(int dpi);
    void SetDisplayR2L(bool r2l);
    bool GetDisplayR2L() const;
    void SetUniformPageWidth(bool enable);
    bool GetUniformPageWidth() const;
    void SetTrimEmptyMargins(bool enable);
    bool GetTrimEmptyMargins() const;

    // background scan of every page's content box and body (SmartMargins.h);
    // pageTrims stays empty until its results land
    // headers: also look for running headers / footers. A no-op when a scan
    // that covers that is running or done; one without headers is replaced.
    // force: scan again even if the results at hand cover this (the content changed)
    void StartTrimScan(bool withHeaders, bool force = false);
    // forget the results, make a running scan's results be dropped
    void InvalidateTrimScan();
    // stop a running scan: its worker quits early and its results are dropped
    void CancelTrimScan();
    // the page content changed (annotations, edits): scan again if a trim needs it
    // dropResults: the page numbering changed too, so the old results are wrong
    void RestartTrimScanIfNeeded(bool dropResults);
    // nullptr until the scan's results are in
    const PageTrimInfo* PageTrim(int pageNo) const;

    // Trim Top and Bottom / Trim Headers and Footers: vertical trims from the
    // scan's results, and the manual trim (fractions of the page height)
    void SetTrimTopBottom(bool enable);
    bool GetTrimTopBottom() const;
    void SetTrimHeadersFooters(bool enable);
    bool GetTrimHeadersFooters() const;
    void SetManualTrim(float top, float bottom);
    float GetManualTrimTop() const;
    float GetManualTrimBottom() const;
    bool HasManualTrim() const;
    // a trim of the top / bottom is on that PageMediaBoxForLayout applies
    bool HasVerticalTrim() const;
    // Save Trimmed Pages has something to write; not while the scan the trim
    // comes from is still running (the pages would be saved whole)
    bool HasSaveableTrim() const;
    // give back (or trim again) edges of one page, e.g. from the gap chevron
    int PageMarginExpandedEdges(int pageNo) const;
    void SetPageMarginExpanded(int pageNo, int edges, bool expanded);
    // the edges shown shorter than the page's zoom box by more than 1 pt
    int PageMarginTrimmedEdges(int pageNo) const;
    // top / bottom trims for the manual trim dialog, as fractions of the page
    // height; false when the document has no running header / footer
    bool SuggestHeaderFooterTrim(float* top, float* bottom);
    struct MarginExpansion {
        int pageNo;
        int edges;
    };
    Vec<MarginExpansion> marginExpanded;
    bool trimTopBottom = false;
    bool trimHeadersFooters = false;
    float manualTrimTop = 0.0f;
    float manualTrimBottom = 0.0f;
    Vec<PageTrimInfo> pageTrims;
    // process-wide unique id of the scan whose results are wanted (0: none), so a
    // model recycled at the same address never accepts an old scan's results
    int trimScanGen = 0;
    struct TrimScanRun* trimScanRun = nullptr; // the running scan, UI thread only
    bool trimScanRunning = false;
    bool trimScanNoCache = false;   // the content differs from the file on disk
    bool trimScanFromCache = false; // last finished scan was loaded from the disk cache
    // what the running / finished scan covers
    bool trimScanHeaders = false;
    // the scan has looked for the document-wide bands (hfTopPt / hfBottomPt valid)
    bool trimScanHasBands = false;
    float hfTopPt = 0.0f;
    float hfBottomPt = 0.0f;
    void SetUserCrop(RectF box);
    RectF GetUserCrop() const;
    RectF GetPageCrop(int pageNo) const;
    bool HasUserCrop() const;
    bool GetCropPreview() const;
    void SetCropPreview(bool enable);
    bool SetBatchCrop(const Vec<int>& pages, RectF box);
    void SetPageCrop(int pageNo, RectF box);
    void SetAutoScrollSpeed(float speed);
    void SetReadColumns(bool enable);
    bool GetReadColumns() const;
    void FitColumnToWindow();
    void ToggleColumnsWholePage();
    bool ReadsColumnsNow() const;
    bool ShowsColumnsWholePage() const;
    float ColumnGutterX(int pageNo);
    float GetAutoScrollSpeed() const;
    void TrimPagesToRect(int pageNo, RectF rect);
    void SetFreePan(bool enable);
    bool GetFreePan() const;
    void SetFacingStepOne(bool enable);
    bool GetFacingStepOne() const;
    // multi-column layout: fixed count (0 follows the display mode: 1 single,
    // 2 facing / book) and the automatic mode that fits as many columns at the
    // current zoom as the viewport holds
    void SetPageLayout(DisplayMode newDisplayMode, int columns, bool automatic);
    DisplayMode ResolveDisplayMode(DisplayMode mode, bool keepContinuous) const;
    void SetColumns(int columns);
    int GetColumns() const;
    void SetAutomaticColumns(bool enable);
    bool GetAutomaticColumns() const;
    bool UsesAutomaticColumns() const;
    int GetLayoutColumns() const;
    float ZoomForAutomaticColumns() const;
    void SetMirror(bool enable);
    bool GetMirror() const;
    void SetPageAdjust(int brightness, int contrast);
    Size PanSlack() const;
    bool EnsureTrimEmptyMarginsForVisiblePages();
    void RelayoutForTrim();
    RectF PageTrimmedBox(int pageNo, RectF zoomBox, int rot) const;
    RectF ApplyManualTrim(RectF box, RectF media, bool flipped) const;
    void TrimModeChanged();
    bool GoToPageHorizontal(bool toRight);

    bool ShouldCacheRendering(int pageNo) const;
    void RepaintDisplay();
    void SyncWithEngineLayout();
    void ReloadPages(const ScrollState& ss);
    // valid only during the PagesRenumbered callback
    int RemapPageNo(int oldPageNo);
    int FindPageNoByLoc(Location loc) const;
    bool PageVisibleNearbyLocked(int pageNo) const;

    bool InPresentation() const;

    void BuildPagesInfo();
    float ZoomRealFromVirtualForPage(float zoomVirtual, int pageNo) const;
    int LayoutColumnsForFit() const;
    void AutomaticPageWidths(Vec<int>& widths, bool stacked) const;
    bool HasAutomaticRows() const;
    int AutomaticAnchorPage() const;
    bool FollowAutomaticAnchor(int anchorPageNo, ScrollState& ss);
    SizeF PageSizeAfterRotation(int pageNo, bool fitToContent = false, float contentPad = 0) const;
    bool ShouldTreatLandscapeAsSpread() const;
    void BuildPageRows();
    bool HasPageRows() const;
    bool StepsOnePage() const;
    int FirstPageInRow(int pageNo) const;
    int LastPageInRow(int pageNo) const;
    int RowStartForPage(int pageNo) const;
    int LastRowStart() const;
    void ChangeStartPage(int startPage);
    Point GetContentStart(int pageNo) const;
    void RecalcVisibleParts() const;
    void RenderVisibleParts();
    void AddNavPoint(bool rememberZoom = false);
    RectF GetContentBox(int pageNo, float pad = 0) const;
    void CalcZoomReal(float zoomVirtual);
    // Defer: the caller calls PageNoChanged() once the view is where it should be
    enum class PageNotify {
        Now,
        Defer
    };
    void GoToPage(int pageNo, int scrollY, bool addNavPt = false, int scrollX = -1, bool toBottom = false,
                  PageNotify notify = PageNotify::Now);
    bool GoToNextPage(bool keepViewOffset);
    int GetPageNextToPoint(Point pt) const;

    EngineBase* engine = nullptr;

    /* an array of PageInfo, len of array is pageCount */
    PageInfo* pagesInfo = nullptr;
    // snapshot of engine->PageCount() taken by BuildPagesInfo(); PageCount()
    // returns this instead of asking the engine live, so pagesInfo indexing
    // stays consistent even after the engine's chapter layout has moved on
    int pageCount = 0;
    // guards pagesInfo/pageCount against the render thread reading them while
    // SyncWithEngineLayout() swaps in a freshly rebuilt array. UI-thread code
    // reads pagesInfo/pageCount lock-free, same as before
    mutable Mutex pagesInfoLock;
    // engine->LayoutGeneration() as of the last BuildPagesInfo()
    int layoutGeneration = 0;
    bool syncingWithEngineLayout = false;
    // pagesInfo[i].loc captured just before a resync rebuilds pagesInfo,
    // indexed by the pre-resync pageNo - 1; backs RemapPageNo()
    Vec<Location> remapOldLocs;

    /* Lazy media boxes: don't measure every page up-front, lay out un-measured
       pages with estimatedMediaBox and fix them up as they scroll into view.
       See DisplayModel::PageMediaBoxForLayout / EnsureMediaBoxesForVisiblePages */
    bool useLazyMediaBoxes = false;
    RectF estimatedMediaBox;
    // guards against re-entering EnsureMediaBoxesForVisiblePages() from the
    // relayout it triggers
    bool inMediaBoxUpdate = false;

    DisplayMode displayMode{DisplayMode::Automatic};
    /* In non-continuous mode is the first page from a file that we're
       displaying.
       No meaning in continuous mode. */
    int startPage = 1;

    /* size of virtual canvas containing all rendered pages. */
    Size canvasSize;
    /* size and position of the viewport on the canvas (resp size of the visible
       part of the canvase available for content (totalViewPortSize minus scroll bars)
       (canvasSize is always at least as big as viewPort.Size()) */
    Rect viewPort;
    /* total size of view port (draw area), including scroll bars */
    Size totalViewPortSize;

    // WindowMargin / PageSpacing settings scaled to uiDpi (see SetUiDpi)
    WindowMargin windowMargin;
    Size pageSpacing;
    int uiDpi = 96;

    /* real zoom value calculated from zoomVirtual. Same as
       zoomVirtual * 0.01 * dpiFactor
       except for kZoomFitPage, kZoomFitWidth and kZoomFitContent */
    float zoomReal{kInvalidZoom};
    float zoomVirtual{kInvalidZoom};
    // set while SetZoomVirtual() applies an explicit Fit Content request, to skip
    // the zoom-in damping in CalcZoomReal() (see the comment there)
    bool exactFitContent = false;
    int rotation = 0;
    /* dpi correction factor by which _zoomVirtual has to be multiplied in
       order to get _zoomReal */
    float dpiFactor{1.0f};
    // tile bitmaps are GetZoomReal() times this; layout stays on GetZoomReal()
    float renderScale = 1;
    float presZoomVirtual{kInvalidZoom};
    DisplayMode presDisplayMode{DisplayMode::Automatic};
    DisplayMode fsSavedDisplayMode{DisplayMode::Automatic};
    bool fsDisplayModeSaved = false;
    // the columns that go with presDisplayMode / fsSavedDisplayMode
    int presReadingPage = 0;
    int fsReadingPage = 0;
    int presPageColumns = 0;
    int fsSavedPageColumns = 0;
    bool presAutomaticColumns = false;
    bool fsSavedAutomaticColumns = false;

    Vec<ScrollState> navHistory;
    /* index of the "current" history entry (to be updated on navigation),
       resp. number of Back history entries */
    int navHistoryIdx = 0;

    /* whether to display pages Left-to-Right or Right-to-Left.
       this value is extracted from the PDF document */
    bool displayR2L = false;
    bool uniformPageWidth = false;
    bool trimEmptyMargins = false;
    bool inTrimMarginsUpdate = false;
    // part of every page shown, as fractions of its media box; empty: whole page
    RectF userCrop;
    Vec<RectF> batchCrops;
    bool cropPreview = true;
    // Automatically Scroll px/s for this document; 0: the global setting
    float autoScrollSpeed = 0;
    // Read Columns: scrolling goes down a page's left column, then its right one
    bool readColumns = false;
    bool inColumnScroll = false;
    // ToggleColumnsWholePage(): the whole page is shown for a moment
    bool columnsWholePage = false;
    float columnsZoom = 0;
    ScrollState columnsScroll;
    RectF ColumnRect(int pageNo, int col);
    bool CurrentColumn(int* pageNo, int* col);
    bool ColumnScroll(int dy, bool changePage);
    void ShowColumn(int pageNo, int col, bool top);
    // -100..100, applied to rendered pages (see AdjustPagePixmap)
    int brightness = 0;
    int contrast = 0;
    bool freePan = false;
    // facing / book view moves one page at a time (#6487)
    bool facingStepOne = false;
    // View / Page Display multi-column layout. pageColumns is the explicit
    // count (0 follows the display mode); automaticColumns picks it from the
    // viewport width and current zoom on every layout
    int pageColumns = 0;
    bool automaticColumns = false;
    // maximum number of pages in any row of the last automatic layout
    int automaticLayoutColumns = 1;
    // the page to keep on screen when a non-continuous automatic row changes, if
    // it isn't the row's first page. See AutomaticAnchorPage()
    int automaticAnchorPage = 0;
    // CmdToggleMirror: pages shown mirrored left to right
    bool mirror = false;
    // set by GoToNextPage() when stepping one page: GoToPage() starts the row
    // at the page even though it's already shown
    bool landOnPage = false;
    // set while SetScrollState() restores a view exactly: GoToPage() may then
    // land in free pan's slack past the page edges
    bool restoringExactPan = false;

    /* landscape image pages that occupy a full facing/book row
       (ComicBookUI / ImageUI LandscapeAsSpread; issues #1324, #872) */
    Vec<u8> spreadFlags;
    Vec<int> rowFirst;
    Vec<int> rowLast;
    bool automaticRowsCached = false;
    // Paged PDF layout at a fixed percentage. A zero scale disables reuse.
    struct AutomaticRowKey {
        float scale = 0;
        int rotation = 0;
        int available = 0;
        int spacing = 0;
        bool book = false;
        bool step = false;
        bool operator==(const AutomaticRowKey&) const = default;
    };
    AutomaticRowKey automaticRowKey;

    /* when we're in presentation mode, _pres* contains the pre-presentation values */
    bool inPresentation = false;

    /* allow resizing a window without triggering a new rendering (needed for window destruction) */
    bool pauseRendering = false;
    // A background tab retains its last layout, including page visibility.
    AtomicBool backgroundTab = 0;

    bool pendingRelayout = false;
    bool inSetViewPortSize = false;
    bool hasPendingScroll = false;
    ScrollState pendingScroll;

    // the view SetScrollState() last restored and where that put the viewport.
    // A relayout that finds the viewport still there restores it again from
    // these page units instead of from the pixel they truncated to (#6220)
    bool hasExactScroll = false;
    ScrollState exactScroll;
    RestorePan exactScrollPan = RestorePan::Exact;
    int exactScrollPageNo = 0;
    Point exactScrollOffset;
    void RememberExactScroll(const ScrollState& state, RestorePan pan, int pageNo);
    bool AtExactScroll() const;

    void RenderFinished(PageRenderRequest* req);
    void RenderFinishedAsync(PageRenderRequest* req);
};

extern bool gPredictiveRender;

extern void (*gShowChapterLayoutNotifFn)(DisplayModel* dm, Str msg, bool finished);
extern void (*gShowLazyLayoutNotifFn)(DisplayModel* dm, Str msg);

// print / dump / full-document search / PDF export / stress test: lay out
// every chapter and resync pagesInfo. No-op for a single-chapter document
void EnsureFullLayout(DisplayModel* dm);
