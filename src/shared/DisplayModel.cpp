/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

/* How to think of display logic: physical screen of size
   viewPort.Size() is a window into (possibly much larger)
   total area (canvas) of size canvasSize.

   In DM_SINGLE_PAGE mode total area is the size of currently displayed page
   given current zoom level and rotation.
   In DM_CONTINUOUS mode canvas area consist of all pages rendered sequentially
   with a given zoom level and rotation. canvasSize.dy is the sum of heights
   of all pages plus spaces between them and canvasSize.dx is the size of
   the widest page.

   A possible configuration could look like this:

 -----------------------------------
 |                                 |
 |          -------------          |
 |          | window    |          |
 |          | i.e.      |          |
 |          | view port |          |
 |          -------------          |
 |                                 |
 |                                 |
 |    canvas                       |
 |                                 |
 |                                 |
 |                                 |
 |                                 |
 -----------------------------------

  We calculate the canvas size and position of each page we display on the
  canvas.

  Changing zoom level or rotation requires recalculation of canvas size and
  position of pages in it.

  We keep the offset of view port relative to canvas. The offset changes
  due to scrolling (with keys or using scrollbars).

  To draw we calculate which part of each page overlaps draw area, we render
  those pages to a bitmap and display those bitmaps.
*/

#include "base/Base.h"
#include "base/GuessFileType.h"
#include "base/Timer.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocumentLayout.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "AppSettings.h"
#include "SumatraPDF.h"
#include "PdfSync.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "RenderCache.h"
#include "SumatraConfig.h"
#include "PagePosition.h"
#include "DisplayModel.h"
#include "ComparePdf.h"
#include "Translations.h"

// if true, we pre-render the pages right before and after the visible pages
bool gPredictiveRender = true;

ScrollState::ScrollState(int page, double x, double y) {
    this->page = page;
    this->x = x;
    this->y = y;
}

bool ScrollState::operator==(const ScrollState& other) const {
    if (page != other.page || x != other.x || y != other.y) {
        return false;
    }
    if (loc.IsValid() && other.loc.IsValid()) {
        return loc == other.loc;
    }
    return true;
}

Str DisplayModel::GetFilePath() const {
    return engine->FilePath();
}

Str DisplayModel::GetDefaultFileExt() const {
    return engine->defaultExt;
}

// snapshot taken by BuildPagesInfo(); before the view is built (e.g. the load
// log) fall back to the engine's live count
int DisplayModel::PageCount() const {
    if (!pagesInfo && engine) {
        return engine->PageCount();
    }
    return pageCount;
}

TempStr DisplayModel::GetPropertyTemp(DocProp prop) {
    return engine->GetPropertyTemp(prop);
}

void DisplayModel::GoToPage(int pageNo, bool addNavPoint) {
    floatingFavoriteId = 0;
    GoToPage(pageNo, 0, addNavPoint);
}

DisplayMode DisplayModel::GetDisplayMode() const {
    return displayMode;
}

bool DisplayModel::HasToc() {
    if (!engine) {
        return false;
    }
    return engine->HasToc();
}

TocTree* DisplayModel::GetToc() {
    if (!engine) {
        return nullptr;
    }
    return engine->GetToc();
}

// engine-owned; do not delete
IPageDestination* DisplayModel::GetNamedDest(Str name) {
    return engine->GetNamedDest(name);
}

// page labels (optional)
bool DisplayModel::HasPageLabels() const {
    return engine->hasPageLabels;
}

TempStr DisplayModel::GetPageLabelTemp(int pageNo) const {
    return engine->GetPageLabelTemp(pageNo);
}

int DisplayModel::GetPageByLabel(Str label) const {
    return engine->GetPageByLabel(label);
}

int DisplayModel::LogicalPageCount() const {
    if (!engine) {
        return 0;
    }
    return engine->LogicalPageCount();
}

// common shortcuts
bool DisplayModel::ValidPageNo(int pageNo) const {
    if (!engine) {
        return false;
    }
    return 1 <= pageNo && pageNo <= pageCount;
}

// for quick type determination and type-safe casting
DisplayModel* DisplayModel::AsFixed() {
    return this;
}

// the following is specific to DisplayModel
EngineBase* DisplayModel::GetEngine() const {
    return engine;
}

Kind DisplayModel::GetEngineType() const {
    if (!engine) {
        return nullptr;
    }
    return engine->kind;
}

static SizeF SizeAfterDisplayRotation(SizeF size, int rotation);

/* current rotation selected by user */
int DisplayModel::GetRotation() const {
    return rotation;
}

// ComicBookUI AutoRotateWidePages (issue #6305) applies to comics in a
// single-page layout
bool DisplayModel::AutoRotatesWidePages() const {
    if (!engine || engine->kind != kindEngineComicBooks || !gSettings) {
        return false;
    }
    return gSettings->comicBookUI.autoRotateWidePages && IsSingle(GetDisplayMode());
}

// The rotation a page is shown with. A page wider than it is tall (a
// double-page spread) turns so its long side follows the window's: with the
// document rotated 90 the spread shows upright, on a portrait window an
// unrotated spread turns 90, its first page on top (issue #6305)
int DisplayModel::PageRotation(int pageNo) const {
    if (!AutoRotatesWidePages()) {
        return rotation;
    }
    RectF box = PageZoomBox(pageNo);
    if (box.dx <= box.dy) {
        return rotation;
    }
    SizeF shown = SizeAfterDisplayRotation(box.Size(), rotation);
    bool pageWide = shown.dx > shown.dy;
    bool viewWide = viewPort.dx > viewPort.dy;
    if (pageWide == viewWide) {
        return rotation;
    }
    if (rotation == 90 || rotation == 270) {
        return 0;
    }
    return NormalizeRotation(rotation + (displayR2L ? -90 : 90));
}

Rect DisplayModel::GetViewPort() const {
    return viewPort;
}

bool DisplayModel::NeedHScroll() const {
    return viewPort.dx < canvasSize.dx;
}

bool DisplayModel::NeedVScroll() const {
    return viewPort.dy < canvasSize.dy;
}

bool DisplayModel::UsesPageScrollbar() const {
    return gSettings->scrollbarInSinglePage && displayMode == DisplayMode::SinglePage;
}

bool DisplayModel::CanScrollRight() const {
    return viewPort.x + viewPort.dx < canvasSize.dx;
}

bool DisplayModel::CanScrollLeft() const {
    return viewPort.x > 0;
}

bool DisplayModel::CanScrollDown() const {
    if (viewPort.dy >= canvasSize.dy) {
        return false;
    }
    return viewPort.y + viewPort.dy < canvasSize.dy;
}

bool DisplayModel::CanScrollUp() const {
    return viewPort.y > 0;
}

Size DisplayModel::GetCanvasSize() const {
    return canvasSize;
}

// Horizontal slack besides the page and windowMargin. Fit Width uses the
// full width, so 0.
int DisplayModel::UnusedCanvasDx() const {
    if (zoomVirtual == kZoomFitWidth) {
        return 0;
    }

    int minX = 0;
    int maxX = 0;
    bool any = false;
    for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
        if (!PageShown(pageNo)) {
            continue;
        }
        const Rect& r = GetPageInfo(pageNo)->pos;
        if (r.dx <= 0) {
            continue;
        }
        if (!any) {
            minX = r.x;
            maxX = r.x + r.dx;
            any = true;
            continue;
        }
        minX = std::min(minX, r.x);
        maxX = std::max(maxX, r.x + r.dx);
    }
    if (!any) {
        return 0;
    }

    int needed = windowMargin.left + (maxX - minX) + windowMargin.right;
    return std::max(0, viewPort.dx - needed);
}

// in facing / book view, next / previous page moves by one page: 1-2, 2-3, 3-4
// (#6487). Turning it off goes back to the row the start page belongs to
void DisplayModel::SetFacingStepOne(bool enable) {
    if (facingStepOne == enable) {
        return;
    }
    facingStepOne = enable;
    DisplayMode mode = GetDisplayMode();
    if (!pagesInfo || zoomReal < 0.01f || IsSingle(mode) || IsContinuous(mode)) {
        return;
    }
    if (UsesAutomaticColumns()) {
        BuildPageRows();
    }
    GoToPage(startPage, 0);
}

bool DisplayModel::GetFacingStepOne() const {
    return facingStepOne;
}

int DisplayModel::GetColumns() const {
    return pageColumns;
}

int DisplayModel::LayoutColumnsForFit() const {
    if (UsesAutomaticColumns()) {
        // fit the page as if it were in one column, then count how many fit
        return 1;
    }
    return GetLayoutColumns();
}

int DisplayModel::GetLayoutColumns() const {
    DisplayMode mode = GetDisplayMode();
    if (IsSingle(mode)) {
        return 1;
    }
    if (UsesAutomaticColumns()) {
        return limitValue(automaticLayoutColumns, 1, kMaxPageColumns);
    }
    if (pageColumns > 1) {
        return limitValue(pageColumns, 2, kMaxPageColumns);
    }
    return 2;
}

void DisplayModel::SetColumns(int columns) {
    SetPageLayout(displayMode, columns, automaticColumns);
}

void DisplayModel::SetAutomaticColumns(bool enable) {
    SetPageLayout(displayMode, pageColumns, enable);
}

bool DisplayModel::GetAutomaticColumns() const {
    return automaticColumns;
}

bool DisplayModel::UsesAutomaticColumns() const {
    DisplayMode mode = GetDisplayMode();
    return automaticColumns && !IsSingle(mode) && !IsBookView(mode);
}

bool DisplayModel::HasAutomaticRows() const {
    return UsesAutomaticColumns() && !IsContinuous(GetDisplayMode());
}

// CmdToggleMirror (#6221): pages are drawn flipped left to right. Page
// coordinates on screen flip with them (CvtToScreen / CvtFromScreen), so
// selection, links and annotations stay where they're seen
void DisplayModel::SetMirror(bool enable) {
    mirror = enable;
}

bool DisplayModel::GetMirror() const {
    return mirror;
}

void DisplayModel::SetDisplayR2L(bool r2l) {
    displayR2L = r2l;
}

bool DisplayModel::GetDisplayR2L() const {
    return displayR2L;
}

void DisplayModel::SetUniformPageWidth(bool enable) {
    uniformPageWidth = enable;
}

bool DisplayModel::GetUniformPageWidth() const {
    return uniformPageWidth;
}

void DisplayModel::SetTrimEmptyMargins(bool enable) {
    if (trimEmptyMargins == enable) {
        return;
    }
    trimEmptyMargins = enable;
    if (enable) {
        // exclusive with the vertical trims
        trimTopBottom = false;
        trimHeadersFooters = false;
    }
    RelayoutForTrim();
}

// Trim Top and Bottom turns Trim Empty Margins off, Trim Headers and Footers
// needs Trim Top and Bottom
void DisplayModel::SetTrimTopBottom(bool enable) {
    if (trimTopBottom == enable) {
        return;
    }
    trimTopBottom = enable;
    if (enable) {
        trimEmptyMargins = false;
    } else {
        trimHeadersFooters = false;
    }
    TrimModeChanged();
}

bool DisplayModel::GetTrimTopBottom() const {
    return trimTopBottom;
}

void DisplayModel::SetTrimHeadersFooters(bool enable) {
    if (trimHeadersFooters == enable && (!enable || trimTopBottom)) {
        return;
    }
    trimHeadersFooters = enable;
    if (enable) {
        trimTopBottom = true;
        trimEmptyMargins = false;
    }
    TrimModeChanged();
}

bool DisplayModel::GetTrimHeadersFooters() const {
    return trimHeadersFooters;
}

// manual trim: fractions of the page height
void DisplayModel::SetManualTrim(float top, float bottom) {
    top = std::clamp(top, 0.0f, 0.45f);
    bottom = std::clamp(bottom, 0.0f, 0.45f);
    if (top == manualTrimTop && bottom == manualTrimBottom) {
        return;
    }
    manualTrimTop = top;
    manualTrimBottom = bottom;
    if (HasManualTrim()) {
        // exclusive with Trim Empty Margins, like the other vertical trims
        trimEmptyMargins = false;
    }
    TrimModeChanged();
}

float DisplayModel::GetManualTrimTop() const {
    return manualTrimTop;
}

float DisplayModel::GetManualTrimBottom() const {
    return manualTrimBottom;
}

bool DisplayModel::HasManualTrim() const {
    return manualTrimTop > 0.0f || manualTrimBottom > 0.0f;
}

bool DisplayModel::HasVerticalTrim() const {
    return !trimEmptyMargins && (trimTopBottom || HasManualTrim());
}

bool DisplayModel::HasSaveableTrim() const {
    return HasUserCrop() || trimEmptyMargins || (HasVerticalTrim() && !trimScanRunning);
}

// a layout-changing trim setting changed: start the scan if it's needed, drop
// tiles rendered for the old page slots, lay out again
void DisplayModel::TrimModeChanged() {
    if (trimTopBottom) {
        StartTrimScan(trimHeadersFooters);
    }
    if (gRenderCache) {
        gRenderCache->FreeForDisplayModel(this);
    }
    RelayoutForTrim();
}

// Lays the pages out again after the part of them that is shown changed.
void DisplayModel::RelayoutForTrim() {
    viewChanges++;
    // restoring a document's remembered state sets this before the first
    // layout, when there is nothing to lay out and no zoom yet; the initial
    // layout picks the flag up on its own
    if (!pagesInfo) {
        return;
    }
    if (cb) {
        cb->CleanUp(this);
    }
    Relayout(zoomVirtual, rotation);
    RecalcVisibleParts();
    if (trimEmptyMargins) {
        EnsureTrimEmptyMarginsForVisiblePages();
    }
    RenderVisibleParts();
    if (cb) {
        cb->UpdateScrollbars(this, canvasSize);
    }
    RepaintDisplay();
}

bool DisplayModel::GetTrimEmptyMargins() const {
    return trimEmptyMargins;
}

// box is in fractions of a page, e.g. {0.1, 0.05, 0.8, 0.9} drops 10% on the
// left and right and 5% at the top and bottom of every page
void DisplayModel::SetUserCrop(RectF box) {
    box = box.Intersect(RectF(0, 0, 1, 1));
    if (box.dx <= 0 || box.dy <= 0) {
        box = {};
    }
    if (box == userCrop && len(batchCrops) == 0 && cropPreview) {
        return;
    }
    VecReset(batchCrops);
    userCrop = box;
    cropPreview = true;
    RelayoutForTrim();
}

RectF DisplayModel::GetUserCrop() const {
    return userCrop;
}

RectF DisplayModel::GetPageCrop(int pageNo) const {
    if (len(batchCrops) == 0) {
        return userCrop;
    }
    return pageNo > 0 && pageNo <= len(batchCrops) ? batchCrops[pageNo - 1] : RectF{};
}

bool DisplayModel::HasUserCrop() const {
    return !userCrop.IsEmpty() || len(batchCrops) > 0;
}

bool DisplayModel::GetCropPreview() const {
    return cropPreview;
}

void DisplayModel::SetCropPreview(bool enable) {
    if (cropPreview != enable) {
        cropPreview = enable;
        RelayoutForTrim();
    }
}

bool DisplayModel::SetBatchCrop(const Vec<int>& pages, RectF box) {
    Vec<RectF> crops;
    if (!VecResize(crops, PageCount())) {
        return false;
    }
    for (int page : pages) {
        RectF media = PageMediaBox(page);
        if (media.IsEmpty() || box.x + box.dx > media.dx || box.y + box.dy > media.dy) {
            return false;
        }
        crops[page - 1] = {box.x / media.dx, box.y / media.dy, box.dx / media.dx, box.dy / media.dy};
    }
    VecReset(batchCrops);
    VecTransferAppend(batchCrops, crops);
    userCrop = {};
    cropPreview = true;
    RelayoutForTrim();
    return true;
}

void DisplayModel::SetPageCrop(int pageNo, RectF box) {
    if (!ValidPageNo(pageNo)) {
        return;
    }
    if (len(batchCrops) == 0) {
        if (!VecResize(batchCrops, PageCount())) {
            return;
        }
        for (auto& crop : batchCrops) {
            crop = userCrop;
        }
        userCrop = {};
    }
    batchCrops[pageNo - 1] = box;
    cropPreview = true;
    RelayoutForTrim();
}

void DisplayModel::SetAutoScrollSpeed(float speed) {
    autoScrollSpeed = speed;
}

float DisplayModel::GetAutoScrollSpeed() const {
    return autoScrollSpeed;
}

//--- Read Columns: a two-column page is read down its left column, then its right
//
//   +---------+---------+      scrolling down the left column, at its end
//   |  1 ->   |  2 ->   |      the view jumps to the top of the right one,
//   |  v      |  v      |      and from the end of that to the next page's
//   +---------+---------+      left column. Up does the reverse.
//
// The zoom fits one column to the window, so the other is out of view.

// space kept between a column's edge and the window's, in pixels
constexpr int kColumnMarginPx = 8;

void DisplayModel::SetReadColumns(bool enable) {
    readColumns = enable;
    columnsWholePage = false;
}

bool DisplayModel::GetReadColumns() const {
    return readColumns;
}

// bins the content's width is split into to find the gutter
constexpr int kGutterBins = 200;

// The x of the gutter: the middle of the widest strip in the middle half of
// the content that the least text touches (none, for a two-column page; a
// title across both columns adds a little everywhere). The middle of the
// content for a page without text, like a scan.
float DisplayModel::ColumnGutterX(int pageNo) {
    PageInfo* pi = GetPageInfo(pageNo);
    RectF cb = pi ? pi->contentBox.Intersect(PageMediaBoxForLayout(pageNo)) : RectF{};
    if (cb.IsEmpty()) {
        cb = PageMediaBoxForLayout(pageNo);
    }
    float mid = cb.x + (cb.dx / 2);
    if (!pi || cb.dx <= 0) {
        return mid;
    }
    if (pi->columnGutterKnown) {
        return pi->columnGutterX;
    }
    pi->columnGutterKnown = true;
    pi->columnGutterX = mid;

    int counts[kGutterBins]{};
    PageText pt = engine->ExtractPageText(pageNo);
    float binDx = cb.dx / kGutterBins;
    for (int i = 0; i < pt.nCodepoints; i++) {
        Rect r = pt.coords[i];
        if (r.dx <= 0 || r.dy <= 0) {
            continue;
        }
        int b0 = limitValue((int)(((float)r.x - cb.x) / binDx), 0, kGutterBins - 1);
        int b1 = limitValue((int)(((float)(r.x + r.dx) - cb.x) / binDx), 0, kGutterBins - 1);
        for (int b = b0; b <= b1; b++) {
            counts[b]++;
        }
    }
    bool hasText = pt.nCodepoints > 0;
    FreePageText(&pt);
    if (!hasText) {
        return mid;
    }

    int first = kGutterBins / 4;
    int last = (kGutterBins * 3) / 4;
    int least = INT_MAX;
    for (int b = first; b < last; b++) {
        least = std::min(least, counts[b]);
    }
    int bestStart = -1;
    int bestLen = 0;
    for (int b = first; b < last;) {
        if (counts[b] != least) {
            b++;
            continue;
        }
        int start = b;
        while (b < last && counts[b] == least) {
            b++;
        }
        if (b - start > bestLen) {
            bestLen = b - start;
            bestStart = start;
        }
    }
    if (bestStart >= 0) {
        pi->columnGutterX = cb.x + (((float)bestStart + ((float)bestLen / 2)) * binDx);
    }
    return pi->columnGutterX;
}

// col 0 is the page's content left of the gutter, col 1 right of it. The
// content box leaves out the margins.
RectF DisplayModel::ColumnRect(int pageNo, int col) {
    // in page units (GetContentBox() is zoomed)
    PageInfo* pi = GetPageInfo(pageNo);
    if (pi && pi->contentBox.IsEmpty()) {
        pi->contentBox = engine->PageContentBox(pageNo);
    }
    RectF cb = pi ? pi->contentBox.Intersect(PageMediaBoxForLayout(pageNo)) : RectF{};
    if (cb.IsEmpty()) {
        cb = PageMediaBoxForLayout(pageNo);
    }
    float gutter = limitValue(ColumnGutterX(pageNo), cb.x, cb.x + cb.dx);
    if (col == 0) {
        return {cb.x, cb.y, gutter - cb.x, cb.dy};
    }
    return {gutter, cb.y, cb.x + cb.dx - gutter, cb.dy};
}

// columns are read in continuous view and in single page view, but not while
// the whole page is shown for a moment
bool DisplayModel::ReadsColumnsNow() const {
    DisplayMode mode = GetDisplayMode();
    bool modeOk = mode == DisplayMode::Continuous || mode == DisplayMode::SinglePage;
    return readColumns && !columnsWholePage && modeOk && NormalizeRotation(rotation) == 0;
}

// the column the middle of the window is in
bool DisplayModel::CurrentColumn(int* pageNo, int* col) {
    Point mid{viewPort.dx / 2, viewPort.dy / 2};
    int page = GetPageNoByPoint(mid);
    if (!ValidPageNo(page)) {
        page = GetPageNextToPoint(mid);
    }
    if (!ValidPageNo(page)) {
        return false;
    }
    Rect right = CvtToScreen(page, ColumnRect(page, 1));
    *pageNo = page;
    // at fit page the middle of the window is on the gutter: that reads as the left column
    *col = mid.x > right.x + DpiScale(kColumnMarginPx) ? 1 : 0;
    return true;
}

// The view's x for a column s (on screen): a column narrower than the window
// sits against the side away from the other one, so that one stays out of view
static int ColumnViewX(const Rect& viewPort, const Rect& s, int col, int margin) {
    if (s.dx >= viewPort.dx - (2 * margin)) {
        return viewPort.x + s.x - ((viewPort.dx - s.dx) / 2);
    }
    if (col == 0) {
        return viewPort.x + s.x + s.dx + margin - viewPort.dx;
    }
    return viewPort.x + s.x - margin;
}

// scrolls so the column's top (or bottom) is at the window's.
// Single page view shows the page first.
void DisplayModel::ShowColumn(int pageNo, int col, bool top) {
    if (!IsContinuous(GetDisplayMode()) && pageNo != CurrentPageNo()) {
        GoToPage(pageNo, 0);
    }
    Rect s = CvtToScreen(pageNo, ColumnRect(pageNo, col));
    int margin = DpiScale(kColumnMarginPx);
    int y = top ? viewPort.y + s.y - margin : viewPort.y + s.y + s.dy + margin - viewPort.dy;
    ScrollXTo(ColumnViewX(viewPort, s, col, margin));
    ScrollYTo(y);
}

// Scrolls dy within the current column, or jumps to the next / previous one
// at its end. False when Read Columns doesn't apply, for a plain scroll.
bool DisplayModel::ColumnScroll(int dy, bool changePage) {
    if (inColumnScroll || !ReadsColumnsNow()) {
        return false;
    }
    int pageNo = 0;
    int col = 0;
    if (!CurrentColumn(&pageNo, &col)) {
        return false;
    }
    Rect s = CvtToScreen(pageNo, ColumnRect(pageNo, col));
    int margin = DpiScale(kColumnMarginPx);
    inColumnScroll = true;
    defer {
        inColumnScroll = false;
    };
    if (dy > 0) {
        // how far down until the column's end shows
        int room = s.y + s.dy + margin - viewPort.dy;
        if (room > 0) {
            ScrollYBy(std::min(dy, room), changePage);
            return true;
        }
        if (col == 1 && pageNo >= PageCount()) {
            return false;
        }
        ShowColumn(col == 0 ? pageNo : pageNo + 1, col == 0 ? 1 : 0, true);
        return true;
    }
    int room = s.y - margin;
    if (room < 0) {
        ScrollYBy(std::max(dy, room), changePage);
        return true;
    }
    if (col == 0 && pageNo <= 1) {
        return false;
    }
    ShowColumn(col == 1 ? pageNo : pageNo - 1, col == 1 ? 0 : 1, false);
    return true;
}

// Shows the whole page for a moment (a table or a figure across both
// columns), and the next time goes back to the column, as it was.
void DisplayModel::ToggleColumnsWholePage() {
    if (!readColumns) {
        return;
    }
    if (columnsWholePage) {
        columnsWholePage = false;
        SetZoomVirtual(columnsZoom, nullptr);
        SetScrollState(columnsScroll);
        return;
    }
    columnsZoom = GetZoomVirtual();
    columnsScroll = GetScrollState();
    int pageNo = CurrentPageNo();
    columnsWholePage = true;
    SetZoomVirtual(kZoomFitPage, nullptr);
    GoToPage(pageNo, 0);
}

bool DisplayModel::ShowsColumnsWholePage() const {
    return columnsWholePage;
}

// zooms so the page's wider column fills the window's width, and shows the current one
void DisplayModel::FitColumnToWindow() {
    int pageNo = 0;
    int col = 0;
    if (!CurrentColumn(&pageNo, &col)) {
        return;
    }
    float want = (float)(viewPort.dx - (2 * DpiScale(kColumnMarginPx)));
    // measured again after the first step: the scrollbar showing up or going
    // away changes the window's width
    for (int i = 0; i < 2; i++) {
        // in page units: what's on screen lags a zoom change
        float colDx = std::max(ColumnRect(pageNo, 0).dx, ColumnRect(pageNo, 1).dx);
        float real = GetZoomReal(pageNo);
        if (colDx <= 0 || real <= 0) {
            return;
        }
        float zoom = GetZoomVirtual(true) * (want / colDx) / real;
        SetZoomVirtual(limitValue(zoom, kZoomMin, kZoomMax), nullptr);
        want = (float)(viewPort.dx - (2 * DpiScale(kColumnMarginPx)));
    }
    Rect s = CvtToScreen(pageNo, ColumnRect(pageNo, col));
    ScrollXTo(ColumnViewX(viewPort, s, col, DpiScale(kColumnMarginPx)));
}

// Shows on every page the part that rect (in page coordinates) covers on pageNo.
void DisplayModel::TrimPagesToRect(int pageNo, RectF rect) {
    RectF mbox = PageMediaBox(pageNo);
    if (mbox.IsEmpty()) {
        return;
    }
    RectF box((rect.x - mbox.x) / mbox.dx, (rect.y - mbox.y) / mbox.dy, rect.dx / mbox.dx, rect.dy / mbox.dy);
    SetUserCrop(box);
}

// Only stores the values: the caller re-renders (RenderCache::InvalidateAll).
void DisplayModel::SetPageAdjust(int newBrightness, int newContrast) {
    brightness = limitValue(newBrightness, -100, 100);
    contrast = limitValue(newContrast, -100, 100);
}

// Free pan lets the view go past the page edges by half a window, so a
// corner of a drawing can be looked at in the middle of the screen.
void DisplayModel::SetFreePan(bool enable) {
    if (freePan == enable) {
        return;
    }
    freePan = enable;
    if (!pagesInfo) {
        return;
    }
    Relayout(zoomVirtual, rotation);
    RecalcVisibleParts();
    RenderVisibleParts();
    if (cb) {
        cb->UpdateScrollbars(this, canvasSize);
    }
    RepaintDisplay();
}

bool DisplayModel::GetFreePan() const {
    return freePan;
}

Size DisplayModel::PanSlack() const {
    if (!freePan || inPresentation) {
        return {};
    }
    return FreePanSlack(viewPort.Size());
}

// toRight: user moved/keyed toward the right (VK_RIGHT, swipe right).
// LTR: right = next page; manga R2L: left = next page (issue #3964).
bool DisplayModel::GoToPageHorizontal(bool toRight) {
    bool goNext = toRight != displayR2L;
    if (goNext) {
        return GoToNextPage();
    }
    return GoToPrevPage();
}

// called when we decide that the display needs to be redrawn
void DisplayModel::RepaintDisplay() {
    SyncWithEngineLayout();
    cb->Repaint();
}

// Rebuild pagesInfo when a chapter got (re)laid out and the engine's flat page
// numbering shifted underneath us. Restores the view by Location so the user
// doesn't jump: chapter:page identifies a page across a shift, a flat pageNo
// does not.
void DisplayModel::SyncWithEngineLayout() {
    if (!engine || engine->LayoutGeneration() == layoutGeneration) {
        return;
    }
    if (!pagesInfo || syncingWithEngineLayout) {
        return;
    }
    syncingWithEngineLayout = true;
    defer {
        syncingWithEngineLayout = false;
    };

    ScrollState ss = GetScrollState();

    // EPUB restyle resets chapters; lay out the restore target before
    // BuildPagesInfo so pageCount matches (SetScrollState cannot rebuild again).
    if (ss.loc.IsValid() && engine->HasChapters()) {
        engine->PageNoFromLocation(ss.loc);
    }

    // capture old pageNo -> loc before the rebuild so PagesRenumbered can
    // remap page numbers it's holding (selection, ...) instead of dropping them
    VecResize(remapOldLocs, pageCount);
    for (int i = 0; i < pageCount; i++) {
        remapOldLocs[i] = pagesInfo[i].loc;
    }

    BuildPagesInfo();
    Relayout(zoomVirtual, rotation);
    SetScrollState(ss);

    if (gRenderCache) {
        gRenderCache->RekeyForLayoutChange(this);
    }
    cb->PagesRenumbered(this);
}

// Pages of a PDF were inserted or removed in place. Unlike a chapter layout,
// pages have no Location that survives it: the caller has dropped whatever held
// page numbers (selection, renders) and says where to scroll to
void DisplayModel::ReloadPages(const ScrollState& ss) {
    EndComparison(this);
    if (splitCopy) {
        // The engine may already have removed the page the other pane
        // was on. Its old page coordinates no longer refer to that page.
        ScrollState pos(splitCopy->CurrentPageNo(), -1, -1);
        splitCopy->ReloadPages(pos);
    }
    VecReset(remapOldLocs);
    BuildPagesInfo();
    Relayout(zoomVirtual, rotation);
    ScrollState state = ss;
    state.loc = {};
    state.page = ClampI(state.page, 1, std::max(pageCount, 1));
    SetScrollState(state);
    cb->PagesRenumbered(this);
}

void EnsureFullLayout(DisplayModel* dm) {
    if (!dm || !dm->GetEngine()) {
        return;
    }
    dm->GetEngine()->EnsureAllChaptersLaidOut();
    dm->SyncWithEngineLayout();
}

// maps a pre-resync pageNo to its post-resync pageNo, or kInvalidPageNo if
// that page is gone; only meaningful during SyncWithEngineLayout()'s
// PagesRenumbered callback
int DisplayModel::RemapPageNo(int oldPageNo) {
    if (oldPageNo < 1 || oldPageNo > len(remapOldLocs) || !engine) {
        return kInvalidPageNo;
    }
    Location loc = remapOldLocs[oldPageNo - 1];
    if (!loc.IsValid()) {
        return kInvalidPageNo;
    }
    int pageNo = engine->PageNoFromLocation(loc);
    return pageNo >= 1 ? pageNo : kInvalidPageNo;
}

// Return a laid-out page without forcing a placeholder chapter to lay out.
int DisplayModel::FindPageNoByLoc(Location loc) const {
    if (!loc.IsValid() || !pagesInfo) {
        return kInvalidPageNo;
    }
    int lo = 0;
    int hi = pageCount - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        Location m = pagesInfo[mid].loc;
        if (m == loc) {
            return mid + 1;
        }
        bool before = m.chapter < loc.chapter || (m.chapter == loc.chapter && m.page < loc.page);
        if (before) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return kInvalidPageNo;
}

// Posted work uses this to avoid touching a model deleted in the meantime.
static Vec<DisplayModel*> gLiveDisplayModels;

static bool IsDisplayModelValid(DisplayModel* dm) {
    return dm && VecFind(gLiveDisplayModels, dm) >= 0;
}

static void SyncEngineLayoutOnUIThread(DisplayModel* dm) {
    if (!IsDisplayModelValid(dm)) {
        return;
    }
    dm->SyncWithEngineLayout();
    if (dm->splitCopy) {
        dm->splitCopy->SyncWithEngineLayout();
    }
}

// engine->onLayoutChanged: fires on whatever thread laid out a chapter (a
// render thread included), so just post the actual resync to the UI thread
static void OnEngineLayoutChanged(DisplayModel* dm) {
    auto fn = MkFunc0(SyncEngineLayoutOnUIThread, dm);
    uitask::Post(fn, "EngineLayoutChanged");
}

void (*gShowChapterLayoutNotifFn)(DisplayModel* dm, Str msg, bool finished) = nullptr;

struct ChapterLayoutProgressMsg {
    DisplayModel* dm = nullptr;
    int done = 0;
    int total = 0;
    bool finished = false;
};

// debug build: bottom-left tip updated after each chapter of a background layout
static void ShowChapterLayoutProgress(ChapterLayoutProgressMsg* msg) {
    AutoDelete delMsg(msg);
    if (!msg->dm || !IsDisplayModelValid(msg->dm)) {
        return;
    }
    // publish even in release builds: this is what updates the page total
    if (msg->finished) {
        EngineBase* engine = msg->dm->GetEngine();
        if (engine) {
            engine->PublishWarmedChapters();
            msg->dm->SyncWithEngineLayout();
        }
    }
    if (!gIsDebugBuild || !gShowChapterLayoutNotifFn) {
        return;
    }
    EngineBase* engine = msg->dm->GetEngine();
    int pages = engine ? engine->PageCount() : msg->dm->PageCount();
    TempStr text;
    if (msg->finished) {
        text = fmt(Tr("Chapters laid out: %d, %d pages").s, msg->total, pages);
    } else {
        text = fmt(Tr("Laying out chapters: %d / %d").s, msg->done, msg->total);
    }
    gShowChapterLayoutNotifFn(msg->dm, text, msg->finished);
}

static void OnChapterLayoutProgress(DisplayModel* dm, ChapterLayoutProgress* p) {
    if (!p) {
        return;
    }
    // per-chapter tips are debug-only; the finished message publishes the
    // page total in every build
    if (!p->finished && !gIsDebugBuild) {
        return;
    }
    auto* msg = new ChapterLayoutProgressMsg();
    msg->dm = dm;
    msg->done = p->done;
    msg->total = p->total;
    msg->finished = p->finished;
    uitask::Post(MkFunc0(ShowChapterLayoutProgress, msg), "ChapterLayoutProgress");
}

static void OnHeadingTocDone(DisplayModel* dm) {
    if (!IsDisplayModelValid(dm) || !dm->cb) {
        return;
    }
    dm->cb->TocChanged(dm);
}

static void RenderFinishedOnUIThread(PageRenderRequest* req) {
    if (!IsDisplayModelValid(req->dm)) {
        delete req;
        return;
    }
    req->dm->RenderFinished(req);
    delete req;
}

void DisplayModel::RenderFinishedAsync(PageRenderRequest* req) {
    if (req->abort) {
        return;
    }
    auto* copy = new PageRenderRequest(*req);
    auto fn = MkFunc0(RenderFinishedOnUIThread, copy);
    uitask::Post(fn, "RenderFinished");
}

void DisplayModel::RenderFinished(PageRenderRequest* req) {
    if (req->errorCode != 0) {
        PageInfo* pageInfo = GetPageInfo(req->pageNo);
        if (pageInfo) {
            pageInfo->failedToRender = true;
        }
        RepaintDisplay();
    } else if (PageVisible(req->pageNo)) {
        float currentZoom = GetRenderZoom(req->pageNo);
        float largerZoom = currentZoom > req->zoom ? currentZoom : req->zoom;
        bool staleZoom = currentZoom > 0 && largerZoom > 0 && fabsf(currentZoom - req->zoom) > 0.02f * largerZoom;
        if (!staleZoom) {
            RepaintDisplay();
        }
    }
    // continue chained predictive rendering: render the next predicted page
    // (RequestPredictiveRendering stops the chain if the origin page is no
    // longer visible). A failed render still continues the chain so one bad
    // page doesn't stop predicting the rest.
    if (req->nPredictiveRequests > 0) {
        cb->RequestPredictiveRendering(this, req->predictiveOriginPageNo, req->predictiveRequests,
                                       req->nPredictiveRequests);
    }
}

bool DisplayModel::InPresentation() const {
    return inPresentation;
}

void DisplayModel::GetDisplayState(FileState* fs) {
    Str fileNameA = engine->FilePath();
    SetFileStatePath(fs, fileNameA);

    fs->useDefaultState = !gSettings->rememberStatePerDocument;
    str::ReplaceWithCopy(&fs->splitView, SplitStateTemp());

    DisplayMode savedMode = GetDisplayMode();
    float savedZoom = zoomVirtual;
    int savedColumns = pageColumns;
    bool savedAutomatic = automaticColumns;
    if (inPresentation) {
        savedMode = presDisplayMode;
        savedZoom = presZoomVirtual;
        savedColumns = presPageColumns;
        savedAutomatic = presAutomaticColumns;
    } else if (fsDisplayModeSaved) {
        savedMode = fsSavedDisplayMode;
        savedColumns = fsSavedPageColumns;
        savedAutomatic = fsSavedAutomaticColumns;
    }
    str::ReplaceWithCopy(&fs->displayMode, DisplayModeToString(savedMode));
    ZoomToString(&fs->zoom, savedZoom, fs);
    fs->columns = savedColumns;
    fs->automaticColumns = savedAutomatic;

    ScrollState ss = GetScrollState();
    // scrollPos is relative to the first visible page in the scroll state.
    str::ReplaceWithCopy(&fs->pageNo, StoredPagePosForPageTemp(this, ss.page));
    fs->pageCount = PageCount();
    fs->flatPageNo = 0;
    if (HasChapters()) {
        if (engine->ChaptersLaidOut() == engine->ChapterCount()) {
            fs->flatPageNo = CurrentPageNo();
        } else {
            fs->pageCount = 0;
        }
    }
    fs->scrollPos = PointF();
    if (!inPresentation) {
        fs->scrollPos = PointF((float)ss.x, (float)ss.y);
    }
    fs->rotation = rotation;
    fs->displayR2L = displayR2L;
    fs->uniformPageWidth = uniformPageWidth;
    fs->trimEmptyMargins = trimEmptyMargins;
    fs->trimTopBottom = trimTopBottom;
    fs->trimHeadersFooters = trimHeadersFooters;
    fs->trimTop = manualTrimTop;
    fs->trimBottom = manualTrimBottom;
    fs->userCrop = userCrop;
    fs->readingAutoScrollSpeed = autoScrollSpeed;
    fs->readColumns = readColumns;
    fs->freePan = freePan;
    fs->facingStepOne = facingStepOne;
    fs->mirror = mirror;
    fs->brightness = brightness;
    fs->contrast = contrast;
    str::ReplaceWithCopy(&fs->layerStates, EngineMupdfChangedLayerStatesTemp(engine));

    str::Free(fs->decryptionKey);
    fs->decryptionKey = engine->decryptionKey ? str::Dup(engine->decryptionKey) : Str();
}

// Display rotation of an already-known rectangle. Engine::Transform also
// applies the engine's page transform and may load the page; use this when
// we only have an estimate and must not poke the engine.
static SizeF SizeAfterDisplayRotation(SizeF size, int rotation) {
    rotation = NormalizeRotation(rotation);
    if (rotation == 90 || rotation == 270) {
        std::swap(size.dx, size.dy);
    }
    return size;
}

// Fit Visible keeps this much of the page margin (in page units, pt for a
// PDF) around the content so it doesn't touch the window edge
constexpr float kFitVisiblePadding = 2;

static float ContentFitPadding(float zoomVirtual) {
    return zoomVirtual == kZoomFitVisible ? kFitVisiblePadding : 0;
}

// content box grown by pad on every side, never past the page
static RectF PadContentBox(RectF cbox, RectF pageBox, float pad) {
    if (pad <= 0 || cbox.IsEmpty()) {
        return cbox;
    }
    cbox.Inflate(pad, pad);
    return cbox.Intersect(pageBox);
}

SizeF DisplayModel::PageSizeAfterRotation(int pageNo, bool fitToContent, float contentPad) const {
    PageInfo* pageInfo = GetPageInfo(pageNo);
    ReportIf(!pageInfo);

    if (fitToContent && pageInfo->contentBox.IsEmpty()) {
        pageInfo->contentBox = engine->PageContentBox(pageNo);
        if (pageInfo->contentBox.IsEmpty()) {
            return PageSizeAfterRotation(pageNo);
        }
    }

    // not the layout box: the top / bottom trims never change the zoom
    RectF pageBox = PageZoomBox(pageNo);
    RectF box = fitToContent ? PadContentBox(pageInfo->contentBox, pageBox, contentPad) : pageBox;
    // EngineImages::Transform calls PageMediabox, which extracts (and may
    // decode) that page. Continuous fit-width walks every page here; for
    // un-measured comic/image pages we only have an estimate and must not
    // load them. Visible pages are measured later in
    // EnsureMediaBoxesForVisiblePages().
    if (useLazyMediaBoxes && !IsMediaBoxKnown(pageInfo->mediaBox)) {
        return SizeAfterDisplayRotation(box.Size(), PageRotation(pageNo));
    }
    return engine->Transform(box, pageNo, 1.0, PageRotation(pageNo)).Size();
}

/* given 'columns' and an absolute 'pageNo', return the number of the first
   page in a row to which a 'pageNo' belongs e.g. if 'columns' is 2 and we
   have 5 pages in 3 rows (depending on showCover):

   Pages   Result           Pages   Result           Pages   Result (R2L)
   (1,2)   1                  (1)   1                (2,1)   1
   (3,4)   3                (2,3)   2                (4,3)   3
   (5)     5                (4,5)   4                  (5)   5
 */
static int FirstPageInARowNo(int pageNo, int columns, bool showCover) {
    if (columns < 1) {
        columns = 1;
    }
    if (showCover && columns > 1) {
        if (pageNo <= 1) {
            return 1;
        }
        int afterCover = pageNo - 2;
        return 2 + ((afterCover / columns) * columns);
    }
    return 1 + ((pageNo - 1) / columns) * columns;
}

static int LastPageInARowNo(int pageNo, int columns, bool showCover, int pageCount) {
    int firstPageNo = FirstPageInARowNo(pageNo, columns, showCover);
    if (showCover && columns > 1 && firstPageNo == 1) {
        return 1;
    }
    return std::min(firstPageNo + std::max(columns, 1) - 1, pageCount);
}

// ComicBookUI / ImageUI LandscapeAsSpread (issues #1324, #872): in facing and
// book view, a landscape image occupies the whole two-page row instead of
// pairing with the next page. PDFs keep the rigid 2-column pairing.
bool DisplayModel::ShouldTreatLandscapeAsSpread() const {
    if (!engine || !engine->isImageCollection) {
        return false;
    }
    if (IsSingle(GetDisplayMode())) {
        return false;
    }
    if (engine->kind == kindEngineComicBooks) {
        return gSettings->comicBookUI.landscapeAsSpread;
    }
    return gSettings->imageUI.landscapeAsSpread;
}

static bool IsFitContentZoom(float zoomVirtual) {
    return zoomVirtual == kZoomFitContent || zoomVirtual == kZoomFitVisible;
}

// UI thread only (Relayout). Render threads read the cache under pagesInfoLock
// (MakeRoomForBitmap, PageVisibleNearbyLocked), so it is built aside and swapped in.
void DisplayModel::BuildPageRows() {
    int n = PageCount();
    bool useSpreads = n > 0 && ShouldTreatLandscapeAsSpread();
    bool automatic = n > 0 && UsesAutomaticColumns();
    bool book = IsBookView(GetDisplayMode());
    bool step = automatic && StepsOnePage();
    bool stacked = automatic && ContentScrollHorizontal();
    Size vp = viewPort.dx > 0 && viewPort.dy > 0 ? viewPort.Size() : totalViewPortSize;
    int available =
        stacked ? vp.dy - windowMargin.top - windowMargin.bottom : vp.dx - windowMargin.left - windowMargin.right;
    // Turning a page doesn't change the row boundaries of a fixed-scale PDF.
    // Fit zoom, per-page scaling and mutable content boxes still need a scan.
    AutomaticRowKey key;
    if (automatic && HasAutomaticRows() && EngineMupdfIsPdf(engine) && zoomVirtual > 0 && !uniformPageWidth &&
        !trimEmptyMargins && !HasUserCrop()) {
        key = {zoomVirtual * 0.01f * dpiFactor, rotation, available, pageSpacing.dx, book, step};
        if (key == automaticRowKey && HasPageRows()) {
            return;
        }
    }
    Vec<u8> flags;
    Vec<int> first;
    Vec<int> last;
    if (useSpreads) {
        VecResize(flags, n);
        for (int i = 0; i < n; i++) {
            flags[i] = 0;
            PageInfo* pi = GetPageInfo(i + 1);
            if (!pi || !IsMediaBoxKnown(pi->mediaBox)) {
                continue;
            }
            SizeF sz = PageSizeAfterRotation(i + 1);
            if (sz.dx > sz.dy) {
                flags[i] = 1;
            }
        }
    }

    int maxColumns = 1;
    if (useSpreads || automatic) {
        VecResize(first, n);
        VecResize(last, n);
        Vec<int> widths;
        int columns = GetLayoutColumns();
        if (automatic) {
            // Fit Content in paged mode must not read every page's content box.
            columns = HasAutomaticRows() && IsFitContentZoom(zoomVirtual) ? 1 : kMaxPageColumns;
            if (columns > 1) {
                AutomaticPageWidths(widths, stacked);
            }
        }
        for (int p = 1; p <= n;) {
            FacingRow row = PageRowAt(p, n, columns, book, flags);
            if (len(widths) > 0) {
                row.lastPage = AutomaticRowEnd(p, row.lastPage, widths, available, pageSpacing.dx);
            }
            maxColumns = std::max(maxColumns, row.lastPage - p + 1);
            // Step One Page can start a row at any page, including a page
            // inside the current row. Otherwise cache the containing row.
            int next = step ? p + 1 : row.lastPage + 1;
            for (int i = p; i < next; i++) {
                first[i - 1] = p;
                last[i - 1] = row.lastPage;
            }
            p = next;
        }
    }

    ScopedMutex scope(&pagesInfoLock);
    spreadFlags = flags;
    rowFirst = first;
    rowLast = last;
    automaticRowsCached = automatic;
    automaticRowKey = key;
    automaticLayoutColumns = maxColumns;
}

bool DisplayModel::HasPageRows() const {
    int n = PageCount();
    return n > 0 && automaticRowsCached == UsesAutomaticColumns() && len(rowFirst) == n && len(rowLast) == n;
}

// rows of a non-continuous facing / book view stepping one page start at any
// page: the row of page 5 is 5-6
bool DisplayModel::StepsOnePage() const {
    DisplayMode mode = GetDisplayMode();
    return facingStepOne && !IsSingle(mode) && !IsContinuous(mode);
}

int DisplayModel::FirstPageInRow(int pageNo) const {
    int n = PageCount();
    if (n <= 0) {
        return 1;
    }
    pageNo = limitValue(pageNo, 1, n);
    if (StepsOnePage()) {
        return pageNo;
    }
    if (HasPageRows() && (UsesAutomaticColumns() || ShouldTreatLandscapeAsSpread())) {
        return rowFirst[pageNo - 1];
    }
    return FirstPageInARowNo(pageNo, GetLayoutColumns(), IsBookView(GetDisplayMode()));
}

int DisplayModel::LastPageInRow(int pageNo) const {
    int n = PageCount();
    if (n <= 0) {
        return 1;
    }
    pageNo = limitValue(pageNo, 1, n);
    if (UsesAutomaticColumns() && HasPageRows()) {
        return rowLast[pageNo - 1];
    }
    int columns = GetLayoutColumns();
    bool book = IsBookView(GetDisplayMode());
    bool spreads = ShouldTreatLandscapeAsSpread() && HasPageRows();
    if (StepsOnePage()) {
        Vec<u8> noSpreads;
        return PageRowAt(pageNo, n, columns, book, spreads ? spreadFlags : noSpreads).lastPage;
    }
    return spreads ? rowLast[pageNo - 1] : LastPageInARowNo(pageNo, columns, book, n);
}

// the page a facing / book view row starts at when going to pageNo. Stepping
// one page keeps the row on screen when it has pageNo (a search match on the
// right page doesn't shift the pages).
int DisplayModel::RowStartForPage(int pageNo) const {
    if (!StepsOnePage()) {
        return FirstPageInRow(pageNo);
    }
    if (landOnPage) {
        return pageNo;
    }
    if (startPage <= pageNo && pageNo <= LastPageInRow(startPage)) {
        return startPage;
    }
    return pageNo == PageCount() ? LastRowStart() : pageNo;
}

int DisplayModel::LastRowStart() const {
    int last = PageCount();
    if (!StepsOnePage()) {
        return FirstPageInRow(last);
    }
    // Fill the last row without crossing a cover or a landscape spread.
    int first = last;
    while (first > 1 && LastPageInRow(first - 1) == last) {
        first--;
    }
    return first;
}

// Takes ownership of engine, including when it cannot be displayed.
// --- background trim scan --------------------------------------------------
// Reading the text of every page of a long book takes many seconds, so the scan
// of SmartMargins.h runs on a worker. Its results reach the UI thread in one
// batch, the layout is redone once with the view held in place, and progress
// reaches the window through the controller callback. A model that went away
// meanwhile is recognised by its absence from gLiveDisplayModels, a scan made
// stale by InvalidateTrimScan() by its generation. Generations come from one
// process-wide counter, so a model that reuses a freed model's address can't
// match an old scan. A scan that is no longer wanted is also told to stop.
static AtomicInt gTrimScanGenCounter = 0;

// the progress notification only appears for a scan that is slow
constexpr double kTrimScanNotifyAfterMs = 300.0;

struct TrimScanRun {
    TrimScanJob job;
    DisplayModel* dm = nullptr;
    int gen = 0;
    AtomicInt cancel = 0; // set on the UI thread, read by the worker
    TimeStamp start;
};

struct TrimScanProgressMsg {
    DisplayModel* dm = nullptr;
    int gen = 0;
    int done = 0;
    int total = 0;
    double elapsedMs = 0;
};

static bool TrimScanIsCurrent(DisplayModel* dm, int gen) {
    return gen != 0 && IsDisplayModelValid(dm) && dm->trimScanGen == gen;
}

static void TrimScanProgressUi(TrimScanProgressMsg* m) {
    if (TrimScanIsCurrent(m->dm, m->gen) && m->dm->cb && m->elapsedMs >= kTrimScanNotifyAfterMs) {
        m->dm->cb->TrimScanProgress(m->dm, m->done, m->total);
    }
    delete m;
}

static void TrimScanFinishedUi(TrimScanRun* run) {
    DisplayModel* dm = run->dm;
    TrimScanJob* job = &run->job;
    if (TrimScanIsCurrent(dm, run->gen)) {
        dm->trimScanRun = nullptr;
        dm->trimScanRunning = false;
        dm->trimScanHeaders = job->withHeaders;
        dm->trimScanFromCache = job->fromCache;
        dm->trimScanHasBands = job->withHeaders;
        dm->hfTopPt = job->hfTopPt;
        dm->hfBottomPt = job->hfBottomPt;
        VecReset(dm->pageTrims);
        for (int i = 0; i < len(job->results); i++) {
            const PageTrimInfo& r = job->results[i];
            VecAppend(dm->pageTrims, r);
            PageInfo* pi = dm->GetPageInfo(i + 1);
            if (pi && pi->contentBox.IsEmpty()) {
                pi->contentBox = r.contentBox;
            }
        }
        logf("trim scan: %d pages in %.0f ms (%s)\n", job->nPages, job->ms,
             job->fromCache ? StrL("cache hit") : StrL("scanned"));
        // bitmaps rendered before the crop was known are of the untrimmed page
        // and would be blitted as-is into the trimmed slots
        if (gRenderCache) {
            gRenderCache->FreeForDisplayModel(dm);
        }
        if (dm->pagesInfo) {
            ScrollState state = dm->GetScrollState();
            dm->Relayout(dm->GetZoomVirtual(), dm->GetRotation());
            dm->SetScrollState(state);
        }
        if (dm->cb) {
            // removes the progress notification
            dm->cb->TrimScanProgress(dm, job->nPages, job->nPages);
            dm->cb->Repaint();
        }
    }
    run->job.engine->Release();
    delete run;
}

// the next two run on the worker thread
static void TrimScanProgressWorker(TrimScanJob* job, int done, int total) {
    TrimScanRun* run = (TrimScanRun*)job->user;
    auto* m = new TrimScanProgressMsg();
    m->dm = run->dm;
    m->gen = run->gen;
    m->done = done;
    m->total = total;
    m->elapsedMs = TimeSinceInMs(run->start);
    uitask::Post(MkFunc0<TrimScanProgressMsg>(TrimScanProgressUi, m), "TrimScanProgress");
}

static void TrimScanDoneWorker(TrimScanJob* job) {
    TrimScanRun* run = (TrimScanRun*)job->user;
    // last use of the engine on this thread; once the task is posted the UI
    // thread may release it
    job->engine->ReleaseTextExtractionThreadContext();
    AtomicIntDec(&gDangerousThreadCount);
    uitask::Post(MkFunc0<TrimScanRun>(TrimScanFinishedUi, run), "TrimScanFinished");
}

static void TrimScanThread(TrimScanRun* run) {
    RunTrimScan(&run->job);
}

void DisplayModel::StartTrimScan(bool withHeaders, bool force) {
    if (!engine || engine->PageCount() <= 0) {
        return;
    }
    bool covered = trimScanRunning || len(pageTrims) > 0;
    if (!force && covered && (trimScanHeaders || !withHeaders)) {
        return;
    }
    // headers are wanted now and the scan under way / done lacks them
    CancelTrimScan();
    trimScanGen = AtomicIntInc(&gTrimScanGenCounter);
    trimScanRunning = true;
    trimScanHeaders = withHeaders;
    auto* run = new TrimScanRun();
    run->dm = this;
    run->gen = trimScanGen;
    run->start = TimeGet();
    run->job.engine = engine;
    engine->AddRef();
    run->job.nPages = engine->PageCount();
    run->job.withHeaders = withHeaders;
    run->job.useCache = !trimScanNoCache;
    run->job.onProgress = TrimScanProgressWorker;
    run->job.onDone = TrimScanDoneWorker;
    run->job.cancel = &run->cancel;
    run->job.user = run;
    trimScanRun = run;
    AtomicIntInc(&gDangerousThreadCount);
    RunAsync(MkFunc0<TrimScanRun>(TrimScanThread, run), StrL("TrimScan"));
}

void DisplayModel::CancelTrimScan() {
    if (trimScanRun) {
        AtomicIntSet(&trimScanRun->cancel, 1);
        trimScanRun = nullptr;
    }
    // the run's results are dropped; its own task still frees it
    trimScanGen = AtomicIntInc(&gTrimScanGenCounter);
    if (trimScanRunning) {
        trimScanRunning = false;
        if (cb) {
            // removes the progress notification
            cb->TrimScanProgress(this, 0, 0);
        }
    }
}

void DisplayModel::InvalidateTrimScan() {
    CancelTrimScan();
    trimScanRunning = false;
    trimScanHeaders = false;
    trimScanHasBands = false;
    hfTopPt = 0.0f;
    hfBottomPt = 0.0f;
    VecReset(pageTrims);
    // tiles rendered for the old crop don't fit the new page slots
    if (gRenderCache) {
        gRenderCache->FreeForDisplayModel(this);
    }
}

// the pages' content changed (annotations added or removed, pages edited, the
// file saved or reloaded): what was measured is out of date
void DisplayModel::RestartTrimScanIfNeeded(bool dropResults) {
    if (!trimTopBottom) {
        // nothing uses the results: drop them, the next scan starts afresh
        if (len(pageTrims) > 0 || trimScanRunning) {
            InvalidateTrimScan();
        }
        return;
    }
    if (engine) {
        ForgetTrimCache(engine->FilePath());
    }
    // not from the cache, which was made for the file as it is on disk
    trimScanNoCache = true;
    if (dropResults) {
        InvalidateTrimScan();
        TrimModeChanged();
    } else {
        // the old results keep the pages as they were until the new ones land
        StartTrimScan(trimHeadersFooters, true);
    }
}

const PageTrimInfo* DisplayModel::PageTrim(int pageNo) const {
    if (pageNo < 1 || pageNo > len(pageTrims)) {
        return nullptr;
    }
    return &pageTrims[pageNo - 1];
}

DisplayModel* DisplayModel::Create(EngineBase* engine, DocControllerCallback* cb) {
    if (!engine || engine->PageCount() <= 0 || !cb) {
        SafeEngineRelease(&engine);
        return nullptr;
    }
    return new DisplayModel(engine, cb);
}

// must call SetInitialViewSettings() after creation
DisplayModel::DisplayModel(EngineBase* engine, DocControllerCallback* cb, bool preview) : DocController(cb) {
    this->engine = engine;
    engineType = engine->kind;
    VecAppend(gLiveDisplayModels, this);

    SetUiDpi(96);

    textSelection = new TextSelection(engine);
    textSearch = new TextSearch(engine);

    splitPreview = preview;
    if (preview) {
        return;
    }
    engine->SetOnLayoutChanged(MkFunc0(OnEngineLayoutChanged, this));
    engine->SetOnChapterLayoutProgress(MkFunc1(OnChapterLayoutProgress, this));

    StartHeadingToc(HeadingTocStart::IfEnabled);
}

// build Bookmarks from numbered headings for a document without an outline
void DisplayModel::StartHeadingToc(HeadingTocStart start) {
    EngineMupdfStartHeadingToc(engine, MkFunc0(OnHeadingTocDone, this), start);
}

// WindowMargin and PageSpacing are screen-space sizes written by the user at
// 100% scaling, so they have to be scaled to the dpi of the window showing the
// document. Called again from the WM_DPICHANGED path so moving the window to a
// monitor with different scaling re-scales them (the caller relayouts).
void DisplayModel::SetUiDpi(int dpi) {
    if (dpi <= 0) {
        dpi = 96;
    }
    uiDpi = dpi;
    WindowMargin m;
    Size sp;
    if (!engine->isImageCollection) {
        m = gSettings->fixedPageUI.windowMargin;
        sp = gSettings->fixedPageUI.pageSpacing;
    } else {
        m = gSettings->comicBookUI.windowMargin;
        sp = gSettings->comicBookUI.pageSpacing;
    }
    auto scale = [dpi](int n) -> int { return DpiScaleByDpi(dpi, n); };
    windowMargin = {scale(m.top), scale(m.right), scale(m.bottom), scale(m.left)};
    pageSpacing = {scale(sp.dx), scale(sp.dy)};
#ifdef DRAW_PAGE_SHADOWS
    windowMargin.top += scale(3);
    windowMargin.bottom += scale(5);
    windowMargin.right += scale(3);
    windowMargin.left += scale(1);
    pageSpacing.dx += scale(4);
    pageSpacing.dy += scale(4);
#endif
}

// The window gave the model up but a render in flight delays its delete. Its
// callback dies with the window, so UI tasks posted for the model (chapter
// layout progress, render finished, ...) must stop running on it.
void DisplayModel::Retire() {
    CloseSplit();
    VecRemove(gLiveDisplayModels, this);
    CancelTrimScan();
    pauseRendering = true;
    // its progress callback is for the tab that is going away
    EngineMupdfCancelLoadAllAnnotations(engine);
}

// The tab's controller stays bound to its UI, search, PDF scripts and
// engine callbacks. A second layout of the same engine only renders pages.
struct PanePosition {
    ScrollState scroll;
    float zoom = kZoomFitPage;
    int rotation = 0;
    DisplayMode mode = DisplayMode::Continuous;
    int columns = 0;
    bool automatic = false;
};

static PanePosition PanePositionOf(DisplayModel* dm) {
    return {dm->GetScrollState(), dm->GetZoomVirtual(), dm->GetRotation(),
            dm->GetDisplayMode(), dm->pageColumns,      dm->automaticColumns};
}

static void ApplyPanePosition(DisplayModel* dm, const PanePosition& view) {
    dm->SetPageLayout(view.mode, view.columns, view.automatic);
    dm->Relayout(view.zoom, view.rotation);
    if (dm->pendingRelayout) {
        dm->pendingScroll = view.scroll;
        dm->hasPendingScroll = true;
    } else {
        dm->SetScrollState(view.scroll);
    }
}

bool DisplayModel::CanSplit() const {
    // Reflowable books can repaginate the shared engine when the width changes.
    return !splitPreview && !engine->isReflowable && !engine->HasChapters() && PageCount() > 0;
}

void DisplayModel::CloseSplit() {
    EndComparison(this);
    DisplayModel* other = splitCopy;
    splitCopy = nullptr;
    splitPeer = 0;
    splitSecond = false;
    splitStacked = false;
    splitRatio = 500;
    if (other) {
        other->pauseRendering = true;
        if (gRenderCache) {
            gRenderCache->CancelRenderingBlocking(other);
            gRenderCache->FreeForDisplayModel(other);
        }
        other->cb = nullptr;
        delete other;
    }
}

void DisplayModel::OpenSplit(bool stacked) {
    if (splitCopy || !CanSplit()) {
        return;
    }
    splitStacked = stacked;
    engine->AddRef();
    auto* other = new DisplayModel(engine, cb, true);
    other->SetUiDpi(uiDpi);
    other->renderScale = renderScale;
    other->brightness = brightness;
    other->contrast = contrast;
    other->pageColumns = pageColumns;
    other->automaticColumns = automaticColumns;
    other->SetInitialViewSettings(GetDisplayMode(), CurrentPageNo(), totalViewPortSize, 96);
    other->dpiFactor = dpiFactor;
    other->displayR2L = displayR2L;
    other->Relayout(zoomVirtual, rotation);
    if (!pendingRelayout) {
        other->SetScrollState(GetScrollState());
    }
    splitCopy = other;
}

// Exchange navigation state rather than rebinding the controller that owns
// selection, async callbacks, and the engine's background work.
void DisplayModel::SwitchSplit() {
    if (!splitCopy) {
        return;
    }
    auto old = PanePositionOf(this);
    auto next = PanePositionOf(splitCopy);
    splitSecond = !splitSecond;
    // Restore each position at its own pane size so an uneven split
    // doesn't clamp the scroll offset to the other pane's bounds.
    std::swap(totalViewPortSize, splitCopy->totalViewPortSize);
    std::swap(navHistory, splitCopy->navHistory);
    std::swap(navHistoryIdx, splitCopy->navHistoryIdx);
    ApplyPanePosition(splitCopy, old);
    ApplyPanePosition(this, next);
    cb->PageNoChanged(this, CurrentPageNo());
    cb->ZoomChanged(this, GetZoomVirtual());
}

TempStr DisplayModel::SplitStateTemp() {
    // The usual file and session fields describe the active view. Tab pairs
    // are temporary and do not open additional files on session restore.
    if (!splitCopy) {
        return {};
    }
    auto view = PanePositionOf(splitCopy);
    return fmt("%d %d %d %d %.3f %.3f %.4f %d %d %d %d", (int)splitStacked, splitRatio, (int)splitSecond,
               view.scroll.page, view.scroll.x, view.scroll.y, (double)view.zoom, view.rotation, (int)view.mode,
               view.columns, (int)view.automatic);
}

void DisplayModel::RestoreSplit(Str value) {
    if (!len(value) || !CanSplit()) {
        return;
    }
    int stacked, ratio, second, page, rotation, mode, columns, automatic;
    float x, y, zoom;
    if (str::IsNull(str::Parse(value, "%d %d %d %d %f %f %f %d %d %d %d%$", &stacked, &ratio, &second, &page, &x, &y,
                               &zoom, &rotation, &mode, &columns, &automatic)) ||
        !IsValidZoom(zoom) || !isfinite(x) || !isfinite(y) || fabsf(x) > 1e8f || fabsf(y) > 1e8f || rotation < 0 ||
        rotation >= 360 || rotation % 90 || mode < (int)DisplayMode::SinglePage ||
        mode > (int)DisplayMode::ContinuousBookView || columns < 0 || columns > kMaxPageColumns) {
        return;
    }
    OpenSplit(stacked != 0);
    splitStacked = stacked != 0;
    splitSecond = second != 0;
    splitRatio = limitValue(ratio, 100, 900);
    ApplyPanePosition(splitCopy, {ScrollState(limitValue(page, 1, PageCount()), x, y), zoom, rotation,
                                  (DisplayMode)mode, columns, automatic != 0});
}

DisplayModel::~DisplayModel() {
    CloseSplit();
    logf("~DisplayModel: 0x%p\n", this);
    VecRemove(gLiveDisplayModels, this);
    trimScanRunning = false; // nothing to notify: the tab is going away
    CancelTrimScan();
    pauseRendering = true;
    if (!splitPreview) {
        EngineMupdfCancelHeadingToc(engine);
        EngineMupdfCancelLoadAllAnnotations(engine);
    }
    if (cb) {
        cb->CleanUp(this);
    }

    delete pdfSync;
    delete textSearch;
    delete textSelection;
    if (engine && !splitPreview) {
        engine->CancelBackgroundChapterLayout();
        engine->SetOnChapterLayoutProgress({});
        engine->SetOnLayoutChanged(Func0{});
    }
    SafeEngineRelease(&engine);
    free(pagesInfo);
}

// the page size we assume when we don't know the real one: A4 (Letter in
// countries using the imperial system), in the document's own units
static RectF DefaultMediaBox(EngineBase* engine) {
    float fileDPI = engine->fileDPI;
    if (0 == GetMeasurementSystem()) {
        return {0, 0, (float)(21.0 / 2.54 * fileDPI), (float)(29.7 / 2.54 * fileDPI)};
    }
    return {0, 0, (float)(8.5 * fileDPI), 11 * fileDPI};
}

RectF DisplayModel::PageMediaBox(int pageNo) const {
    PageInfo* pi = GetPageInfo(pageNo);
    if (!pi) {
        return {};
    }
    if (pi->state == PageInfoState::Known) {
        return pi->mediaBox;
    }
    if (pi->state == PageInfoState::Error) {
        return {};
    }
    pi->mediaBox = engine->PageMediabox(pageNo);
    if (pi->mediaBox.IsEmpty()) {
        pi->mediaBox = DefaultMediaBox(engine);
        pi->state = PageInfoState::Error;
    } else {
        pi->state = PageInfoState::Known;
    }
    return pi->mediaBox;
}

// The media box to lay a page out with. For comic books and image directories
// measuring a page means reading the image off disk (slow on network drives),
// and continuous mode needs the size of *every* page. So we only measure the
// pages the user can actually see and lay the rest out with an estimate; they
// get measured (and the layout redone) once they scroll into view.
RectF DisplayModel::PageMediaBoxForLayout(int pageNo) const {
    return PageVerticalTrimBox(pageNo, NormalizeRotation(PageRotation(pageNo)));
}

// The page box with the vertical trims applied as they are for a page shown
// with rotation rot. Save Trimmed Pages passes 0: what is written into the file
// is the trim of the upright page, whatever the view's rotation.
RectF DisplayModel::PageVerticalTrimBox(int pageNo, int rot) const {
    RectF zoomBox = PageZoomBox(pageNo);
    if (!HasVerticalTrim() || zoomBox.IsEmpty()) {
        return zoomBox;
    }
    RectF box = PageTrimmedBox(pageNo, zoomBox, rot);
    // edges the reader gave back (in screen terms: top / bottom as shown)
    int expanded = PageMarginExpandedEdges(pageNo);
    if (expanded != 0) {
        if (rot == 180) {
            expanded =
                ((expanded & kPageEdgeTop) ? kPageEdgeBottom : 0) | ((expanded & kPageEdgeBottom) ? kPageEdgeTop : 0);
        }
        float top = (expanded & kPageEdgeTop) ? zoomBox.y : box.y;
        float bottom = (expanded & kPageEdgeBottom) ? zoomBox.y + zoomBox.dy : box.y + box.dy;
        box.y = top;
        box.dy = bottom - top;
    }
    return box;
}

// Step 1 of the layout box (before the top / bottom trims): the estimated or
// measured media box with the user crop applied, or the content box when
// trimming empty margins.
RectF DisplayModel::PageZoomBox(int pageNo) const {
    PageInfo* pi = GetPageInfo(pageNo);
    if (!pi) {
        return {};
    }
    RectF crop = cropPreview ? GetPageCrop(pageNo) : RectF{};
    if (crop.IsEmpty() && trimEmptyMargins && !pi->contentBox.IsEmpty()) {
        return pi->contentBox;
    }
    RectF box = estimatedMediaBox;
    if (IsMediaBoxKnown(pi->mediaBox)) {
        // includes PageInfoState::Error, where mediaBox is the default box
        box = pi->mediaBox;
    } else if (!useLazyMediaBoxes) {
        box = PageMediaBox(pageNo);
    }
    if (crop.IsEmpty()) {
        return box;
    }
    return {box.x + crop.x * box.dx, box.y + crop.y * box.dy, crop.dx * box.dx, crop.dy * box.dy};
}

// What Trim Top and Bottom, Trim Headers and Footers and the manual trim leave
// of the page, in page space. Only the height changes: the width is what the
// zoom is computed from. Until the scan's results are in the page is whole.
// Rotated 90 / 270 the page's top and bottom are its sides on screen: left alone.
RectF DisplayModel::PageTrimmedBox(int pageNo, RectF zoomBox, int rot) const {
    if (rot == 90 || rot == 270) {
        return zoomBox;
    }
    RectF box = zoomBox;
    const PageTrimInfo* t = trimTopBottom ? PageTrim(pageNo) : nullptr;
    if (t && !t->contentBox.IsEmpty()) {
        const RectF& content = t->contentBox;
        float zTop = zoomBox.y;
        float zBottom = zoomBox.y + zoomBox.dy;
        float top = std::max(zTop, content.y - kSmartMarginPadPt);
        float bottom = std::min(zBottom, content.y + content.dy + kSmartMarginPadPt);
        if (trimHeadersFooters && t->hasBody) {
            const PageBody& body = t->body;
            // only the side this page has a header / footer on: a page without
            // one may open with a plate or an ornament there is no text line for
            if (body.hasHeader) {
                top = std::max(top, body.top - kSmartMarginPadPt);
                top = std::max(top, std::min(body.limitTop, body.top));
            }
            if (body.hasFooter) {
                bottom = std::min(bottom, body.bottom + kSmartMarginPadPt);
                bottom = std::min(bottom, std::max(body.limitBottom, body.bottom));
            }
        }
        // the outer edges of the document stay: a document opens on its title and
        // ends part-way down a page, and cropping those to the text blows what
        // little is there up to a whole page
        bool flipped = rot == 180;
        if (pageNo <= 1) {
            (flipped ? bottom : top) = flipped ? zBottom : zTop;
        }
        if (pageNo >= PageCount()) {
            (flipped ? top : bottom) = flipped ? zTop : zBottom;
        }
        if (bottom > top) {
            box.y = top;
            box.dy = bottom - top;
        }
    }
    return ApplyManualTrim(box, zoomBox, rot == 180);
}

// independent of the scan: a scanned book gets nothing from the automatic pass
RectF DisplayModel::ApplyManualTrim(RectF box, RectF media, bool flipped) const {
    if (!HasManualTrim()) {
        return box;
    }
    float fTop = manualTrimTop;
    float fBottom = manualTrimBottom;
    if (flipped) {
        std::swap(fTop, fBottom);
    }
    float top = std::max(box.y, media.y + media.dy * fTop);
    float bottom = std::min(box.y + box.dy, media.y + media.dy * (1.0f - fBottom));
    // a trim that would leave a sliver is a mis-set trim
    if (bottom - top < media.dy * 0.05f) {
        return box;
    }
    box.y = top;
    box.dy = bottom - top;
    return box;
}

int DisplayModel::PageMarginExpandedEdges(int pageNo) const {
    for (const MarginExpansion& e : marginExpanded) {
        if (e.pageNo == pageNo) {
            return e.edges;
        }
    }
    return 0;
}

void DisplayModel::SetPageMarginExpanded(int pageNo, int edges, bool expanded) {
    for (int i = 0; i < len(marginExpanded); i++) {
        MarginExpansion& e = marginExpanded[i];
        if (e.pageNo != pageNo) {
            continue;
        }
        e.edges = expanded ? (e.edges | edges) : (e.edges & ~edges);
        if (e.edges == 0) {
            VecRemoveAt(marginExpanded, i);
        }
        TrimModeChanged();
        return;
    }
    if (expanded && edges != 0) {
        VecAppend(marginExpanded, MarginExpansion{pageNo, edges});
        TrimModeChanged();
    }
}

// edges (as shown on screen) of the page that are shorter than its zoom box
int DisplayModel::PageMarginTrimmedEdges(int pageNo) const {
    if (!HasVerticalTrim()) {
        return 0;
    }
    RectF zoomBox = PageZoomBox(pageNo);
    RectF box = PageMediaBoxForLayout(pageNo);
    int edges = 0;
    if (box.y > zoomBox.y + 1.0f) {
        edges |= kPageEdgeTop;
    }
    if (box.y + box.dy < zoomBox.y + zoomBox.dy - 1.0f) {
        edges |= kPageEdgeBottom;
    }
    if (NormalizeRotation(PageRotation(pageNo)) == 180) {
        edges = ((edges & kPageEdgeTop) ? kPageEdgeBottom : 0) | ((edges & kPageEdgeBottom) ? kPageEdgeTop : 0);
    }
    return edges;
}

// Suggestion for the manual trim dialog: the document's running header and
// footer bands, a little past the band so the rule under a header goes too.
bool DisplayModel::SuggestHeaderFooterTrim(float* topOut, float* bottomOut) {
    *topOut = 0.0f;
    *bottomOut = 0.0f;
    float topPt = hfTopPt;
    float bottomPt = hfBottomPt;
    if (!trimScanHasBands) {
        DetectRunningHeaderFooter(engine, &topPt, &bottomPt);
    }
    float pageDy = PageMediaBox(1).dy;
    if (pageDy <= 0.0f) {
        return false;
    }
    float pad = kSmartMarginPadPt * 2.0f;
    if (topPt > 0.0f) {
        *topOut = std::clamp((topPt + pad) / pageDy, 0.0f, 0.45f);
    }
    if (bottomPt > 0.0f) {
        *bottomOut = std::clamp((bottomPt + pad) / pageDy, 0.0f, 0.45f);
    }
    return *topOut > 0.0f || *bottomOut > 0.0f;
}

// Pick the most common size among all pages measured so far. Visible spreads
// must not flip the estimate back and forth while scrolling a long comic.
void DisplayModel::UpdateEstimatedMediaBox() {
    if (!useLazyMediaBoxes) {
        return;
    }
    // a box this small is a thumbnail or a spacer image, not representative
    constexpr float kMinEstimateSize = 100;
    // distinct page sizes we tally; more than a handful means the pages have no
    // common size worth finding
    constexpr int kMaxSizes = 16;

    struct SizeCount {
        SizeF size;
        int n;
    };
    SizeCount sizes[kMaxSizes];
    int nSizes = 0;

    for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
        PageInfo* pi = GetPageInfo(pageNo);
        if (!IsMediaBoxKnown(pi->mediaBox)) {
            continue;
        }
        SizeF size = pi->mediaBox.Size();
        int idx = -1;
        for (int i = 0; i < nSizes; i++) {
            if (sizes[i].size == size) {
                idx = i;
                break;
            }
        }
        if (idx < 0) {
            if (nSizes == kMaxSizes) {
                continue;
            }
            idx = nSizes++;
            sizes[idx] = {size, 0};
        }
        sizes[idx].n++;
    }

    SizeF best;
    int bestN = 0;
    for (int i = 0; i < nSizes; i++) {
        const SizeCount& sc = sizes[i];
        // On a tie keep the earlier size so the estimate remains stable.
        if (sc.n > bestN) {
            best = sc.size;
            bestN = sc.n;
        }
    }

    if (bestN == 0 || best.dx < kMinEstimateSize || best.dy < kMinEstimateSize) {
        estimatedMediaBox = DefaultMediaBox(engine);
        return;
    }
    estimatedMediaBox = RectF(0, 0, best.dx, best.dy);
}

PageInfo* DisplayModel::GetPageInfo(int pageNo) const {
    if (!pagesInfo || !ValidPageNo(pageNo)) {
        return nullptr;
    }
    return &pagesInfo[pageNo - 1];
}

static DocumentLayoutMargin ToDocumentLayoutMargin(WindowMargin margin) {
    return {margin.top, margin.right, margin.bottom, margin.left};
}

static void CopyDocumentLayoutToPageInfo(const DisplayModel* dm, const DocumentLayout& layout) {
    for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
        PageInfo* pageInfo = dm->GetPageInfo(pageNo);
        const DocumentLayoutPage* page = layout.GetPage(pageNo);
        if (!pageInfo || !page) {
            continue;
        }
        pageInfo->pos = page->pos;
        pageInfo->visibleRatio = page->visibleRatio;
        pageInfo->pageOnScreen = page->pageOnScreen;
        pageInfo->zoomReal = page->zoomReal;
        pageInfo->isShown = page->isShown;
    }
}

// Call this before the first Relayout
void DisplayModel::SetInitialViewSettings(DisplayMode newDisplayMode, int newStartPage, Size viewPort, int screenDPI) {
    totalViewPortSize = viewPort;
    if (screenDPI <= 0) {
        // a non-positive DPI (e.g. from bogus CustomScreenDPI in settings)
        // would make dpiFactor and therefore zoomReal negative
        screenDPI = 96;
    }
    float fileDPI = engine->fileDPI;
    if (!(fileDPI > 0) || !isfinite(fileDPI)) {
        fileDPI = 96.f;
    }
    dpiFactor = (float)screenDPI / fileDPI;
    // pagesInfo isn't built yet, so ValidPageNo() (which reads pageCount from
    // the snapshot) would always say no; ask the engine directly
    if (newStartPage >= 1 && newStartPage <= engine->PageCount()) {
        startPage = newStartPage;
    }

    displayMode = newDisplayMode;
    presDisplayMode = newDisplayMode;
    PageLayout layout = engine->preferredLayout;
    if (DisplayMode::Automatic == displayMode) {
        if (layout.type == PageLayout::Type::Single) {
            displayMode = DisplayMode::Continuous;
            if (layout.nonContinuous) {
                displayMode = DisplayMode::SinglePage;
            }
        } else if (layout.type == PageLayout::Type::Facing) {
            displayMode = DisplayMode::ContinuousFacing;
            if (layout.nonContinuous) {
                displayMode = DisplayMode::Facing;
            }
        } else if (layout.type == PageLayout::Type::Book) {
            displayMode = DisplayMode::ContinuousBookView;
            if (layout.nonContinuous) {
                displayMode = DisplayMode::BookView;
            }
        }
    }
    displayR2L = layout.r2l;
    BuildPagesInfo();
}

// builds the new array off to the side and only swaps it into pagesInfo /
// pageCount under pagesInfoLock, so a concurrent render-thread read via
// PageVisibleNearbyLocked() never sees a freed or half-built array
void DisplayModel::BuildPagesInfo() {
    // read the generation BEFORE the count: a concurrent bump in between can
    // only make this snapshot look older than the engine (forcing another
    // sync later), never newer than the count we're about to read
    int newGeneration = engine->LayoutGeneration();
    int newCount = engine->PageCount();
    PageInfo* newInfo = AllocArray<PageInfo>(newCount);
    auto timeStart = TimeGet();
    defer {
        auto dur = TimeSinceInMs(timeStart);
        logf("DisplayModel::BuildPagesInfo took %.2f ms\n", dur);
    };

    // an EPUB restyle shrinks the page count; Relayout() runs before
    // SetScrollState() and must not ask for a page past the end
    startPage = ClampI(startPage, 1, std::max(newCount, 1));

    int columns = UsesAutomaticColumns() ? kMaxPageColumns : GetLayoutColumns();
    // measuring a page of a comic book / image directory reads the image off
    // disk, so measure them lazily (only what's visible) instead of measuring
    // every page for a continuous layout, which is very slow on network drives
    useLazyMediaBoxes = engine->isImageCollection;
    estimatedMediaBox = DefaultMediaBox(engine);

    bool isCont = IsContinuous(displayMode);
    Vec<u8> noSpreads;
    FacingRow nonContRow{};
    if (!isCont) {
        nonContRow = PageRowAt(startPage, newCount, columns, IsBookView(displayMode), noSpreads);
    }
    for (int pageNo = 1; pageNo <= newCount; pageNo++) {
        PageInfo* pageInfo = &newInfo[pageNo - 1];
        pageInfo->visibleRatio = 0.0;
        // AllocArray() zeroes the memory, so the "not measured yet" size in the
        // PageInfo declaration doesn't apply - set it here
        pageInfo->mediaBox = RectF(0, 0, -1, -1);
        pageInfo->loc = engine->LocationFromPageNo(pageNo);
        bool isShown = isCont || (nonContRow.firstPage <= pageNo && pageNo <= nonContRow.lastPage);
        pageInfo->isShown = isShown;
    }

    PageInfo* oldInfo;
    {
        ScopedMutex scope(&pagesInfoLock);
        oldInfo = pagesInfo;
        pagesInfo = newInfo;
        automaticRowKey = {};
        pageCount = newCount;
        layoutGeneration = newGeneration;
    }
    free(oldInfo);

    if (isCont && useLazyMediaBoxes) {
        // no layout yet, so we don't know what will be visible: measure a few
        // pages from where we start so the estimate for the rest is a real page
        // size rather than A4
        constexpr int kSeedPages = 4;
        for (int pageNo = startPage; pageNo < startPage + kSeedPages && pageNo <= pageCount; pageNo++) {
            PageMediaBox(pageNo);
        }
    }
    // otherwise Relayout() measures the shown pages, on demand in non-continuous mode
}

bool DisplayModel::PageShown(int pageNo) const {
    if (!ValidPageNo(pageNo) || !pagesInfo) {
        return false;
    }
    return pagesInfo[pageNo - 1].isShown;
}

bool DisplayModel::PageVisible(int pageNo) const {
    PageInfo* pageInfo = GetPageInfo(pageNo);
    if (!pageInfo) {
        return false;
    }
    return pageInfo->visibleRatio > 0.0;
}

/* Return true if a page is visible or a page in a row below or above is visible */
bool DisplayModel::PageVisibleNearby(int pageNo) const {
    if (StepsOnePage()) {
        // Rows overlap. The next step can reveal a whole row after a
        // separate cover or a wide page, not just one more page.
        return pageNo >= startPage - 1 && pageNo <= LastPageInRow(std::min(startPage + 1, PageCount()));
    }
    int first = FirstPageInRow(pageNo);
    int last = LastPageInRow(pageNo);
    int prevFirst = first > 1 ? FirstPageInRow(first - 1) : first;
    int nextLast = last < PageCount() ? LastPageInRow(last + 1) : last;
    for (int i = prevFirst; i <= nextLast; i++) {
        if (ValidPageNo(i) && PageVisible(i)) {
            return true;
        }
    }
    return false;
}

// for RenderCache only: takes pagesInfoLock, so a concurrent
// SyncWithEngineLayout() can't free pagesInfo underneath the render thread
bool DisplayModel::PageVisibleNearbyLocked(int pageNo) const {
    ScopedMutex scope(&pagesInfoLock);
    return PageVisibleNearby(pageNo);
}

/* Return true if the first page is fully visible and alone on a line in
   show cover mode (i.e. it's not possible to flip to a previous page) */
bool DisplayModel::FirstBookPageVisible() const {
    if (!IsBookView(GetDisplayMode())) {
        return false;
    }
    return CurrentPageNo() == 1;
}

/* Return true if the last page is fully visible and alone on a line in
   facing or show cover mode (i.e. it's not possible to flip to a next page) */
bool DisplayModel::LastBookPageVisible() const {
    int count = PageCount();
    DisplayMode mode = GetDisplayMode();
    if (IsSingle(mode)) {
        return false;
    }
    if (CurrentPageNo() == count) {
        return true;
    }
    if (GetPageInfo(count)->visibleRatio < 1.0) {
        return false;
    }
    return FirstPageInRow(count) >= count;
}

// ComicBookUI / ImageUI LimitToWindowWidth / LimitToWindowHeight (issue #2197).
static void GetImageLimitToWindowFlags(EngineBase* engine, bool& limitWidth, bool& limitHeight) {
    limitWidth = false;
    limitHeight = false;
    if (!engine || !engine->isImageCollection) {
        return;
    }
    if (engine->kind == kindEngineComicBooks) {
        limitWidth = gSettings->comicBookUI.limitToWindowWidth;
        limitHeight = gSettings->comicBookUI.limitToWindowHeight;
    } else {
        limitWidth = gSettings->imageUI.limitToWindowWidth;
        limitHeight = gSettings->imageUI.limitToWindowHeight;
    }
}

// Fit Content fits the content box on both axes, Fit Visible (Foxit's name)
// fits its width and scrolls, like Fit Width without the page margins
static bool IsVirtualFitZoom(float zoomVirtual) {
    return zoomVirtual == kZoomFitWidth || zoomVirtual == kZoomFitHeight || zoomVirtual == kZoomFitPage ||
           IsFitContentZoom(zoomVirtual) || zoomVirtual == kZoomShrinkToFit || zoomVirtual == kZoomFitByOrientation;
}

// FitWidthPercent (#6497): the part of the window's width Fit Width fills, e.g.
// 0.4 to read in the middle of a wide screen
static float FitWidthFraction(float zoomVirtual) {
    if (!gSettings || (zoomVirtual != kZoomFitWidth && zoomVirtual != kZoomFitVisible)) {
        return 1.0f;
    }
    constexpr int kMinFitWidthPercent = 20;
    constexpr int kMaxFitWidthPercent = 100;
    int percent = limitValue(gSettings->fitWidthPercent, kMinFitWidthPercent, kMaxFitWidthPercent);
    return (float)percent / 100.0f;
}

// Measure a row at unit zoom, or unit page height for comics (#5921).
// Content fit can discard the outer margins only: the inner margins still
// occupy space between the first and last pages.
static SizeF MeasureFitRow(const DisplayModel* dm, int first, int last, float zoom, bool matchHeights) {
    bool stacked = dm->ContentScrollHorizontal();
    bool reverse = dm->GetDisplayR2L();
    float offset = 0;
    RectF bounds;
    for (int j = first; j <= last; j++) {
        int i = reverse ? last - (j - first) : j;
        SizeF size = dm->PageSizeAfterRotation(i);
        if (size.dx <= 0 || size.dy <= 0) {
            continue;
        }
        float scale = matchHeights ? 1.f / size.dy : 1.f;
        RectF box(0, 0, size.dx * scale, size.dy * scale);
        if (IsFitContentZoom(zoom)) {
            PageInfo* pi = dm->GetPageInfo(i);
            EngineBase* engine = dm->GetEngine();
            if (pi->contentBox.IsEmpty()) {
                pi->contentBox = engine->PageContentBox(i);
            }
            RectF media = dm->PageMediaBoxForLayout(i);
            RectF padded = PadContentBox(pi->contentBox, media, ContentFitPadding(zoom));
            if (!padded.IsEmpty()) {
                box = engine->Transform(padded, i, scale, dm->PageRotation(i));
            }
        }
        if (stacked) {
            box.y += offset;
            offset += size.dy * scale;
        } else {
            box.x += offset;
            offset += size.dx * scale;
        }
        bounds = bounds.Union(box);
    }
    return bounds.Size();
}

// Reserve fixed gaps and allow for rounding each page up independently.
static float FitRowScale(float available, float extent, int gaps, int spacing) {
    float usable = available - gaps * (spacing + 1);
    if (usable <= 0 || extent <= 0) {
        return 0;
    }
    float scale = usable / extent;
    return nextafterf(scale, 0.f);
}

// Comics / image collections often have pages of different pixel sizes. In facing
// view a single shared zoom leaves a gap under the shorter page. Match display
// heights across the row instead (issue #5921), like dedicated comic readers.
// Returns <= 0 if not applicable / empty page; otherwise per-page zoom for pageNo.
static float ZoomRealMatchFacingHeights(const DisplayModel* dm, float zoomVirtual, int pageNo) {
    if (!dm || !dm->GetEngine() || !dm->GetEngine()->isImageCollection) {
        return 0;
    }
    DisplayMode mode = dm->GetDisplayMode();
    if (IsSingle(mode)) {
        return 0;
    }

    bool isShrinkToFit = (kZoomShrinkToFit == zoomVirtual);
    if (kZoomFitByOrientation == zoomVirtual) {
        Rect vp = dm->GetViewPort();
        zoomVirtual = (vp.dx > vp.dy) ? kZoomFitWidth : kZoomFitPage;
    }
    if (isShrinkToFit) {
        zoomVirtual = kZoomFitPage;
    }
    if (zoomVirtual != kZoomFitWidth && zoomVirtual != kZoomFitHeight && zoomVirtual != kZoomFitPage &&
        !IsFitContentZoom(zoomVirtual)) {
        return 0;
    }

    int first = dm->StepsOnePage() ? dm->startPage : dm->FirstPageInRow(pageNo);
    int last = dm->LastPageInRow(first);
    SizeF row = MeasureFitRow(dm, first, last, zoomVirtual, true);
    if (row.dx <= 0 || row.dy <= 0) {
        return 0;
    }
    Rect vp = dm->GetViewPort();
    float dx = (float)(vp.dx - dm->windowMargin.left - dm->windowMargin.right);
    float dy = (float)(vp.dy - dm->windowMargin.top - dm->windowMargin.bottom);
    bool stacked = dm->ContentScrollHorizontal();
    int gaps = last - first;
    float targetHFromWidth =
        FitRowScale(dx * FitWidthFraction(zoomVirtual), row.dx, stacked ? 0 : gaps, dm->pageSpacing.dx);
    float targetHFromHeight = FitRowScale(dy, row.dy, stacked ? gaps : 0, dm->pageSpacing.dx);
    float targetH;
    if (kZoomFitWidth == zoomVirtual || kZoomFitVisible == zoomVirtual) {
        targetH = targetHFromWidth;
    } else if (kZoomFitHeight == zoomVirtual) {
        targetH = targetHFromHeight;
    } else {
        // fit page / fit content
        targetH = std::min(targetHFromWidth, targetHFromHeight);
    }
    if (targetH <= 0) {
        return 0;
    }

    SizeF mySz = dm->PageSizeAfterRotation(pageNo);
    if (mySz.dy <= 0) {
        return 0;
    }
    float zoom = targetH / mySz.dy;
    if (isShrinkToFit) {
        zoom = std::min(zoom, 1.0f * dm->dpiFactor);
    }
    return zoom;
}

/* Given a zoom level that can include a "virtual" zoom levels like kZoomFitWidth,
   kZoomFitPage or kZoomFitContent, calculate an absolute zoom level */
float DisplayModel::ZoomRealFromVirtualForPage(float zoomVirtual, int pageNo) const {
    if (kZoomFitByOrientation == zoomVirtual) {
        // pick fit width for a landscape viewport, fit page for portrait, so the
        // most readable zoom is used as the window/screen is rotated (issue #702).
        // Recomputed on every relayout, so it tracks resizes automatically.
        zoomVirtual = (viewPort.dx > viewPort.dy) ? kZoomFitWidth : kZoomFitPage;
    }
    bool isShrinkToFit = (kZoomShrinkToFit == zoomVirtual);
    if (isShrinkToFit) {
        zoomVirtual = kZoomFitPage;
    }
    if (zoomVirtual != kZoomFitWidth && zoomVirtual != kZoomFitHeight && zoomVirtual != kZoomFitPage &&
        !IsFitContentZoom(zoomVirtual)) {
        // Absolute zoom (e.g. 150%). Optionally cap each image/comic page so it
        // never exceeds the window width and/or height — lets single pages stay
        // large while double-page spreads shrink to fit (issue #2197).
        float zoom = zoomVirtual * 0.01f * dpiFactor;
        if (uniformPageWidth) {
            // Keep percentage zoom independent of the viewport while normalizing
            // every page to the width page 1 has at this zoom (issue #5512).
            SizeF reference = PageSizeAfterRotation(1);
            SizeF page = PageSizeAfterRotation(pageNo);
            if (reference.dx > 0 && page.dx > 0) {
                zoom *= reference.dx / page.dx;
            }
        }
        bool limitWidth = false;
        bool limitHeight = false;
        GetImageLimitToWindowFlags(engine, limitWidth, limitHeight);
        if (limitWidth || limitHeight) {
            if (limitWidth && limitHeight) {
                float fit = ZoomRealFromVirtualForPage(kZoomFitPage, pageNo);
                if (fit > 0) {
                    zoom = std::min(zoom, fit);
                }
            } else if (limitWidth) {
                float fit = ZoomRealFromVirtualForPage(kZoomFitWidth, pageNo);
                if (fit > 0) {
                    zoom = std::min(zoom, fit);
                }
            } else {
                float fit = ZoomRealFromVirtualForPage(kZoomFitHeight, pageNo);
                if (fit > 0) {
                    zoom = std::min(zoom, fit);
                }
            }
        }
        return zoom;
    }

    SizeF row;
    int columns = LayoutColumnsForFit();
    int rowGaps = 0;
    bool fitToContent = IsFitContentZoom(zoomVirtual);
    // Paged PDFs share one scale across the visible row. Fit its combined
    // width instead of reserving the widest page's width for every column.
    if (columns > 1 && (fitToContent || !IsContinuous(GetDisplayMode()))) {
        int first = StepsOnePage() ? startPage : FirstPageInRow(pageNo);
        int last = LastPageInRow(first);
        if (fitToContent || last - first + 1 == columns) {
            row = MeasureFitRow(this, first, last, zoomVirtual, false);
            rowGaps = last - first;
            columns = 1;
        }
    }
    if (row.dx <= 0) {
        row = PageSizeAfterRotation(pageNo, fitToContent, ContentFitPadding(zoomVirtual));
        if (columns > 1 && ShouldTreatLandscapeAsSpread() && FirstPageInRow(pageNo) == LastPageInRow(pageNo) &&
            len(spreadFlags) >= pageNo && spreadFlags[pageNo - 1] != 0) {
            columns = 1;
        }
    }

    if (RectF(PointF(), row).IsEmpty()) {
        return 0;
    }

    int areaForPagesDx = viewPort.dx - windowMargin.left - windowMargin.right;
    int areaForPagesDy = viewPort.dy - windowMargin.top - windowMargin.bottom;
    if (areaForPagesDx <= 0 || areaForPagesDy <= 0) {
        return 0;
    }

    float available = (float)areaForPagesDx * FitWidthFraction(zoomVirtual);
    bool stacked = ContentScrollHorizontal();
    float zoomX = FitColumnZoom(available, row.dx, stacked ? 1 : columns, pageSpacing.dx);
    float zoomY = FitColumnZoom((float)areaForPagesDy, row.dy, stacked ? columns : 1, pageSpacing.dx);
    if (rowGaps > 0) {
        if (stacked) {
            zoomY = FitRowScale((float)areaForPagesDy, row.dy, rowGaps, pageSpacing.dx);
        } else {
            zoomX = FitRowScale(available, row.dx, rowGaps, pageSpacing.dx);
        }
    }
    float zoom;
    // NOLINTNEXTLINE(bugprone-branch-clone): distinct fit modes that happen to pick the same axis
    if (kZoomFitWidth == zoomVirtual || kZoomFitVisible == zoomVirtual) {
        zoom = zoomX;
    } else if (kZoomFitHeight == zoomVirtual) { // NOLINT(bugprone-branch-clone)
        zoom = zoomY;                           // issue #1714
    } else if (zoomX < zoomY) {
        zoom = zoomX; // Fit Page / Fit Content: fit both axes
    } else {
        zoom = zoomY;
    }
    if (isShrinkToFit) {
        float maxZoom = 1.0f * dpiFactor;
        zoom = std::min(zoom, maxZoom);
    }
    return zoom;
}

int DisplayModel::FirstVisiblePageNo() const {
    ReportIf(!pagesInfo);
    if (!pagesInfo) {
        return kInvalidPageNo;
    }

    for (int pageNo = 1; pageNo <= PageCount(); ++pageNo) {
        PageInfo* pageInfo = GetPageInfo(pageNo);
        if (pageInfo->visibleRatio > 0.0) {
            return pageNo;
        }
    }

    /* If no pages are visible */
    return kInvalidPageNo;
}

// we consider the most visible page the current one
// (in continuous layout, there's no better criteria)
int DisplayModel::CurrentPageNo() const {
    // Relayout can return before laying out (empty canvas, or fit zoom < 0.01
    // on a tiny viewport). No page is visible then; PageCount() would look like
    // we opened on the last page (issue-1203).
    if (!IsContinuous(GetDisplayMode()) || zoomReal < 0.01f || canvasSize.IsEmpty()) {
        return startPage;
    }

    ReportIf(!pagesInfo);
    if (!pagesInfo) {
        return kInvalidPageNo;
    }
    // determine the most visible page
    int mostVisiblePage = kInvalidPageNo;
    float ratio = 0;

    for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
        PageInfo* pageInfo = GetPageInfo(pageNo);
        if (pageInfo->visibleRatio > ratio) {
            mostVisiblePage = pageNo;
            ratio = pageInfo->visibleRatio;
        }
    }

    /* No page overlaps the viewport at all. That is not only "above the first
       page / below the last one": when one page is much wider than the others
       the canvas is as wide as that page and the narrow ones sit centered in
       it, so scrolled fully left the viewport misses every page horizontally.
       Answering "the last page" there sent a restored view to the end of the
       document (issue #1438), so go by the vertical band the viewport is in,
       which is what "current page" means in continuous mode. */
    if (kInvalidPageNo == mostVisiblePage) {
        mostVisiblePage = PageCount();
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            PageInfo* pageInfo = GetPageInfo(pageNo);
            if (pageInfo && viewPort.y < pageInfo->pos.y + pageInfo->pos.dy) {
                mostVisiblePage = pageNo;
                break;
            }
        }
    }

    return mostVisiblePage;
}

// Keep Fit Width's exact pixel budget when converting to percentage zoom.
// Rounding up on the return trip can cost the last column a pixel per page.
float DisplayModel::ZoomForAutomaticColumns() const {
    float real = GetZoomReal(CurrentPageNo());
    float percent = real * 100 / dpiFactor;
    while (percent * 0.01f * dpiFactor > real) {
        percent = nextafterf(percent, 0.f);
    }
    return percent;
}

// Non-continuous automatic layout: the page to keep on screen when a new zoom or
// window size changes how many pages are in a row. startPage is only the first
// page of the row, so following it would lose the page the user was reading.
int DisplayModel::AutomaticAnchorPage() const {
    if (startPage < automaticAnchorPage && automaticAnchorPage <= LastPageInRow(startPage)) {
        return automaticAnchorPage;
    }
    return startPage;
}

// after a relayout: if the anchor page or the page to scroll to fell out of the
// row, go to the anchor's new row
bool DisplayModel::FollowAutomaticAnchor(int anchorPageNo, ScrollState& ss) {
    if (!ValidPageNo(anchorPageNo)) {
        return false;
    }
    if (PageShown(anchorPageNo) && PageShown(ss.page)) {
        return false;
    }
    ss = ScrollState(anchorPageNo, -1, -1);
    ss.loc = GetPageInfo(anchorPageNo)->loc;
    return true;
}

// Measure in device pixels, including the renderer's per-page rounding.
// A rotated stack fits pages vertically within each row.
void DisplayModel::AutomaticPageWidths(Vec<int>& widths, bool stacked) const {
    bool continuous = IsContinuous(GetDisplayMode());
    bool pdf = EngineMupdfIsPdf(engine);
    VecResize(widths, PageCount());
    for (int p = 1; p <= PageCount(); p++) {
        // Non-continuous GetZoomReal depends on the very rows being built.
        float zoom = continuous ? GetZoomReal(p) : ZoomRealFromVirtualForPage(zoomVirtual, p);
        // PDF page boxes already include intrinsic rotation and user units.
        // At unit scale the view transform only rotates and translates them.
        SizeF size = pdf ? SizeAfterDisplayRotation(PageZoomBox(p).Size(), PageRotation(p)) : PageSizeAfterRotation(p);
        Size px = PagePixelSize(size, zoom > 0 ? zoom : zoomReal);
        widths[p - 1] = stacked ? px.dy : px.dx;
    }
}

void DisplayModel::CalcZoomReal(float newZoomVirtual) {
    ReportIf(!IsValidZoom(newZoomVirtual));
    zoomVirtual = newZoomVirtual;
    int nPages = PageCount();
    bool matchFacingHeights = engine && engine->isImageCollection && !IsSingle(GetDisplayMode()) &&
                              !UsesAutomaticColumns() && IsVirtualFitZoom(newZoomVirtual);

    if (matchFacingHeights) {
        // per-page zoom so facing comic pages share the same display height
        float minZoom = (float)HUGE_VAL;
        for (int pageNo = 1; pageNo <= nPages; pageNo++) {
            PageInfo* pi = GetPageInfo(pageNo);
            if (!pi->isShown) {
                continue;
            }
            float zoom = ZoomRealMatchFacingHeights(this, newZoomVirtual, pageNo);
            if (zoom <= 0) {
                zoom = ZoomRealFromVirtualForPage(newZoomVirtual, pageNo);
            }
            if (zoom < 0.01f) {
                // empty/tiny viewport: LoadDocument Relayouts before the canvas
                // is sized; ReportDebugIf here killed -for-testing (issue-2165)
                continue;
            }
            pi->zoomReal = zoom;
            minZoom = std::min(minZoom, zoom);
        }
        if (minZoom == (float)HUGE_VAL) {
            return;
        }
        zoomReal = minZoom;
    } else if ((kZoomFitWidth == newZoomVirtual) || (kZoomFitHeight == newZoomVirtual) ||
               (kZoomFitPage == newZoomVirtual) || (kZoomShrinkToFit == newZoomVirtual) ||
               (kZoomFitByOrientation == newZoomVirtual)) {
        /* we want the same zoom for all pages, so use the smallest zoom
           across the pages so that the largest page fits. In most documents
           all pages are the same size anyway */
        float minZoom = (float)HUGE_VAL;
        for (int pageNo = 1; pageNo <= nPages; pageNo++) {
            PageInfo* pi = GetPageInfo(pageNo);
            if (pi->isShown) {
                float zoom = ZoomRealFromVirtualForPage(newZoomVirtual, pageNo);
                if (zoom < 0.01f) {
                    continue;
                }
                pi->zoomReal = zoom;
                minZoom = std::min(minZoom, zoom);
            }
        }
        if (minZoom == (float)HUGE_VAL) {
            return;
        }
        zoomReal = minZoom;
    } else if (IsFitContentZoom(newZoomVirtual)) {
        float newZoom = ZoomRealFromVirtualForPage(newZoomVirtual, CurrentPageNo());
        // limit zooming in to 800% on almost empty pages. zoomReal is a percentage
        // premultiplied by dpiFactor (see the absolute zoom below), so the cap has
        // to be too. A bare 8.0f was never 800%: dpiFactor is screenDPI/fileDPI, so
        // for a PDF (72 dpi) it capped at 600% on a normal 96 dpi screen and 400%
        // at 150% scaling
        newZoom = std::min(newZoom, 8.0f * dpiFactor);
        // Zooming in by just a few pixels isn't worth invalidating the render
        // cache (including the prerendered neighbour pages), so incidental
        // relayouts - paging through a document whose content boxes differ
        // slightly - keep the current zoom. An explicit Fit Content request has
        // to be exact, though: the damping is sticky (the next request compares
        // against the zoom it just kept), so without exactFitContent the fit was
        // unreachable - Ctrl+3 left the content a few % short of the window and
        // pressing it again changed nothing. Only visible in the continuous
        // modes: GetZoomReal() recomputes the exact per-page zoom for the others,
        // and Relayout() writes that back over whatever was decided here.
        if (exactFitContent || newZoom < zoomReal || zoomReal / newZoom < 0.95 ||
            zoomReal < ZoomRealFromVirtualForPage(kZoomFitPage, CurrentPageNo())) {
            zoomReal = newZoom;
        }
        if (zoomReal < 0.01f) {
            return;
        }
        for (int pageNo = 1; pageNo <= nPages; pageNo++) {
            PageInfo* pageInfo = GetPageInfo(pageNo);
            pageInfo->zoomReal = zoomReal;
        }
    } else {
        // Absolute zoom. ZoomRealFromVirtualForPage may cap per page when
        // ComicBookUI/ImageUI LimitToWindowWidth/Height is set (issue #2197).
        zoomReal = zoomVirtual * 0.01f * dpiFactor;
        ReportIf(zoomReal < 0.01f);
        float minZoom = zoomReal;
        for (int pageNo = 1; pageNo <= nPages; pageNo++) {
            PageInfo* pageInfo = GetPageInfo(pageNo);
            float z = ZoomRealFromVirtualForPage(zoomVirtual, pageNo);
            pageInfo->zoomReal = z;
            if (z > 0 && z < minZoom) {
                minZoom = z;
            }
        }
        zoomReal = minZoom;
    }
    if (UsesAutomaticColumns()) {
        BuildPageRows();
    }
}

// A viewport narrower than the window margins (squeezed or DPI-changed window)
// has no fit zoom; keep the zoom the pages were last laid out with.
// Tile bitmaps on a scaled framebuffer (macOS backing scale, wasm device
// pixel ratio). Layout, hit testing and the zoom label stay on GetZoomReal.
float DisplayModel::GetRenderZoom(int pageNo) const {
    float zoom = GetZoomReal(pageNo);
    float scale = renderScale;
    if (!(scale > 0)) {
        scale = 1;
    }
    return zoom * scale;
}

float DisplayModel::GetZoomReal(int pageNo) const {
    float zoom = ComputeZoomReal(pageNo);
    if (zoom > 0) {
        return zoom;
    }
    PageInfo* pageInfo = GetPageInfo(pageNo);
    if (!pageInfo || pageInfo->zoomReal <= 0) {
        return zoom;
    }
    return pageInfo->zoomReal;
}

float DisplayModel::ComputeZoomReal(int pageNo) const {
    DisplayMode mode = GetDisplayMode();
    if (IsContinuous(mode)) {
        PageInfo* pageInfo = GetPageInfo(pageNo);
        if (!pageInfo) {
            return ZoomRealFromVirtualForPage(zoomVirtual, pageNo);
        }
        return pageInfo->zoomReal;
    }
    if (IsSingle(mode)) {
        return ZoomRealFromVirtualForPage(zoomVirtual, pageNo);
    }
    if (uniformPageWidth && zoomVirtual > 0) {
        return ZoomRealFromVirtualForPage(zoomVirtual, pageNo);
    }
    // facing / book: comics match heights per page (issue #5921); PDFs keep a
    // uniform zoom so all pages in the row share the same scale
    if (engine && engine->isImageCollection && !UsesAutomaticColumns() && IsVirtualFitZoom(zoomVirtual)) {
        float zoom = ZoomRealMatchFacingHeights(this, zoomVirtual, pageNo);
        if (zoom > 0) {
            return zoom;
        }
    }
    int first = StepsOnePage() ? startPage : FirstPageInRow(pageNo);
    int last = LastPageInRow(first);
    // The full fixed row was measured together, so its fit is the same
    // for every page. Avoid measuring it again for each column.
    if (!UsesAutomaticColumns() && IsVirtualFitZoom(zoomVirtual) && last - first + 1 == GetLayoutColumns()) {
        return ZoomRealFromVirtualForPage(zoomVirtual, first);
    }
    float minZoom = (float)HUGE_VAL;
    for (int page = first; page <= last; page++) {
        float zoom = ZoomRealFromVirtualForPage(zoomVirtual, page);
        if (zoom > 0 && zoom < minZoom) {
            minZoom = zoom;
        }
    }
    return minZoom == (float)HUGE_VAL ? 0 : minZoom;
}

// scrollY is how far the content-start edge has moved into the window.
// Rotate Right (90) and a half turn read toward decreasing canvas coordinates.
static void PlaceContentScroll(DisplayModel* dm, PageInfo* pi, int scrollY) {
    int rot = NormalizeRotation(dm->GetRotation());
    if (rot == 90) {
        dm->viewPort.x = pi->pos.x + pi->pos.dx + dm->windowMargin.left - dm->viewPort.dx - scrollY;
        return;
    }
    if (rot == 270) {
        dm->viewPort.x = pi->pos.x - dm->windowMargin.left + scrollY;
        return;
    }
    if (rot == 180) {
        dm->viewPort.y = pi->pos.y + pi->pos.dy + dm->windowMargin.top - dm->viewPort.dy - scrollY;
    }
}

static int ContentScrollOffset(DisplayModel* dm, PageInfo* pi) {
    int rot = NormalizeRotation(dm->GetRotation());
    if (rot == 90) {
        return pi->pos.x + pi->pos.dx + dm->windowMargin.left - dm->viewPort.dx - dm->viewPort.x;
    }
    if (rot == 270) {
        return dm->viewPort.x - (pi->pos.x - dm->windowMargin.left);
    }
    if (rot == 180) {
        return pi->pos.y + pi->pos.dy + dm->windowMargin.top - dm->viewPort.dy - dm->viewPort.y;
    }
    return dm->viewPort.y - pi->pos.y + dm->windowMargin.top;
}

// The other axis stays put unless the page is completely off it.
static void SnapCrossAxis(DisplayModel* dm, PageInfo* pi) {
    int rot = NormalizeRotation(dm->GetRotation());
    if (rot == 90 || rot == 270) {
        if (dm->viewPort.y + dm->viewPort.dy <= pi->pos.y || dm->viewPort.y >= pi->pos.y + pi->pos.dy) {
            dm->viewPort.y = std::max(0, pi->pos.y - dm->windowMargin.top);
        }
        return;
    }
    if (rot == 180) {
        if (dm->viewPort.x + dm->viewPort.dx <= pi->pos.x || dm->viewPort.x >= pi->pos.x + pi->pos.dx) {
            dm->viewPort.x = std::max(0, pi->pos.x - dm->windowMargin.left);
        }
    }
}

// Viewport larger than windowMargin, so a fit zoom can be computed.
bool DisplayModel::ViewportReadyForRelayout() const {
    int dx = totalViewPortSize.dx;
    int dy = totalViewPortSize.dy;
    if (dx <= windowMargin.left + windowMargin.right) {
        return false;
    }
    return dy > windowMargin.top + windowMargin.bottom;
}

/* Given zoom and rotation, calculate the position of each page on a
   large sheet that is continuous view. Needs to be recalculated when:
     * zoom changes
     * rotation changes
     * switching between display modes
     * navigating to another page in non-continuous mode */
void DisplayModel::Relayout(float newZoomVirtual, int newRotation) {
    ReportIf(!pagesInfo);
    if (!pagesInfo) {
        return;
    }

    rotation = NormalizeRotation(newRotation);
    zoomVirtual = newZoomVirtual;
    BuildPageRows();

    bool needHScroll = false;
    bool needVScroll = false;
    viewPort = Rect(viewPort.TL(), totalViewPortSize);
    // Fit zoom is viewport minus windowMargin. LoadDocument Relayouts before
    // the canvas is sized (and WM_SIZE during RelayoutFrame can be 0x0). Mark
    // pendingRelayout so RelayoutFrame / UpdateCanvasSize finishes once the
    // canvas has settled, instead of leaving zoomReal < 0.01 and no page visible.
    if (!ViewportReadyForRelayout()) {
        pendingRelayout = true;
        return;
    }

    // Shown pages are the screen in non-continuous modes. Measure them before
    // computing fit zoom so an estimated comic page size cannot make it jump.
    if (useLazyMediaBoxes && !IsContinuous(displayMode)) {
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            if (!PageShown(pageNo)) {
                continue;
            }
            PageInfo* pageInfo = GetPageInfo(pageNo);
            if (pageInfo && !IsMediaBoxKnown(pageInfo->mediaBox)) {
                PageMediaBox(pageNo);
            }
        }
        BuildPageRows();
    }
    bool hideScrollbars = ScrollbarsAreHidden();
    bool useOverlayScrollbar = ScrollbarsUseOverlay();

    // the size to lay out pages we haven't measured yet with; must be picked
    // before CalcZoomReal(), which already asks for page sizes
    UpdateEstimatedMediaBox();

    // zoomReal is still unset on the first successful layout. CalcZoomReal
    // overwrites it inside the loop, so this has to be captured first.
    bool openingLayout = zoomReal < 0.01f;

    // A scrollbar can change how many automatic columns fit. Each pass starts
    // from the same page, not from the row the previous pass picked for it.
    int wantedPage = HasAutomaticRows() && !StepsOnePage() ? AutomaticAnchorPage() : startPage;

    DocumentLayout layout;
    for (;;) {
        float currZoomReal = zoomReal;
        CalcZoomReal(newZoomVirtual);
        // CalcZoomReal returns without setting zoomReal when every page's fit
        // zoom is < 0.01 (viewport barely larger than windowMargin). Applying
        // that empty layout made CurrentPageNo() report PageCount().
        if (zoomReal < 0.01f) {
            pendingRelayout = true;
            return;
        }
        pendingRelayout = false;
        if (!IsContinuous(displayMode)) {
            // the row can change with an automatic column count (zoom / resize)
            // or as lazy comic/image pages are measured, so keep isShown synced
            // with the final row boundaries before populating DocumentLayout
            constexpr int kMaxMeasureTries = 2 * kMaxPageColumns;
            for (int tries = 0; tries <= kMaxMeasureTries; tries++) {
                int rowFirst = FirstPageInRow(wantedPage);
                int rowLast = LastPageInRow(rowFirst);
                startPage = rowFirst;
                bool measured = false;
                for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
                    PageInfo* pi = GetPageInfo(pageNo);
                    bool isShown = pageNo >= rowFirst && pageNo <= rowLast;
                    if (pi->isShown != isShown) {
                        pi->isShown = isShown;
                        pi->visibleRatio = 0;
                    }
                    if (isShown && !IsMediaBoxKnown(pi->mediaBox)) {
                        PageMediaBox(pageNo);
                        measured = true;
                    }
                }
                if (!measured || tries == kMaxMeasureTries) {
                    break;
                }
                CalcZoomReal(newZoomVirtual);
                BuildPageRows();
            }
        }

        int newViewPortOffsetX = 0;
        if (0 != currZoomReal && kInvalidZoom != currZoomReal) {
            newViewPortOffsetX = (int)((float)viewPort.x * zoomReal / currZoomReal);
        }
        viewPort.x = newViewPortOffsetX;

        layout.Reset(PageCount());
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            PageInfo* pi = GetPageInfo(pageNo);
            pi->usedEstimatedMediaBox = false;
            DocumentLayoutPage* layoutPage = layout.GetPage(pageNo);
            if (!layoutPage || !PageShown(pageNo)) {
                continue;
            }
            layoutPage->mediaBox = PageMediaBoxForLayout(pageNo);
            // remember that this page's position is only a guess, so that
            // EnsureMediaBoxesForVisiblePages() fixes it up once it's on screen
            pi->usedEstimatedMediaBox = !IsMediaBoxKnown(pi->mediaBox);
            layoutPage->zoomReal = GetZoomReal(pageNo);
            layoutPage->rotation = PageRotation(pageNo);
        }

        DocumentLayoutParams params;
        params.displayMode = displayMode;
        params.startPage = startPage;
        params.viewPortSize = viewPort.Size();
        params.viewPortOffset = viewPort.TL();
        params.zoomVirtual = zoomVirtual;
        params.dpiFactor = dpiFactor;
        params.rotation = rotation;
        params.displayR2L = displayR2L;
        params.usePageZooms = true;
        params.windowMargin = ToDocumentLayoutMargin(windowMargin);
        params.pageSpacing = pageSpacing;
        params.columns = GetLayoutColumns();
        params.fitEachRow = !IsSingle(displayMode) && (IsFitContentZoom(zoomVirtual) ||
                                                       (engine->isImageCollection && IsVirtualFitZoom(zoomVirtual)));
        params.paddingAfterLastPage = gSettings->paddingAfterLastPage;
        params.scrollFollowsRotation = gSettings->continuousScrollFollowsRotation;
        params.freePan = freePan && !inPresentation;
        params.landscapeAsSpread = ShouldTreatLandscapeAsSpread();
        params.stepOnePage = StepsOnePage();
        if (UsesAutomaticColumns() && HasPageRows()) {
            params.automaticRowEnds = rowLast;
        } else if (params.landscapeAsSpread && HasPageRows()) {
            params.spreadFlags = spreadFlags;
        }
        layout.Relayout(params);

        // The native page scrollbar takes up space even when the page fits.
        bool wantVScroll = UsesPageScrollbar() || layout.canvasSize.dy > layout.viewPort.dy;
        if (!hideScrollbars && !useOverlayScrollbar && !needVScroll && wantVScroll) {
            needVScroll = true;
            viewPort = layout.viewPort;
            viewPort.dx -= DpiGetSystemMetrics(SM_CXVSCROLL, uiDpi);
            continue;
        }
        if (!hideScrollbars && !useOverlayScrollbar && !needHScroll && layout.canvasSize.dx > layout.viewPort.dx) {
            needHScroll = true;
            viewPort = layout.viewPort;
            viewPort.dy -= DpiGetSystemMetrics(SM_CYHSCROLL, uiDpi);
            continue;
        }
        break;
    }

    viewPort = layout.viewPort;
    canvasSize = layout.canvasSize;
    zoomReal = layout.zoomReal;
    CopyDocumentLayoutToPageInfo(this, layout);

    // Page 1 of a rotated stack does not start at the canvas origin.
    if (openingLayout && ScrollFollowsRotation()) {
        int pageNo = ValidPageNo(startPage) ? startPage : 1;
        PageInfo* pi = GetPageInfo(pageNo);
        if (pi && pi->pos.dx > 0 && pi->pos.dy > 0) {
            PlaceContentScroll(this, pi, 0);
            SnapCrossAxis(this, pi);
            Size slack = PanSlack();
            viewPort.x = limitValue(viewPort.x, slack.dx, canvasSize.dx - viewPort.dx - slack.dx);
            viewPort.y = limitValue(viewPort.y, slack.dy, canvasSize.dy - viewPort.dy - slack.dy);
            RecalcVisibleParts();
        }
    }
}

// Re-do the layout after page sizes changed, keeping the user looking at the
// same place: pages before the first visible one may have grown or shrunk, so
// the scroll position has to move with it.
void DisplayModel::RelayoutKeepingView() {
    if (AtExactScroll()) {
        Relayout(zoomVirtual, rotation);
        SetScrollState(exactScroll, exactScrollPan);
        return;
    }

    int anchorPageNo = FirstVisiblePageNo();
    if (!ValidPageNo(anchorPageNo)) {
        anchorPageNo = CurrentPageNo();
    }
    bool horiz = ContentScrollHorizontal();
    int anchor = 0;
    if (ValidPageNo(anchorPageNo)) {
        PageInfo* pi = GetPageInfo(anchorPageNo);
        anchor = horiz ? viewPort.x - pi->pos.x : viewPort.y - pi->pos.y;
    }

    Relayout(zoomVirtual, rotation);

    if (ValidPageNo(anchorPageNo)) {
        PageInfo* pi = GetPageInfo(anchorPageNo);
        if (horiz) {
            int newX = pi->pos.x + anchor;
            viewPort.x = limitValue(newX, 0, std::max(0, canvasSize.dx - viewPort.dx));
        } else {
            int newY = pi->pos.y + anchor;
            viewPort.y = limitValue(newY, 0, std::max(0, canvasSize.dy - viewPort.dy));
        }
    }
    viewPort.x = limitValue(viewPort.x, 0, std::max(0, canvasSize.dx - viewPort.dx));
    RecalcVisibleParts();
    RenderVisibleParts();
    cb->UpdateScrollbars(this, canvasSize);
    RepaintDisplay();
}

void (*gShowLazyLayoutNotifFn)(DisplayModel* dm, Str msg) = nullptr;

static void NotifyMediaBoxRelayout(DisplayModel* dm, Str msg) {
    if (!gIsDebugBuild || !gShowLazyLayoutNotifFn) {
        return;
    }
    gShowLazyLayoutNotifFn(dm, msg);
}

// Pages laid out with the estimated media box (see PageMediaBoxForLayout) are
// only a guess. Once such a page becomes visible we need its real size, so
// measure the newly visible ones and lay out again with the truth.
// Keyed off usedEstimatedMediaBox rather than "is it measured", because a page
// can get measured by something else (e.g. rendering it) without the layout,
// which is what's stale here, having been redone.
// Returns true if we re-laid out.
bool DisplayModel::EnsureMediaBoxesForVisiblePages() {
    if (!useLazyMediaBoxes || !pagesInfo || inMediaBoxUpdate) {
        return false;
    }
    inMediaBoxUpdate = true;
    defer {
        inMediaBoxUpdate = false;
    };

    int nMeasured = 0;
    // what we measured, as "12 (1200x1800), 13 (1600x1000)". Only so many fit
    // in a notification, the rest are counted
    constexpr int kMaxListed = 4;
    TempStr measured = StrL("");
    int nListed = 0;

    // a relayout can scroll further un-measured pages into view; bounded so
    // that a document of very small pages can't spin here
    constexpr int kMaxRelayouts = 4;
    for (int i = 0; i < kMaxRelayouts; i++) {
        int nInPass = 0;
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            PageInfo* pi = GetPageInfo(pageNo);
            if (pi->visibleRatio <= 0 || !pi->usedEstimatedMediaBox) {
                continue;
            }
            PageMediaBox(pageNo);
            nInPass++;
            if (nListed < kMaxListed) {
                // pi->mediaBox, not PageMediaBox()'s result: for a page we
                // failed to measure that returns nothing, while mediaBox holds
                // the default box we laid it out with
                SizeF size = pi->mediaBox.Size();
                Str sep = nListed > 0 ? StrL(", ") : StrL("");
                measured = fmt("%s%s%d (%dx%d)", measured, sep, pageNo, (int)size.dx, (int)size.dy);
                nListed++;
            }
        }
        if (nInPass == 0) {
            break;
        }
        nMeasured += nInPass;
        RelayoutKeepingView();
    }
    if (nMeasured == 0) {
        return false;
    }

    Str pageWord = nMeasured == 1 ? StrL("page") : StrL("pages");
    TempStr msg = fmt("re-layout: measured %s %s", pageWord, measured);
    if (nMeasured > nListed) {
        msg = fmt("%s and %d more", msg, nMeasured - nListed);
    }
    logf("%s\n", msg);
    NotifyMediaBoxRelayout(this, msg);
    return true;
}

// Measure before rendering: a bitmap rendered for the estimated box keeps
// matching the cache after the page is measured, and paints stretched (#6225).
void DisplayModel::EnsureMediaBoxForRender(int pageNo) {
    PageInfo* pi = GetPageInfo(pageNo);
    if (!useLazyMediaBoxes || !pi || IsMediaBoxKnown(pi->mediaBox)) {
        return;
    }
    PageMediaBox(pageNo);
}

bool DisplayModel::EnsureTrimEmptyMarginsForVisiblePages() {
    if (!trimEmptyMargins || !pagesInfo || inTrimMarginsUpdate) {
        return false;
    }
    inTrimMarginsUpdate = true;
    defer {
        inTrimMarginsUpdate = false;
    };

    bool anyTrimmed = false;
    constexpr int kMaxRelayouts = 4;
    for (int i = 0; i < kMaxRelayouts; i++) {
        int nInPass = 0;
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            PageInfo* pi = GetPageInfo(pageNo);
            if (!pi || pi->visibleRatio <= 0 || pi->contentBoxCalculated) {
                continue;
            }
            pi->contentBoxCalculated = true;
            RectF cbox = engine->PageContentBox(pageNo);
            if (cbox.IsEmpty() || cbox.dx < 10 || cbox.dy < 10) {
                cbox = PageMediaBox(pageNo);
            }
            pi->contentBox = cbox;
            if (cbox != PageMediaBox(pageNo)) {
                nInPass++;
                anyTrimmed = true;
            }
        }
        if (nInPass == 0) {
            break;
        }
        if (cb) {
            cb->CleanUp(this);
        }
        RelayoutKeepingView();
    }
    return anyTrimmed;
}

void DisplayModel::ChangeStartPage(int newStartPage) {
    ReportIf(!ValidPageNo(newStartPage));
    ReportIf(IsContinuous(GetDisplayMode()));

    int first = FirstPageInRow(newStartPage);
    int last = LastPageInRow(newStartPage);
    if (startPage == newStartPage) {
        bool same = true;
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            bool isShown = pageNo >= first && pageNo <= last;
            if (pagesInfo[pageNo - 1].isShown != isShown) {
                same = false;
                break;
            }
        }
        if (same) {
            return;
        }
    }

    startPage = newStartPage;
    for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
        bool isShown = pageNo >= first && pageNo <= last;
        pagesInfo[pageNo - 1].isShown = isShown;
        PageInfo* pageInfo = GetPageInfo(pageNo);
        pageInfo->visibleRatio = 0.0;
    }
    Relayout(zoomVirtual, rotation);
}

/* Given positions of each page in a large sheet that is continuous view and
   coordinates of a current view into that large sheet, calculate which
   parts of each page is visible on the screen.
   Needs to be recalucated after scrolling the view. */
void DisplayModel::RecalcVisibleParts() const {
    ReportIf(!pagesInfo);
    if (!pagesInfo) {
        return;
    }

    int count = PageCount();
    for (int pageNo = 1; pageNo <= count; ++pageNo) {
        PageInfo* pageInfo = GetPageInfo(pageNo);
        if (!pageInfo) {
            continue;
        }
        Rect pageRect = pageInfo->pos;
        Rect visiblePart = pageRect.Intersect(viewPort);
        pageInfo->visibleRatio = 0;
        if (!visiblePart.IsEmpty() && !pageRect.IsEmpty()) {
            pageInfo->visibleRatio =
                1.0f * (float)visiblePart.dx * (float)visiblePart.dy / ((float)pageRect.dx * (float)pageRect.dy);
        }
        pageInfo->pageOnScreen = pageRect;
        pageInfo->pageOnScreen.Offset(-viewPort.x, -viewPort.y);
    }
}

int DisplayModel::GetPageNoByPoint(Point pt) {
    // no reasonable answer possible, if zoom hasn't been set yet
    if (zoomReal <= 0) {
        return -1;
    }

    for (int pageNo = 1; pageNo <= PageCount(); ++pageNo) {
        if (!pagesInfo[pageNo - 1].isShown) {
            continue;
        }
        PageInfo* pageInfo = GetPageInfo(pageNo);

        if (pageInfo->pageOnScreen.Contains(pt)) {
            return pageNo;
        }
    }

    return -1;
}

int DisplayModel::GetPageNextToPoint(Point pt) const {
    if (zoomReal <= 0) {
        return startPage;
    }

    unsigned int maxDist = UINT_MAX;
    int closest = startPage;

    for (int pageNo = 1; pageNo <= PageCount(); ++pageNo) {
        if (!pagesInfo[pageNo - 1].isShown) {
            continue;
        }
        PageInfo* pageInfo = GetPageInfo(pageNo);

        if (pageInfo->pageOnScreen.Contains(pt)) {
            return pageNo;
        }

        Rect r = pageInfo->pageOnScreen;
        unsigned int dist = distSq(pt.x - r.x - (r.dx / 2), pt.y - r.y - (r.dy / 2));
        if (dist < maxDist) {
            closest = pageNo;
            maxDist = dist;
        }
    }

    return closest;
}

// Relayout() only sets zoomReal for shown pages, so in non-continuous modes the
// other pages have 0 (issue #2014); compute their zoom for the current mode
static float getZoomSafe(DisplayModel* dm, int pageNo, const PageInfo* pageInfo) {
    float zoom = pageInfo->zoomReal;
    if (zoom > 0) {
        return zoom;
    }
    zoom = dm->GetZoomReal(pageNo);
    if (zoom > 0) {
        return zoom;
    }
    // empty viewport (before the canvas is sized)
    if (dm->zoomReal > 0) {
        return dm->zoomReal;
    }

    // zoomVirtual is a percent
    if (dm->zoomVirtual > 0) {
        return dm->zoomVirtual * 0.01f * dm->dpiFactor;
    }
    // hail mary, return 100%
    return 1.f;
}

Point DisplayModel::CvtToScreen(int pageNo, PointF pt) {
    PageInfo* pageInfo = GetPageInfo(pageNo);
    if (!pageInfo) {
        Str isValid = ValidPageNo(pageNo) ? StrL("yes") : StrL("no");
        logf("DisplayModel::CvtToScreen: GetPageInfo(%d) failed, is valid page: %s\n", pageNo, isValid);
        ReportIf(!pageInfo);
        return {};
    }

    float zoom = getZoomSafe(this, pageNo, pageInfo);

    PointF p = engine->Transform(pt, pageNo, zoom, PageRotation(pageNo));
    RectF pageBox = PageMediaBoxForLayout(pageNo);
    PointF origin = engine->Transform(pageBox, pageNo, zoom, PageRotation(pageNo)).TL();
    p.x -= origin.x;
    p.y -= origin.y;
    // don't add the full 0.5 for rounding to account for precision errors
    Rect r = pageInfo->pageOnScreen;
    if (mirror) {
        p.x = (float)r.dx - p.x;
    }
    p.x += 0.499f + (float)r.x;
    p.y += 0.499f + (float)r.y;

    return ToPoint(p);
}

Rect DisplayModel::CvtToScreen(int pageNo, RectF r) {
    Point TL = CvtToScreen(pageNo, r.TL());
    Point BR = CvtToScreen(pageNo, r.BR());
    return Rect::FromXY(TL, BR);
}

PointF DisplayModel::CvtFromScreen(Point pt, int pageNo) {
    if (!ValidPageNo(pageNo)) {
        pageNo = GetPageNextToPoint(pt);
    }

    const PageInfo* pageInfo = GetPageInfo(pageNo);
    ReportIf(!pageInfo);
    if (!pageInfo) {
        return {};
    }

    float zoom = getZoomSafe(this, pageNo, pageInfo);
    // don't add the full 0.5 for rounding to account for precision errors
    Rect r = pageInfo->pageOnScreen;
    PointF p = PointF((float)pt.x - 0.499f - (float)r.x, (float)pt.y - 0.499f - (float)r.y);
    if (mirror) {
        p.x = (float)r.dx - p.x;
    }
    RectF pageBox = PageMediaBoxForLayout(pageNo);
    PointF origin = engine->Transform(pageBox, pageNo, zoom, PageRotation(pageNo)).TL();
    p.x += origin.x;
    p.y += origin.y;

    return engine->Transform(p, pageNo, zoom, PageRotation(pageNo), true);
}

RectF DisplayModel::CvtFromScreen(Rect r, int pageNo) {
    if (!ValidPageNo(pageNo)) {
        pageNo = GetPageNextToPoint(r.TL());
    }

    PointF TL = CvtFromScreen(r.TL(), pageNo);
    PointF BR = CvtFromScreen(r.BR(), pageNo);
    return RectF::FromXY(TL, BR);
}

static int VisiblePageAt(DisplayModel* dm, Point pt) {
    dm->SyncWithEngineLayout();
    int pageNo = dm->GetPageNoByPoint(pt);
    if (!dm->ValidPageNo(pageNo) || !Rect(Point(), dm->GetViewPort().Size()).Contains(pt)) {
        return kInvalidPageNo;
    }
    return pageNo;
}

// Given position 'x'/'y' in the draw area, returns a structure describing
// a link or nullptr if there is no link at this position.
// don't delete the result
IPageElement* DisplayModel::GetElementAtPos(Point pt, int* pageNoOut) {
    int pageNo = VisiblePageAt(this, pt);
    if (!ValidPageNo(pageNo)) {
        return nullptr;
    }
    if (pageNoOut) {
        *pageNoOut = pageNo;
    }
    PointF pos = CvtFromScreen(pt, pageNo);
    return engine->GetElementAtPos(pageNo, pos);
}

Annotation* DisplayModel::GetAnnotationAtPos(Point pt, Annotation* annot) {
    if (AnnotationsAreDisabled()) {
        return nullptr;
    }
    int pageNo = VisiblePageAt(this, pt);
    if (!ValidPageNo(pageNo)) {
        return nullptr;
    }

    // hit the drawn mark, not just the bounds: thin lines are sub-pixel when zoomed out
    PointF pos = CvtFromScreen(pt, pageNo);
    float zoom = getZoomSafe(this, pageNo, GetPageInfo(pageNo));
    float padding = (float)kAnnotMarkPadding / zoom;
    return EngineGetAnnotationAtPos(engine, pageNo, pos, padding, annot);
}

// form fields (widgets) are hit-tested separately from annotations
Annotation* DisplayModel::GetWidgetAtPos(Point pt) {
    if (AnnotationsAreDisabled()) {
        return nullptr;
    }
    int pageNo = VisiblePageAt(this, pt);
    if (!ValidPageNo(pageNo)) {
        return nullptr;
    }
    PointF pos = CvtFromScreen(pt, pageNo);
    return EngineGetWidgetAtPos(engine, pageNo, pos);
}

// note: returns false for pages that haven't been rendered yet
bool DisplayModel::IsOverText(Point pt) {
    int pageNo = GetPageNoByPoint(pt);
    if (!ValidPageNo(pageNo)) {
        return false;
    }
    // only return visible elements (for cursor interaction)
    if (!Rect(Point(), viewPort.Size()).Contains(pt)) {
        return false;
    }
    if (!engine->HasTextForPage(pageNo)) {
        return false;
    }

    PointF pos = CvtFromScreen(pt, pageNo);
    return textSelection->IsOverGlyph(pageNo, pos.x, pos.y);
}

void DisplayModel::RenderVisibleParts() {
    int firstVisiblePage = 0;
    int lastVisiblePage = 0;

    for (int pageNo = 1; pageNo <= PageCount(); ++pageNo) {
        PageInfo* pageInfo = GetPageInfo(pageNo);
        if (pageInfo->visibleRatio > 0.0) {
            ReportIf(!pagesInfo[pageNo - 1].isShown);
            if (0 == firstVisiblePage) {
                firstVisiblePage = pageNo;
            }
            lastVisiblePage = pageNo;
        }
    }
    // no page is visible if e.g. the window is resized
    // vertically until only the title bar remains visible
    if (0 == firstVisiblePage) {
        return;
    }

    // rendering happens LIFO except if the queue is currently
    // empty, so request the visible pages first and last to
    // make sure they're rendered before the predicted pages
    for (int pageNo = firstVisiblePage; pageNo <= lastVisiblePage; pageNo++) {
        cb->RequestRendering(this, pageNo);
    }

    if (gPredictiveRender) {
        // build a chain of pages to prerender (most likely next page first),
        // then render them one at a time so they don't flood the queue.
        // The chain is anchored to lastVisiblePage and stops once it scrolls
        // out of view (see RenderCache::RequestPredictiveRendering).
        static_assert(kMaxPredictiveRequests >= 2 * kMaxPageColumns);
        int pred[kMaxPredictiveRequests];
        int nPred = 0;
        // A clipped page at either edge still belongs to the current row.
        // Step One Page advances the row start by one, so only request the
        // new pages entering the overlapping row.
        bool step = StepsOnePage();
        int first = step ? startPage : FirstPageInRow(firstVisiblePage);
        int last = LastPageInRow(step ? startPage : lastVisiblePage);
        if (last < PageCount()) {
            int nextLast = LastPageInRow(step ? first + 1 : last + 1);
            for (int p = last + 1; p <= nextLast; p++) {
                pred[nPred++] = p;
            }
        }
        if (first > 1) {
            int prevFirst = step ? first - 1 : FirstPageInRow(first - 1);
            for (int p = first - 1; p >= prevFirst; p--) {
                pred[nPred++] = p;
            }
        }
        if (nPred > 0) {
            cb->RequestPredictiveRendering(this, lastVisiblePage, pred, nPred);
        }
    }

    // re-request the visible pages again so:
    // * they get picked first by rendering thread
    // * if queue fills up, the invisible pages from predictive rendering
    //   wont be rendered
    for (int pageNo = lastVisiblePage; pageNo >= firstVisiblePage; pageNo--) {
        cb->RequestRendering(this, pageNo);
    }
}

void DisplayModel::SetViewPortSize(Size newViewPortSize) {
    // restoring scroll below toggles scrollbars, which re-enters via WM_SIZE with
    // the same size; that call would remember the mid-restore position (#6405)
    if (inSetViewPortSize && newViewPortSize == totalViewPortSize) {
        return;
    }
    bool wasInSetViewPortSize = inSetViewPortSize;
    inSetViewPortSize = true;
    defer {
        inSetViewPortSize = wasInSetViewPortSize;
    };
    ScrollState ss;

    bool hadLayout = zoomReal >= 0.01f;
    bool atExact = false;
    if (hadLayout) {
        ss = GetScrollState();
        atExact = AtExactScroll();
    }
    int anchorPageNo = hadLayout && HasAutomaticRows() ? AutomaticAnchorPage() : 0;

    totalViewPortSize = newViewPortSize;
    // during document swap in ReplaceDocumentInCurrentTab a WM_PAINT can
    // arrive before a valid zoom is set; relayout would corrupt the state
    if (!IsValidZoom(zoomVirtual)) {
        cb->UpdateScrollbars(this, canvasSize);
        return;
    }
    Relayout(zoomVirtual, rotation);
    if (pendingRelayout) {
        return;
    }
    if (anchorPageNo > 0 && FollowAutomaticAnchor(anchorPageNo, ss)) {
        atExact = false;
    }

    if (hasPendingScroll) {
        hasPendingScroll = false;
        SetScrollState(pendingScroll);
    } else if (hadLayout) {
        // when fitting to content, let GoToPage do the necessary scrolling
        if (IsFitContentZoom(zoomVirtual)) {
            GoToPage(ss.page, 0);
        } else if (atExact) {
            SetScrollState(exactScroll, exactScrollPan);
        } else {
            SetScrollState(ss);
        }
        if (anchorPageNo > 0) {
            automaticAnchorPage = anchorPageNo;
        }
    } else {
        RecalcVisibleParts();
        EnsureMediaBoxesForVisiblePages();
        EnsureTrimEmptyMarginsForVisiblePages();
        RenderVisibleParts();
        cb->UpdateScrollbars(this, canvasSize);
    }
}

RectF DisplayModel::GetContentBox(int pageNo, float pad) const {
    RectF cbox{};
    // we cache the contentBox
    PageInfo* pageInfo = GetPageInfo(pageNo);
    if (!pageInfo) {
        return cbox;
    }
    if (pageInfo->contentBox.IsEmpty()) {
        pageInfo->contentBox = engine->PageContentBox(pageNo);
    }
    cbox = PadContentBox(pageInfo->contentBox, PageMediaBoxForLayout(pageNo), pad);
    float zoom = pageInfo->zoomReal > 0 ? pageInfo->zoomReal : GetZoomReal(pageNo);
    if (zoom <= 0) {
        zoom = zoomReal;
    }
    return engine->Transform(cbox, pageNo, zoom, PageRotation(pageNo));
}

/* get the (screen) coordinates of the point where a page's actual
   content begins (relative to the page's top left corner) */
Point DisplayModel::GetContentStart(int pageNo) const {
    RectF contentBox = GetContentBox(pageNo, ContentFitPadding(zoomVirtual));
    if (contentBox.IsEmpty()) {
        return {0, 0};
    }
    return ToPoint(contentBox.TL());
}

void DisplayModel::GoToPage(int pageNo, int scrollY, bool addNavPt, int scrollX, bool toBottom, PageNotify notify) {
    SyncWithEngineLayout();
    if (!ValidPageNo(pageNo)) {
        logf("DisplayModel::GoToPage: invalid pageNo: %d, nPages: %d\n", pageNo, engine->PageCount());
        ReportIf(true);
        return;
    }

    if (addNavPt) {
        AddNavPoint();
    }

    /* in facing / book view, land on the first page of the row */
    if (!IsSingle(GetDisplayMode())) {
        if (HasAutomaticRows()) {
            automaticAnchorPage = pageNo;
        }
        pageNo = RowStartForPage(pageNo);
    }
    landOnPage = false;

    if (!IsContinuous(GetDisplayMode())) {
        /* in single page mode going to another page involves recalculating
           the size of canvas */
        ChangeStartPage(pageNo);
        if (HasAutomaticRows()) {
            // the new layout can start the page's row elsewhere
            pageNo = startPage;
        }
    } else if (IsFitContentZoom(zoomVirtual)) {
        // make sure that CalcZoomReal uses the correct page to calculate
        // the zoom level for (visibility will be recalculated below anyway)
        for (int i = PageCount(); i > 0; i--) {
            GetPageInfo(i)->visibleRatio = (i == pageNo ? 1.0f : 0);
        }
        Relayout(zoomVirtual, rotation);
    }
    PageInfo* pageInfo = GetPageInfo(pageNo);

    // scrollY is a content-down offset when the stack follows rotation.
    // A caller-supplied scrollX stays an absolute canvas position.
    bool contentLanding = ScrollFollowsRotation() && !IsFitContentZoom(zoomVirtual) && scrollX == -1;
    int rot = NormalizeRotation(rotation);
    // intentionally ignore scrollX and scrollY when fitting to content
    if (IsFitContentZoom(zoomVirtual)) {
        // scroll down to where the actual content starts
        Point start = GetContentStart(pageNo);
        scrollX = start.x;
        scrollY = start.y;
        if (GetLayoutColumns() > 1) {
            int firstPageNo = FirstPageInRow(pageNo);
            int lastPageNo = LastPageInRow(firstPageNo);
            for (int i = firstPageNo; i <= lastPageNo; i++) {
                Point contentStart = GetContentStart(i);
                PageInfo* pi = GetPageInfo(i);
                scrollX = std::min(scrollX, pi->pos.x - pageInfo->pos.x + contentStart.x);
                scrollY = std::min(scrollY, pi->pos.y - pageInfo->pos.y + contentStart.y);
            }
        }
        viewPort.x = scrollX + pageInfo->pos.x - windowMargin.left;
    } else if (contentLanding && (rot == 90 || rot == 270)) {
        PlaceContentScroll(this, pageInfo, scrollY);
        SnapCrossAxis(this, pageInfo);
    } else if (-1 != scrollX) {
        viewPort.x = scrollX;
    } else if (1 == pageNo && IsBookView(GetDisplayMode())) {
        // make sure to not display the blank space beside the first page in cover mode
        viewPort.x = pageInfo->pos.x - windowMargin.left;
    } else if (viewPort.x >= pageInfo->pos.x + pageInfo->pos.dx) {
        // make sure that at least part of the page is visible
        viewPort.x = pageInfo->pos.x;
    } else if (contentLanding && rot == 180) {
        SnapCrossAxis(this, pageInfo);
    }
    // NOTE: a caller-supplied scrollX is an absolute canvas position that
    // already accounts for which column of the row the page is in, so it must
    // be used as-is. We used to add the previous page's width when pageNo was
    // the second page of a facing/book-view row, from a time when scrollX was
    // page-relative; with SetScrollState() as the only caller passing one,
    // that scrolled a whole page too far right when restoring a view of such a
    // page (tab switch, window resize, session restore) (fixes #3591).

    // Same calculation for every mode: non-continuous pages sit at the window
    // margin, or at free pan's slack above it.
    if (contentLanding && rot == 180) {
        PlaceContentScroll(this, pageInfo, scrollY);
    } else if (!contentLanding) {
        viewPort.y = pageInfo->pos.y - windowMargin.top + scrollY;
    }

    // Navigation lands the page as without free pan. Exact view restores may
    // use the slack past the page edges.
    Size slack = restoringExactPan ? Size() : PanSlack();
    // Hidden pages have no geometry until ChangeStartPage lays out the
    // destination. The canvas now includes both pages of a spread.
    if (toBottom) {
        viewPort.y = canvasSize.dy - viewPort.dy - slack.dy;
    }
    viewPort.x = limitValue(viewPort.x, slack.dx, canvasSize.dx - viewPort.dx - slack.dx);
    viewPort.y = limitValue(viewPort.y, slack.dy, canvasSize.dy - viewPort.dy - slack.dy);

    RecalcVisibleParts();
    EnsureMediaBoxesForVisiblePages();
    EnsureTrimEmptyMarginsForVisiblePages();
    RenderVisibleParts();
    cb->UpdateScrollbars(this, canvasSize);
    if (notify == PageNotify::Now) {
        cb->PageNoChanged(this, pageNo);
    }
    RepaintDisplay();
}

DisplayMode DisplayModel::ResolveDisplayMode(DisplayMode mode, bool keepContinuous) const {
    if (!keepContinuous || !IsContinuous(displayMode)) {
        return mode;
    }
    switch (mode) {
        case DisplayMode::SinglePage:
            return DisplayMode::Continuous;
        case DisplayMode::Facing:
            return DisplayMode::ContinuousFacing;
        case DisplayMode::BookView:
            return DisplayMode::ContinuousBookView;
        default:
            return mode;
    }
}

void DisplayModel::SetDisplayMode(DisplayMode newDisplayMode, bool keepContinuous) {
    SetPageLayout(ResolveDisplayMode(newDisplayMode, keepContinuous), pageColumns, automaticColumns);
}

// Changes the display mode and the columns together. Laying out after each
// change would move to the start of a row of a layout nobody asked for, and
// lose the page being read.
void DisplayModel::SetPageLayout(DisplayMode newDisplayMode, int columns, bool automatic) {
    viewChanges++;
    columns = columns <= 1 ? 0 : limitValue(columns, 2, kMaxPageColumns);
    bool sameMode = displayMode == newDisplayMode;
    if (sameMode && pageColumns == columns && automaticColumns == automatic) {
        return;
    }
    bool hasLayout = pagesInfo && zoomReal >= 0.01f;
    if (!pagesInfo || (sameMode && (!hasLayout || IsSingle(displayMode)))) {
        displayMode = newDisplayMode;
        pageColumns = columns;
        automaticColumns = automatic;
        return;
    }

    // before anything changes: the anchor is relative to the current row
    int currPageNo = HasAutomaticRows() ? AutomaticAnchorPage() : CurrentPageNo();
    if (IsFacing(newDisplayMode) && IsBookView(displayMode) && currPageNo < PageCount() && !facingStepOne) {
        currPageNo++;
    }
    displayMode = newDisplayMode;
    pageColumns = columns;
    automaticColumns = automatic;
    bool continuous = IsContinuous(newDisplayMode);
    if (sameMode && continuous) {
        BuildPageRows();
        RelayoutKeepingView();
        return;
    }

    if (continuous && useLazyMediaBoxes) {
        // only the pages the user is looking at get measured on the ui thread;
        // the rest are laid out with an estimate derived from them and measured
        // as they scroll into view (see EnsureMediaBoxesForVisiblePages)
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            if (pagesInfo[pageNo - 1].visibleRatio > 0) {
                PageMediaBox(pageNo);
            }
        }
    }
    if (continuous) {
        /* mark all pages as shown but not yet visible. For non-continuous mode
           Relayout() and ChangeStartPage() pick the shown pages */
        for (int pageNo = 1; pageNo <= PageCount(); pageNo++) {
            PageInfo* pageInfo = &(pagesInfo[pageNo - 1]);
            pageInfo->isShown = true;
            pageInfo->visibleRatio = 0.0;
        }
    }
    BuildPageRows();
    if (continuous) {
        Relayout(zoomVirtual, rotation);
    } else if (hasLayout) {
        // GoToPage() doesn't lay out again when the same pages stay on screen,
        // but their zoom and position can differ in the new layout
        startPage = currPageNo;
        automaticAnchorPage = currPageNo;
        Relayout(zoomVirtual, rotation);
    }
    GoToPage(currPageNo, 0);
}

// Fullscreen.DisplayMode, when it names a layout. "automatic" names none: a
// model's display mode is always a resolved one
static bool FullscreenDisplayModePref(DisplayMode* modeOut) {
    DisplayMode mode{};
    if (!TryParseDisplayMode(gSettings->fullscreen.displayMode, &mode) || mode == DisplayMode::Automatic) {
        return false;
    }
    *modeOut = mode;
    return true;
}

// The override can put the page being read in the middle of a different
// row. Restore it only if the reader is still on that row.
static bool StillOnReadingRow(DisplayModel* dm, int page) {
    return dm->ValidPageNo(page) && dm->RowStartForPage(page) == dm->FirstPageInRow(dm->CurrentPageNo());
}

void DisplayModel::SetInPresentation(bool enable) {
    // entering twice would save the presentation layout as the one to restore;
    // exiting when not in presentation would restore uninitialized state
    if (enable == inPresentation) {
        return;
    }
    inPresentation = enable;
    if (inPresentation) {
        presReadingPage = HasAutomaticRows() ? AutomaticAnchorPage() : CurrentPageNo();
        presDisplayMode = displayMode;
        presZoomVirtual = zoomVirtual;
        presPageColumns = pageColumns;
        presAutomaticColumns = automaticColumns;
        // disable the window margin during presentations
        windowMargin.top = windowMargin.right = windowMargin.bottom = windowMargin.left = 0;
        // Fullscreen.DisplayMode overrides the built-in single-page layout
        DisplayMode mode = DisplayMode::SinglePage;
        FullscreenDisplayModePref(&mode);
        SetPageLayout(mode, 0, false);
        SetZoomVirtual(kZoomFitPage, nullptr);
        return;
    }
    SetUiDpi(uiDpi);
    bool restorePage = StillOnReadingRow(this, presReadingPage);
    SetPageLayout(presDisplayMode, presPageColumns, presAutomaticColumns);
    if (!IsValidZoom(presZoomVirtual)) {
        presZoomVirtual = zoomVirtual;
    }
    SetZoomVirtual(presZoomVirtual, nullptr);
    if (restorePage && !PageVisible(presReadingPage)) {
        GoToPage(presReadingPage, false);
    }
}

// Windowed fullscreen (F11 / Shift+Ctrl+L): switch to Fullscreen.DisplayMode
// when that setting is set, and restore the previous layout on exit.
// Presentation uses SetInPresentation instead.
void DisplayModel::ApplyFullscreenDisplayMode(bool enable) {
    DisplayMode wanted{};
    bool havePref = FullscreenDisplayModePref(&wanted);
    if (enable) {
        if (!havePref) {
            return;
        }
        if (!fsDisplayModeSaved) {
            fsReadingPage = HasAutomaticRows() ? AutomaticAnchorPage() : CurrentPageNo();
            fsSavedDisplayMode = displayMode;
            fsSavedPageColumns = pageColumns;
            fsSavedAutomaticColumns = automaticColumns;
            fsDisplayModeSaved = true;
        }
        SetPageLayout(wanted, 0, false);
        return;
    }
    if (fsDisplayModeSaved) {
        bool restorePage = StillOnReadingRow(this, fsReadingPage);
        SetPageLayout(fsSavedDisplayMode, fsSavedPageColumns, fsSavedAutomaticColumns);
        if (restorePage && !PageVisible(fsReadingPage)) {
            GoToPage(fsReadingPage, false);
        }
        fsDisplayModeSaved = false;
    }
}

// Page-relative view offset so next/prev page can open at the same place
// on the page (RememberViewOffsetOnPageTurn). scrollX is an absolute
// canvas x (what GoToPage expects); scrollY is page-relative.
static void GetRememberedViewOffset(DisplayModel* dm, int pageNo, int* scrollXOut, int* scrollYOut) {
    PageInfo* pi = dm->GetPageInfo(pageNo);
    if (!pi) {
        *scrollXOut = -1;
        *scrollYOut = 0;
        return;
    }
    if (dm->ScrollFollowsRotation()) {
        *scrollXOut = -1;
        *scrollYOut = ContentScrollOffset(dm, pi);
        return;
    }
    *scrollXOut = dm->viewPort.x;
    if (IsContinuous(dm->GetDisplayMode())) {
        *scrollYOut = dm->viewPort.y - pi->pos.y + dm->windowMargin.top;
    } else {
        *scrollYOut = dm->viewPort.y;
    }
}

/* In continuous mode just scrolls to the next page. In single page mode
   rebuilds the display model for the next page.
   Returns true if advanced to the next page or false if couldn't advance
   (e.g. because already was at the last page) */
bool DisplayModel::GoToNextPage() {
    floatingFavoriteId = 0;
    return GoToNextPage(gSettings->rememberViewOffsetOnPageTurn);
}

// keepViewOffset: land on the new page at the same offset we're at now
// (RememberViewOffsetOnPageTurn) instead of at its top. It's false when the
// page turn is the continuation of a scroll (wheeling past the bottom of a
// page), because then "where we are now" is the bottom - keeping it would skip
// the top of the new page and, since we'd still be at the bottom, every further
// notch would flip another page
bool DisplayModel::GoToNextPage(bool keepViewOffset) {
    SyncWithEngineLayout();
    int currPageNo = CurrentPageNo();
    if (engine->HasChapters()) {
        // step past every page of the row on screen (Facing / Book view)
        Location target = CurrentLocation();
        int pageNo;
        do {
            Location next = engine->NextLocation(target);
            if (next == target) {
                // NextLocation() returns its input unchanged at the last page
                // of the last chapter
                return false;
            }
            target = next;
            pageNo = PageNoFromLocation(target);
        } while (pageNo <= (StepsOnePage() ? currPageNo : LastPageInRow(currPageNo)));
        int scrollY = 0;
        int scrollX = -1;
        if (keepViewOffset) {
            GetRememberedViewOffset(this, currPageNo, &scrollX, &scrollY);
        }
        landOnPage = StepsOnePage();
        GoToPage(pageNo, scrollY, false, scrollX);
        return true;
    }
    int first = FirstPageInRow(currPageNo);
    int prevFirst = first > 1 ? FirstPageInRow(first - 1) : 0;
    // Fully display the current page, if the previous page is still visible
    if (prevFirst >= 1 && PageVisible(prevFirst) && GetPageInfo(currPageNo)->visibleRatio < 1.0) {
        GoToPage(currPageNo, false);
        return true;
    }
    int lastInRow = LastPageInRow(currPageNo);
    if (lastInRow >= PageCount()) {
        /* we're on a last row or after it, can't go any further */
        return false;
    }
    // stepping one page: 2-3 is followed by 3-4
    int firstPageInNewRow = StepsOnePage() ? currPageNo + 1 : lastInRow + 1;
    int scrollY = 0;
    int scrollX = -1;
    if (keepViewOffset) {
        GetRememberedViewOffset(this, currPageNo, &scrollX, &scrollY);
    }
    landOnPage = StepsOnePage();
    GoToPage(firstPageInNewRow, scrollY, false, scrollX);
    return true;
}

// The next-file hint doesn't require scrolling through trailing blank space.
bool DisplayModel::IsAtDocumentEnd() const {
    if (!AtContentEdge(1)) {
        if (!IsContinuous(GetDisplayMode()) || ScrollFollowsRotation() || PageCount() < 1) {
            return false;
        }
        // Fit Page can leave a few pixels of margin below the viewport.
        // PaddingAfterLastPage can leave much more. Check both pages of a spread.
        int last = PageCount();
        for (int i = FirstPageInRow(last); i <= last; i++) {
            PageInfo* pi = GetPageInfo(i);
            if (!pi || !pi->isShown || pi->pos.dy <= 0 || pi->pos.y + pi->pos.dy > viewPort.y + viewPort.dy) {
                return false;
            }
        }
    }
    if (engine && engine->HasChapters()) {
        // mirrors GoToNextPage()'s chaptered check: NextLocation() returns its
        // input unchanged at the last page of the last chapter
        int pageNo = LastPageInRow(CurrentPageNo());
        PageInfo* pi = GetPageInfo(pageNo);
        Location current = (pi && pi->loc.IsValid()) ? pi->loc : engine->LocationFromPageNo(pageNo);
        return engine->NextLocation(current) == current;
    }
    // continuous: one canvas for the whole document
    if (IsContinuous(GetDisplayMode())) {
        return true;
    }
    // non-continuous: also on the last page row (GoToNextPage would fail)
    int currPageNo = CurrentPageNo();
    int firstPageInNewRow = LastPageInRow(currPageNo) + 1;
    return firstPageInNewRow > PageCount();
}

bool DisplayModel::GoToPrevPage(bool toBottom) {
    floatingFavoriteId = 0;
    SyncWithEngineLayout();
    bool continuous = IsContinuous(GetDisplayMode());
    bool remember = !toBottom && gSettings->rememberViewOffsetOnPageTurn;
    bool landAtBottom = !continuous && (toBottom || (!remember && gSettings->previousPageAtBottom));
    int scrollY = continuous && toBottom ? -1 : 0;
    if (engine->HasChapters()) {
        // step before every page of the row on screen (Facing / Book view)
        Location cur = CurrentLocation();
        Location target = cur;
        int pageNo;
        int first;
        do {
            Location prev = engine->PrevLocation(target);
            if (prev == target) {
                // PrevLocation() returns its input unchanged at page 1 of chapter 1
                return false;
            }
            target = prev;
            pageNo = PageNoFromLocation(target);
            // PrevLocation lays out the prior chapter on demand, which shifts
            // the flat numbers of the pages after it, so this is recomputed
            first = FirstPageInRow(PageNoFromLocation(cur));
        } while (pageNo >= first);
        pageNo = FirstPageInRow(pageNo);
        int sy = scrollY;
        int sx = -1;
        if (remember && !continuous) {
            GetRememberedViewOffset(this, PageNoFromLocation(cur), &sx, &sy);
        }
        if (-1 == sy) {
            PageInfo* pi = GetPageInfo(pageNo);
            if (ScrollFollowsRotation() && pi) {
                sy = ContentScrollHorizontal() ? pi->pos.dx : pi->pos.dy;
            } else {
                sy = pi ? pi->pageOnScreen.dy : 0;
            }
        }
        GoToPage(pageNo, sy, false, sx, landAtBottom);
        return true;
    }
    int currPageNo = CurrentPageNo();

    Point top;
    if (IsFitContentZoom(zoomVirtual)) {
        currPageNo = FirstVisiblePageNo();
        top = GetContentStart(currPageNo);
    }

    PageInfo* pageInfo = GetPageInfo(currPageNo);
    if (!pageInfo) {
        return false;
    }
    if (IsFitContentZoom(zoomVirtual) && -pageInfo->pageOnScreen.y <= top.y) {
        scrollY = 0; // continue, even though the current page isn't fully visible
    } else if (ScrollFollowsRotation() && IsContinuous(GetDisplayMode()) &&
               ContentScrollOffset(this, pageInfo) > scrollY) {
        GoToPage(currPageNo, scrollY == -1 ? 0 : scrollY);
        return true;
    } else if (std::max(-pageInfo->pageOnScreen.y, 0) > scrollY && IsContinuous(GetDisplayMode())) {
        /* the current page isn't fully visible, so show it first */
        GoToPage(currPageNo, scrollY);
        return true;
    }
    int first = FirstPageInRow(currPageNo);
    int firstPageInNewRow = first > 1 ? FirstPageInRow(first - 1) : 0;
    if (firstPageInNewRow < 1 || 1 == currPageNo) {
        /* we're on a first page, can't go back */
        return false;
    }

    // scroll to the bottom of the page
    if (-1 == scrollY) {
        PageInfo* prev = GetPageInfo(firstPageInNewRow);
        if (ScrollFollowsRotation() && prev) {
            scrollY = ContentScrollHorizontal() ? prev->pos.dx : prev->pos.dy;
        } else {
            scrollY = prev->pageOnScreen.dy;
        }
    } else if (remember) {
        int scrollX = -1;
        GetRememberedViewOffset(this, currPageNo, &scrollX, &scrollY);
        GoToPage(firstPageInNewRow, scrollY, false, scrollX);
        return true;
    }

    GoToPage(firstPageInNewRow, scrollY, false, -1, landAtBottom);
    return true;
}

bool DisplayModel::GoToLastPage() {
    SyncWithEngineLayout();
    if (engine->HasChapters()) {
        Location target = engine->LastLocation();
        if (target == CurrentLocation()) {
            return false;
        }
        GoToLocation(target, true);
        return true;
    }
    int currPageNo = CurrentPageNo();
    int newPageNo = PageCount();
    int firstPageInLastRow = LastRowStart();
    bool moved = currPageNo != firstPageInLastRow;
    if (moved) {
        // End fills even a partial row that already contains the last page.
        landOnPage = StepsOnePage();
        GoToPage(StepsOnePage() ? firstPageInLastRow : newPageNo, 0, true);
    }
    if (HasAutomaticRows()) {
        automaticAnchorPage = newPageNo;
    }
    return moved;
}

bool DisplayModel::GoToFirstPage() {
    SyncWithEngineLayout();
    if (HasAutomaticRows()) {
        automaticAnchorPage = 1;
    }
    if (IsContinuous(GetDisplayMode())) {
        if (ScrollFollowsRotation()) {
            if (AtContentEdge(-1)) {
                return false;
            }
        } else if (viewPort.y <= PanSlack().dy) {
            // free pan lands the first page below its slack, not at 0
            return false;
        }
    } else {
        ReportIf(!PageShown(startPage));
        if (1 == startPage) {
            /* we're on a first page already */
            return false;
        }
    }
    GoToPage(1, 0, true);
    return true;
}

bool DisplayModel::HandleLink(IPageDestination* dest, ILinkHandler* lh) {
    return engine->HandleLink(dest, lh);
}

int DisplayModel::ChapterCount() {
    return engine ? engine->ChapterCount() : 1;
}

// these engine calls (ChapterPageCount, PageNoFromLocation, ResolveDest,
// ClampLocation) can lay out a chapter, so sync AFTER the call: pagesInfo
// then matches the same layout the returned value was computed against
int DisplayModel::ChapterPageCount(int chapter) {
    if (!engine) {
        return PageCount();
    }
    int n = engine->ChapterPageCount(chapter);
    SyncWithEngineLayout();
    return n;
}

Location DisplayModel::LocationFromPageNo(int pageNo) {
    return engine ? engine->LocationFromPageNo(pageNo) : LocFromPageNo(pageNo);
}

int DisplayModel::PageNoFromLocation(Location loc) {
    if (!engine) {
        return loc.page;
    }
    int pageNo = engine->PageNoFromLocation(loc);
    SyncWithEngineLayout();
    return pageNo;
}

Location DisplayModel::ResolveDest(IPageDestination* dest) {
    if (!engine) {
        return kInvalidLocation;
    }
    Location loc = engine->ResolveDest(dest);
    SyncWithEngineLayout();
    return loc;
}

TempStr DisplayModel::MakeBookmarkTemp(Location loc) {
    return engine ? engine->MakeBookmarkTemp(loc) : TempStr();
}

Location DisplayModel::LookupBookmark(Str s) {
    return engine ? engine->LookupBookmark(s) : kInvalidLocation;
}

Location DisplayModel::ClampLocation(Location loc) {
    if (!engine) {
        return LocFromPageNo(1);
    }
    Location result = engine->ClampLocation(loc);
    SyncWithEngineLayout();
    return result;
}

Location DisplayModel::CurrentLocation() {
    int pageNo = CurrentPageNo();
    PageInfo* pi = GetPageInfo(pageNo);
    if (pi && pi->loc.IsValid()) {
        return pi->loc;
    }
    return LocationFromPageNo(pageNo);
}

void DisplayModel::GoToLocation(Location loc, bool addNavPoint) {
    if (!engine) {
        return;
    }
    int pageNo = PageNoFromLocation(loc);
    GoToPage(pageNo, addNavPoint);
}

void DisplayModel::ScrollXTo(int xOff) {
    int currPageNo = CurrentPageNo();
    viewPort.x = xOff;
    RecalcVisibleParts();
    EnsureMediaBoxesForVisiblePages();
    EnsureTrimEmptyMarginsForVisiblePages();
    cb->UpdateScrollbars(this, canvasSize);

    if (CurrentPageNo() != currPageNo) {
        cb->PageNoChanged(this, CurrentPageNo());
    }
    if (floatingFavoriteId) {
        cb->FavoriteScrolled(this);
    }
    RepaintDisplay();
}

void DisplayModel::ScrollXBy(int dx) {
    int newOffX = limitValue(viewPort.x + dx, 0, canvasSize.dx - viewPort.dx);
    if (newOffX != viewPort.x) {
        ScrollXTo(newOffX);
    }
}

static void FinishYScroll(DisplayModel* dm, int prevPageNo) {
    dm->RecalcVisibleParts();
    dm->EnsureMediaBoxesForVisiblePages();
    dm->EnsureTrimEmptyMarginsForVisiblePages();
    dm->RenderVisibleParts();
    dm->cb->UpdateScrollbars(dm, dm->canvasSize);
    int pageNo = dm->CurrentPageNo();
    if (pageNo != prevPageNo) {
        dm->cb->PageNoChanged(dm, pageNo);
    }
    if (dm->floatingFavoriteId) {
        dm->cb->FavoriteScrolled(dm);
    }
    dm->RepaintDisplay();
}

void DisplayModel::ScrollYTo(int yOff) {
    int currPageNo = CurrentPageNo();
    viewPort.y = yOff;
    FinishYScroll(this, currPageNo);
}

// In single page view the scrollbar's thumb selects a page directly.
void DisplayModel::ScrollToPage(int pageNo) {
    int id = floatingFavoriteId;
    GoToPage(pageNo, true);
    floatingFavoriteId = id;
    if (id) {
        cb->FavoriteScrolled(this);
    }
}

// Crossing a page boundary with the wheel is still a scroll. The same
// page turn requested by a navigation command ends tracking.
void DisplayModel::ScrollToAdjacentPage(bool forward, ScrollPageTurn turn) {
    int id = floatingFavoriteId;
    // A wheel notch past the bottom must start the new page at its top.
    bool keepOffset = turn != ScrollPageTurn::WheelEdge && gSettings->rememberViewOffsetOnPageTurn;
    bool moved = forward ? GoToNextPage(keepOffset) : GoToPrevPage(turn != ScrollPageTurn::WholePage);
    floatingFavoriteId = id;
    if (id && moved) {
        cb->FavoriteScrolled(this);
    }
}

/* Scroll the doc in y-axis by 'dy'. If 'changePage' is TRUE, automatically
   switch to prev/next page in non-continuous mode if we scroll past the edges
   of current page */
void DisplayModel::ScrollYBy(int dy, bool changePage) {
    int currYOff = viewPort.y;
    int currPageNo;

    ReportIf(0 == dy);
    if (0 == dy) {
        return;
    }

    if (ColumnScroll(dy, changePage)) {
        return;
    }

    int newYOff = currYOff;

    if (!IsContinuous(GetDisplayMode()) && changePage) {
        if ((dy < 0) && (0 == currYOff)) {
            if (startPage > 1) {
                ScrollToAdjacentPage(false);
                return;
            }
        }

        /* see if we have to change page when scrolling forward */
        if ((dy > 0) && (startPage < PageCount())) {
            if (viewPort.y + viewPort.dy >= canvasSize.dy) {
                ScrollToAdjacentPage(true);
                return;
            }
        }
    }

    newYOff += dy;
    newYOff = limitValue(newYOff, 0, canvasSize.dy - viewPort.dy);
    if (newYOff == currYOff) {
        return;
    }

    currPageNo = CurrentPageNo();
    viewPort.y = newYOff;
    FinishYScroll(this, currPageNo);
}

// Continuous rows run along the rotated down direction (issue #6337).
bool DisplayModel::ScrollFollowsRotation() const {
    if (!gSettings || !gSettings->continuousScrollFollowsRotation) {
        return false;
    }
    if (!IsContinuous(GetDisplayMode())) {
        return false;
    }
    int rot = NormalizeRotation(rotation);
    return rot == 90 || rot == 180 || rot == 270;
}

bool DisplayModel::ContentScrollHorizontal() const {
    if (!ScrollFollowsRotation()) {
        return false;
    }
    int rot = NormalizeRotation(rotation);
    return rot == 90 || rot == 270;
}

int DisplayModel::ContentScrollSign() const {
    int rot = NormalizeRotation(rotation);
    if (ScrollFollowsRotation() && (rot == 90 || rot == 180)) {
        return -1;
    }
    return 1;
}

int DisplayModel::ContentScrollPos() const {
    return ContentScrollHorizontal() ? viewPort.x : viewPort.y;
}

bool DisplayModel::AtContentEdge(int forward) const {
    if (forward == 0) {
        return true;
    }
    if (!ScrollFollowsRotation()) {
        return forward > 0 ? !CanScrollDown() : !CanScrollUp();
    }
    int toward = forward * ContentScrollSign();
    if (ContentScrollHorizontal()) {
        return toward > 0 ? !CanScrollRight() : !CanScrollLeft();
    }
    return toward > 0 ? !CanScrollDown() : !CanScrollUp();
}

void DisplayModel::ScrollContentBy(int forward, bool changePage) {
    if (forward == 0) {
        return;
    }
    if (!ScrollFollowsRotation()) {
        ScrollYBy(forward, changePage);
        return;
    }
    int delta = forward * ContentScrollSign();
    if (ContentScrollHorizontal()) {
        ScrollXBy(delta);
        return;
    }
    ScrollYBy(delta, changePage);
}

void DisplayModel::ScrollContentToEdge(bool toEnd) {
    bool horiz = ContentScrollHorizontal();
    int span = horiz ? viewPort.dx : viewPort.dy;
    int canvas = horiz ? canvasSize.dx : canvasSize.dy;
    int maxPos = std::max(0, canvas - span);
    bool forwardIncreases = ContentScrollSign() > 0;
    int pos = (forwardIncreases == toEnd) ? maxPos : 0;
    if (horiz) {
        ScrollXTo(pos);
        return;
    }
    ScrollYTo(pos);
}

int DisplayModel::yOffset() {
    return viewPort.y;
}

// Pages are laid out in pixels on a canvas whose size is an int, as are the
// page positions and the scroll offsets computed from it, so there is a zoom
// above which a given document no longer fits. It's far beyond kZoomMaxDefault
// for anything of a normal length, which is why this only matters once
// ZoomLevels raises the limit (issue #1195): rather than letting the canvas
// overflow, we stop zooming in at the largest zoom it can be laid out at.
float DisplayModel::MaxZoomForDocument() const {
    // room to spare for margins, page spacing and the arithmetic done on positions
    constexpr float kMaxCanvasSize = (float)(1 << 29);

    bool alongX = false;
    if (gSettings && gSettings->continuousScrollFollowsRotation && IsContinuous(GetDisplayMode())) {
        int rot = NormalizeRotation(rotation);
        alongX = rot == 90 || rot == 270;
    }
    float totalMain = 0;
    float maxCross = 0;
    int nPages = PageCount();
    for (int pageNo = 1; pageNo <= nPages; pageNo++) {
        RectF box = PageMediaBoxForLayout(pageNo);
        float dx = box.dx;
        float dy = box.dy;
        int pageRotation = PageRotation(pageNo);
        if (pageRotation == 90 || pageRotation == 270) {
            std::swap(dx, dy);
        }
        if (alongX) {
            totalMain += dx;
            maxCross = std::max(maxCross, dy);
        } else {
            totalMain += dy;
            maxCross = std::max(maxCross, dx);
        }
    }
    // facing modes put GetLayoutColumns() pages side by side
    if (!IsSingle(GetDisplayMode())) {
        maxCross *= (float)GetLayoutColumns();
    }
    float largest = std::max(totalMain, maxCross);
    if (largest <= 0) {
        return kZoomMax;
    }
    float maxZoomReal = kMaxCanvasSize / largest;
    return maxZoomReal * 100 / dpiFactor;
}

void DisplayModel::SetZoomVirtual(float zoomLevel, Point* fixPt) {
    viewChanges++;
    if (zoomLevel > 0) {
        zoomLevel = limitValue(zoomLevel, kZoomMin, kZoomMax);
        if (zoomLevel > kZoomMaxDefault) {
            zoomLevel = std::max(kZoomMin, std::min(zoomLevel, MaxZoomForDocument()));
        }
    }
    if (!IsValidZoom(zoomLevel)) {
        return;
    }

    bool scrollToFitPage = kZoomFitPage == zoomLevel || kZoomFitHeight == zoomLevel || IsFitContentZoom(zoomLevel) ||
                           kZoomShrinkToFit == zoomLevel;
    if (zoomVirtual == zoomLevel && (fixPt || !scrollToFitPage)) {
        return;
    }

    ScrollState ss = GetScrollState();

    int centerPage = -1;
    PointF centerPt;
    if (fixPt) {
        centerPage = GetPageNoByPoint(*fixPt);
        if (ValidPageNo(centerPage)) {
            centerPt = CvtFromScreen(*fixPt, centerPage);
        } else {
            fixPt = nullptr;
        }
    }

    if (scrollToFitPage) {
        ss.page = CurrentPageNo();
        // SetScrollState's first call to GoToPage will already scroll to fit
        ss.x = ss.y = -1;
    }

    // the user asked for this zoom, so make Fit Content land exactly on the
    // content. Held across SetScrollState() too: in continuous mode GoToPage()
    // relayouts again for the page it scrolls to, and that is the page whose
    // content the zoom must fit
    exactFitContent = IsFitContentZoom(zoomLevel);
    bool automaticRows = HasAutomaticRows();
    int anchorPageNo = automaticRows ? (fixPt ? centerPage : AutomaticAnchorPage()) : 0;
    Relayout(zoomLevel, rotation);
    if (automaticRows) {
        FollowAutomaticAnchor(anchorPageNo, ss);
    }
    RestorePan pan = IsVirtualFitZoom(zoomLevel) ? RestorePan::WithinPages : RestorePan::Exact;
    SetScrollState(ss, pan);
    if (anchorPageNo > 0) {
        // SetScrollState navigates to the row start, not necessarily the page read.
        automaticAnchorPage = anchorPageNo;
    }
    exactFitContent = false;

    if (fixPt) {
        // scroll so that the fix point remains in the same screen location after zooming
        Point centerI = CvtToScreen(centerPage, centerPt);
        if (centerI.x - fixPt->x != 0) {
            ScrollXBy(centerI.x - fixPt->x);
        }
        if (centerI.y - fixPt->y != 0) {
            ScrollYBy(centerI.y - fixPt->y, false);
        }
    }

    cb->ZoomChanged(this, zoomLevel);
}

// Absolute zoom is the page the user is looking at, not zoomReal (the smallest
// fit-zoom in the document). Fit Width/Page give each page its own scale, so
// stepping from that minimum shrinks a narrower page (issue #1422).
float DisplayModel::GetZoomVirtual(bool absolute) const {
    if (absolute) {
        int pageNo = CurrentPageNo();
        if (ValidPageNo(pageNo)) {
            float pageZoom = GetZoomReal(pageNo);
            if (pageZoom > 0) {
                return pageZoom * 100 / dpiFactor;
            }
        }
        return zoomReal * 100 / dpiFactor;
    }
    return zoomVirtual;
}

bool MaybeGetNextZoomByIncrement(float* currZoomInOut, float towardsLevel) {
    auto zoomIncrPerc = gSettings->zoomIncrement;
    if (zoomIncrPerc <= 0) {
        return false;
    }
    float factor = (zoomIncrPerc / 100) + 1;
    float currZoom = *currZoomInOut;
    float newZoom = currZoom;
    if (currZoom < towardsLevel) {
        newZoom = std::min(currZoom * factor, towardsLevel);
    } else if (currZoom > towardsLevel) {
        newZoom = std::max(currZoom / factor, towardsLevel);
    }
    *currZoomInOut = newZoom;
    return true;
}

// differences to Adobe Reader: starts at 8.33 (instead of 1 and 6.25)
// and has four additional intermediary zoom levels ("added")
// clang-format off
static float defaultZoomLevels[] = {
    8.33f, 12.5f, 18 /* added */, 25, 33.33f, 50, 66.67f, 75,
    100, 125, 150, 200, 300, 400, 600, 800, 1000 /* added */,
    1200, 1600, 2000 /* added */, 2400, 3200, 4800 /* added */, 6400
};
// clang-format on

float* GetDefaultZoomLevels(int* nZoomLevelsOut) {
    float* zoomLevels = defaultZoomLevels;
    int nZoomLevels = dimofi(defaultZoomLevels);

    int nCustomZooms = len(*gSettings->zoomLevels);
    if (nCustomZooms > 0) {
        zoomLevels = VecData(*gSettings->zoomLevels);
        nZoomLevels = nCustomZooms;
    }
    *nZoomLevelsOut = nZoomLevels;
    return zoomLevels;
}

float DisplayModel::GetNextZoomStep(float towardsLevel) const {
    float currZoom = GetZoomVirtual(true);
    if (currZoom == towardsLevel) {
        return towardsLevel;
    }

    if (MaybeGetNextZoomByIncrement(&currZoom, towardsLevel)) {
        return currZoom;
    }

    int nZoomLevels;
    float* zoomLevels = GetDefaultZoomLevels(&nZoomLevels);

    // Use the current page's fit stops so zoom out cannot jump back up (#6152).
    int pageNo = CurrentPageNo();
    if (!ValidPageNo(pageNo) || !PageShown(pageNo)) {
        pageNo = FirstVisiblePageNo();
    }
    if (!ValidPageNo(pageNo)) {
        pageNo = 1;
    }
    float pageZoom = ZoomRealFromVirtualForPage(kZoomFitPage, pageNo);
    float widthZoom = ZoomRealFromVirtualForPage(kZoomFitWidth, pageNo);
    ReportIf(pageZoom <= 0 || widthZoom <= 0);
    pageZoom *= 100 / dpiFactor;
    widthZoom *= 100 / dpiFactor;
    // FitWidthPercent < 100 can make Fit Width smaller than Fit Page
    float loZoom = pageZoom, hiZoom = widthZoom;
    float loVirt = kZoomFitPage, hiVirt = kZoomFitWidth;
    if (pageZoom > widthZoom) {
        loZoom = widthZoom;
        hiZoom = pageZoom;
        loVirt = kZoomFitWidth;
        hiVirt = kZoomFitPage;
    }

    const float FUZZ = 0.01f;
    float newZoom = towardsLevel;
    if (currZoom + FUZZ < towardsLevel) {
        for (int i = 0; i < nZoomLevels; i++) {
            float zoom = zoomLevels[i];
            if (zoom - FUZZ > currZoom) {
                newZoom = zoom;
                break;
            }
        }
        if (currZoom + FUZZ < loZoom && loZoom < newZoom - FUZZ) {
            newZoom = loVirt;
        } else if (currZoom + FUZZ < hiZoom && hiZoom < newZoom - FUZZ) {
            newZoom = hiVirt;
        }
    } else if (currZoom - FUZZ > towardsLevel) {
        for (int i = nZoomLevels - 1; i >= 0; i--) {
            float zoom = zoomLevels[i];
            if (zoom + FUZZ < currZoom) {
                newZoom = zoom;
                break;
            }
        }
        // skip the larger fit stop if it equals the smaller one (same as when zooming in)
        if (newZoom + FUZZ < hiZoom && hiZoom < currZoom - FUZZ && hiZoom != loZoom) {
            newZoom = hiVirt;
        } else if (newZoom + FUZZ < loZoom && loZoom < currZoom - FUZZ) {
            newZoom = loVirt;
        }
    }

    return newZoom;
}

/* a "virtual" zoom level. Can be either a real zoom level in percent
       (i.e. 100.0 is original size) or one of virtual values kZoomFitPage,
kZoomFitWidth or kZoomFitContent, whose real value depends on draw area size */
void DisplayModel::RotateBy(int newRotation) {
    viewChanges++;
    newRotation = NormalizeRotation(newRotation);
    ReportIf(0 == newRotation);
    if (0 == newRotation) {
        return;
    }
    newRotation = NormalizeRotation(newRotation + rotation);

    int currPageNo = CurrentPageNo();
    Relayout(zoomVirtual, newRotation);
    GoToPage(currPageNo, 0);
}

// True when glyph i's bbox intersects region enough to count as selected.
static bool GlyphInRegion(const Rect* coords, int textLen, int i, Rect regionI) {
    if (i < 0 || i >= textLen || !coords) {
        return false;
    }
    Rect rect = coords[i];
    if (!rect.dx && !rect.dy) {
        return false; // empty box (newline / soft-join space): not a hit by itself
    }
    Rect isect = regionI.Intersect(rect);
    if (isect.IsEmpty()) {
        return false;
    }
    return 1.0 * isect.dx * isect.dy / (rect.dx * rect.dy) >= 0.3;
}

/* Given <region> (in user coordinates) on page <pageNo>, returns text in that region. */
Str DisplayModel::GetTextInRegion(int pageNo, RectF region) const {
    Rect* coords;
    int textLen = 0;
    Str pageText = engine->GetTextForPage(pageNo, &textLen, &coords);
    if (len(pageText) == 0) {
        return {};
    }

    str::Builder result;
    Rect regionI = region.Round();
    int byteIdx = 0;
    for (int i = 0; i < textLen; i++) {
        int charStart = byteIdx;
        int c = Utf8CodepointNext(pageText, byteIdx);
        if (c == '\n') {
            if (len(result) > 0 && result.LastChar() != '\n') {
                result.Append(StrL("\r\n"));
            }
            continue;
        }
        Rect rect = coords[i];
        // Soft-join spaces from FzTextPageToUtf8 (#5793) use empty rects (like hard
        // newlines). Include them when both neighboring content glyphs are selected
        // so Select-All / rectangular copy keeps spaces at wrap points.
        if (!rect.dx && !rect.dy) {
            if (c != ' ' && c != '\t') {
                continue;
            }
            int prev = i - 1;
            while (prev >= 0 && !coords[prev].dx && !coords[prev].dy) {
                prev--;
            }
            int next = i + 1;
            while (next < textLen && !coords[next].dx && !coords[next].dy) {
                next++;
            }
            if (GlyphInRegion(coords, textLen, prev, regionI) && GlyphInRegion(coords, textLen, next, regionI)) {
                result.Append(Str(pageText.s + charStart, byteIdx - charStart));
            }
            continue;
        }
        if (GlyphInRegion(coords, textLen, i, regionI)) {
            result.Append(Str(pageText.s + charStart, byteIdx - charStart));
        }
    }

    return result.TakeStr();
}

// returns true if it was necessary to scroll the display (horizontally or vertically)
bool DisplayModel::ShowResultRectToScreen(Vec<TextSel>* res) {
    if (!len(*res)) {
        return false;
    }

    Rect extremes;
    for (const TextSel& part : *res) {
        Rect rc = CvtToScreen(part.pageNo, ToRectF(part.rect));
        extremes = extremes.Union(rc);
    }
    return ScrollScreenToRect((*res)[0].pageNo, extremes);
}

bool DisplayModel::ScrollScreenToRect(int pageNo, Rect rec) {
    floatingFavoriteId = 0;
    // don't scroll if the whole result is already visible
    if (Rect(Point(), viewPort.Size()).Intersect(rec) == rec) {
        return false;
    }

    PageInfo* pageInfo = GetPageInfo(pageNo);
    int sx = 0, sy = 0;

    // vertically, we try to position the search result between 40%
    // (scrolling up) and 60% (scrolling down) of the screen, so that
    // the search direction remains obvious and we still display some
    // context before and after the found text
    if (rec.y < viewPort.dy * 2 / 5) {
        sy = rec.y - (viewPort.dy * 2 / 5);
    } else if (rec.y + rec.dy > viewPort.dy * 3 / 5) {
        sy = std::min(rec.y + rec.dy - (viewPort.dy * 3 / 5), rec.y + (rec.dy / 2) - (viewPort.dy * 2 / 5));
    }

    // horizontally, we try to position the search result at the
    // center of the screen, but don't scroll further than page
    // boundaries, so that as much context as possible remains visible
    if (rec.x < 0) {
        sx = std::max(rec.x + (rec.dx / 2) - (viewPort.dx / 2), pageInfo->pageOnScreen.x);
    } else if (rec.x + rec.dx >= viewPort.dx) {
        sx = std::min(rec.x + (rec.dx / 2) - (viewPort.dx / 2),
                      pageInfo->pageOnScreen.x + pageInfo->pageOnScreen.dx - viewPort.dx);
    }

    if (sx != 0) {
        ScrollXBy(sx);
    }
    if (sy != 0) {
        ScrollYBy(sy, false);
    }

    return sx != 0 || sy != 0;
}

static bool gLogScrollState = false;

ScrollState DisplayModel::GetScrollState() {
    SyncWithEngineLayout();
    ScrollState state(FirstVisiblePageNo(), -1, -1);
    if (!ValidPageNo(state.page)) {
        state.page = CurrentPageNo();
        ReportIf(!ValidPageNo(state.page));
    }

    PageInfo* pageInfo = GetPageInfo(state.page);
    if (freePan && pageInfo) {
        PointF ptD = CvtFromScreen(Point(0, 0), state.page);
        state.x = ptD.x;
        state.y = ptD.y;
        state.loc = pageInfo->loc;
        return state;
    }
    // Shortcut: don't calculate precise positions, if the
    // page wasn't scrolled right/down at all
    if (!pageInfo || pageInfo->pageOnScreen.x > 0 && pageInfo->pageOnScreen.y > 0) {
        ReportIf(!ValidPageNo(state.page));
        if (pageInfo) {
            state.loc = pageInfo->loc;
        }
        if (gLogScrollState) {
            logf("GetScrollState: page: %d, pos: %d,%d\n", state.page, (int)state.x, (int)state.y);
        }
        return state;
    }
    if (gLogScrollState) {
        logf("GetScrollState: page: %d, pageOnScreen: %d,%d\n", state.page, pageInfo->pageOnScreen.x,
             pageInfo->pageOnScreen.y);
    }

    Rect screen(Point(), viewPort.Size());
    Rect pageVis = pageInfo->pageOnScreen.Intersect(screen);
    state.page = GetPageNextToPoint(pageVis.TL());
    ReportIf(!ValidPageNo(state.page));
    PointF ptD = CvtFromScreen(pageVis.TL(), state.page);
    if (gLogScrollState) {
        logf("  page: %d, pageVis: %d,%d, ptD: %d,%d\n", state.page, pageVis.x, pageVis.y, (int)ptD.x, (int)ptD.y);
    }
    // Remember to show the margin, if it's currently visible
    if (pageInfo->pageOnScreen.x <= 0) {
        state.x = ptD.x;
    }
    if (pageInfo->pageOnScreen.y <= 0) {
        state.y = ptD.y;
    }
    PageInfo* finalPageInfo = GetPageInfo(state.page);
    if (finalPageInfo) {
        state.loc = finalPageInfo->loc;
    }
    if (gLogScrollState) {
        logf("  page: %d, state: %d,%d\n", state.page, (int)state.x, (int)state.y);
    }
    return state;
}

void DisplayModel::SetScrollState(const ScrollState& state, RestorePan pan) {
    ScrollState st = state;
    restoringExactPan = freePan && pan == RestorePan::Exact;
    defer {
        restoringExactPan = false;
        // the position is relative to the first visible page, but the page after
        // it can fill more of the window and be the current one
        cb->PageNoChanged(this, CurrentPageNo());
    };
    if (st.loc.IsValid() && engine && engine->HasChapters()) {
        st.page = PageNoFromLocation(st.loc);
    }
    if (gLogScrollState) {
        logf("SetScrollState: page: %d, pos: %d,%d\n", st.page, (int)st.x, (int)st.y);
    }
    // must have both GoToPage() calls
    GoToPage(st.page, 0, false, -1, false, PageNotify::Defer);
    // With free pan a negative offset is a real position; only the (-1, -1)
    // placeholder means "not scrolled".
    bool notScrolled = freePan ? (st.x == -1 && st.y == -1) : (st.x < 0 && st.y < 0);
    if (notScrolled) {
        if (gLogScrollState) {
            logf("  exit because not scrolled\n");
        }
        RememberExactScroll(state, pan, st.page);
        return;
    }

    bool showMarginX = st.x < 0 && !freePan;
    bool showMarginY = st.y < 0 && !freePan;
    PointF newPtD((float)(showMarginX ? 0 : st.x), (float)(showMarginY ? 0 : st.y));
    // Stored page coordinates can round just below their original screen
    // pixel. Aim inside the pixel so repeated restores do not creep upward.
    if (!showMarginX || !showMarginY) {
        PointF p0 = CvtFromScreen(Point(0, 0), st.page);
        PointF p1 = CvtFromScreen(Point(1, 1), st.page);
        newPtD.x += (p1.x - p0.x) * 0.25f;
        newPtD.y += (p1.y - p0.y) * 0.25f;
    }
    Point newPt = CvtToScreen(st.page, newPtD);
    if (gLogScrollState) {
        logf("  newPtD: %d,%d\n", (int)newPtD.x, (int)newPtD.y);
        logf("  newPt:  %d,%d\n", newPt.x, newPt.y);
    }

    // GoToPage landed on the content-start edge. The stored point is a screen
    // offset from there, on whichever axis was actually scrolled.
    if (ScrollFollowsRotation()) {
        if (!showMarginX) {
            viewPort.x += newPt.x;
        }
        if (!showMarginY) {
            viewPort.y += newPt.y;
        }
        Size slack = restoringExactPan ? Size() : PanSlack();
        viewPort.x = limitValue(viewPort.x, slack.dx, canvasSize.dx - viewPort.dx - slack.dx);
        viewPort.y = limitValue(viewPort.y, slack.dy, canvasSize.dy - viewPort.dy - slack.dy);
        RecalcVisibleParts();
        EnsureMediaBoxesForVisiblePages();
        EnsureTrimEmptyMarginsForVisiblePages();
        RenderVisibleParts();
        cb->UpdateScrollbars(this, canvasSize);
        RepaintDisplay();
        RememberExactScroll(state, pan, st.page);
        return;
    }

    // Also show the margins, if this has been requested
    if (showMarginX) {
        newPt.x = -1;
    } else {
        if (gLogScrollState) {
            logf("  x += viewPort.x (%d), state.x: %d\n", viewPort.x, (int)st.x);
        }
        newPt.x += viewPort.x;
    }
    if (showMarginY) {
        newPt.y = 0;
    }
    if (gLogScrollState) {
        logf("  newPt:  %d,%d\n", newPt.x, newPt.y);
    }
    GoToPage(st.page, newPt.y, false, newPt.x, false, PageNotify::Defer);
    RememberExactScroll(state, pan, st.page);
}

void DisplayModel::RememberExactScroll(const ScrollState& state, RestorePan pan, int pageNo) {
    PageInfo* pi = GetPageInfo(pageNo);
    hasExactScroll = pi != nullptr;
    if (!pi) {
        return;
    }
    exactScroll = state;
    exactScrollPan = pan;
    exactScrollPageNo = pageNo;
    exactScrollOffset = Point(viewPort.x - pi->pos.x, viewPort.y - pi->pos.y);
}

bool DisplayModel::AtExactScroll() const {
    if (!hasExactScroll) {
        return false;
    }
    // a page single page mode doesn't show keeps a stale position that can
    // match the shown page's (#6568)
    PageInfo* pi = GetPageInfo(exactScrollPageNo);
    if (!pi || !pi->isShown) {
        return false;
    }
    Point off(viewPort.x - pi->pos.x, viewPort.y - pi->pos.y);
    return off == exactScrollOffset;
}

// don't remember more than "enough" history entries (same number as Firefox uses)
constexpr int kMaxNavHistoryLen = 50;

/* Records the current scroll state for later navigating back to.
   With rememberZoom the entry also carries the current zoom, so navigating back
   to it undoes a zoom change as well as the scrolling (Zoom To Selection). */
void DisplayModel::AddNavPoint(bool rememberZoom) {
    floatingFavoriteId = 0;
    ScrollState ss = GetScrollState();
    if (rememberZoom) {
        ss.zoom = zoomVirtual;
    }
    // remove the current and all Forward history entries
    if (navHistoryIdx < len(navHistory)) {
        VecRemoveAtN(navHistory, navHistoryIdx, len(navHistory) - navHistoryIdx);
    }
    // don't add another entry for the exact same position
    if (navHistoryIdx > 0 && ss == navHistory[navHistoryIdx - 1]) {
        return;
    }
    // make sure that the history doesn't grow overly large
    if (navHistoryIdx >= kMaxNavHistoryLen) {
        ReportIf(navHistoryIdx > kMaxNavHistoryLen);
        VecRemoveAtN(navHistory, 0, navHistoryIdx - kMaxNavHistoryLen + 1);
        navHistoryIdx = kMaxNavHistoryLen - 1;
    }
    // add a new Back history entry
    VecAppend(navHistory, ss);
    navHistoryIdx++;
}

bool DisplayModel::CanNavigate(int dir) const {
    ReportIf(navHistoryIdx > len(navHistory));
    if (dir < 0) {
        return navHistoryIdx >= -dir;
    }
    return navHistoryIdx + dir < len(navHistory);
}

/* Navigates |dir| steps forward or backwards. */
void DisplayModel::Navigate(int dir) {
    if (!CanNavigate(dir)) {
        return;
    }
    floatingFavoriteId = 0;
    // update the current history entry, keeping the zoom it was recorded with
    ScrollState ss = GetScrollState();
    if (navHistoryIdx < len(navHistory)) {
        ss.zoom = navHistory[navHistoryIdx].zoom;
        navHistory[navHistoryIdx] = ss;
    } else {
        VecAppend(navHistory, ss);
    }
    navHistoryIdx += dir;
    ScrollState target = navHistory[navHistoryIdx];
    // zoom first: the position in the entry is relative to a laid out document
    if (target.zoom != 0 && target.zoom != zoomVirtual && IsValidZoom(target.zoom)) {
        SetZoomVirtual(target.zoom, nullptr);
    }
    SetScrollState(target);
}

void DisplayModel::CopyNavHistory(DisplayModel& orig) {
    navHistory = orig.navHistory;
    navHistoryIdx = orig.navHistoryIdx;
    // remove navigation history entries for all no longer valid pages
    for (int i = len(navHistory); i > 0; i--) {
        if (!ValidPageNo(navHistory[i - 1].page)) {
            VecRemoveAt(navHistory, i - 1);
            if (i - 1 < navHistoryIdx) {
                navHistoryIdx--;
            }
        }
    }
}

bool DisplayModel::ShouldCacheRendering(int /*pageNo*/) const {
    // recommend caching for all documents
    return true;
}

void DisplayModel::ScrollTo(int pageNo, RectF rect, float zoom) {
    floatingFavoriteId = 0;
    // the caller may have picked pageNo before a chapter laid out and shifted
    // the flat numbering; resync first and bail if pageNo no longer exists
    SyncWithEngineLayout();
    if (!GetPageInfo(pageNo)) {
        return;
    }

    Point scroll(-1, 0);

    // zoom: absolute fraction (1.0 = 100%) for /XYZ; virtual Fit* modes
    // (kZoomFitPage / FitWidth / FitContent); 0 = leave zoom (issue #5828).
    // FitContent uses CurrentPageNo() for the content box, so switch page first
    // for virtual modes, then apply zoom, then fine-tune scroll.
    if (gSettings->ignoreDestinationZoom) {
        // the reader stays at the zoom the user picked; the destination still
        // decides the page and the position on it (discussion #5938)
        zoom = 0;
    }
    bool isVirtualZoom = zoom == kZoomFitPage || zoom == kZoomFitWidth || zoom == kZoomFitHeight ||
                         IsFitContentZoom(zoom) || zoom == kZoomShrinkToFit || zoom == kZoomFitByOrientation;
    bool isAbsZoom = zoom > 0;

    if (isVirtualZoom) {
        GoToPage(pageNo, 0, true, -1);
        SetZoomVirtual(zoom, nullptr);
    } else if (isAbsZoom) {
        SetZoomVirtual(100 * zoom, nullptr);
        CalcZoomReal(zoomVirtual);
    }

    // use per-page zoom which may differ from global zoomReal
    // when pages have varying sizes in fit-width/fit-page mode
    float pageZoom = GetZoomReal(pageNo);

    if (rect.IsEmpty() || (rect.dx == kDestUseDefault && rect.dy == kDestUseDefault)) {
        // PDF: /XYZ, /Fit, /FitB — scroll to rect.TL() (defaults = page top)
        PointF scrollD = engine->Transform(rect.TL(), pageNo, pageZoom, PageRotation(pageNo));
        scroll = ToPoint(scrollD);

        // Unspecified X: keep horizontal scroll.
        if (kDestUseDefault == rect.x) {
            scroll.x = -1;
        }
        // Unspecified Y (page-level /Fit, /XYZ with null top): land at the top
        // of the *target* page. Reusing the current page's on-screen offset
        // often scrolls continuous view so the next page is most visible
        // ("bookmark lands one page ahead", #2799 / #3310).
        if (kDestUseDefault == rect.y) {
            if (pageNo == CurrentPageNo()) {
                PageInfo* pageInfo = GetPageInfo(pageNo);
                scroll.y = pageInfo ? -(pageInfo->pageOnScreen.y - windowMargin.top) : 0;
            } else {
                scroll.y = 0;
            }
        }
    } else if (rect.dx != kDestUseDefault && rect.dy != kDestUseDefault) {
        // PDF: /FitR left bottom right top
        RectF rectD = engine->Transform(rect, pageNo, pageZoom, PageRotation(pageNo));
        scroll = ToPoint(rectD.TL());
    } else if (rect.y != kDestUseDefault) {
        // PDF: /FitH top  or  /FitBH top
        PointF scrollD = engine->Transform(rect.TL(), pageNo, pageZoom, PageRotation(pageNo));
        scroll.y = (int)scrollD.y;
    }
    // a top low on (or below) a tall page would make the next page most visible:
    // stop at the target page's bottom. Adobe Reader never shows the previous page
    PageInfo* destPage = GetPageInfo(pageNo);
    if (destPage) {
        scroll.y = std::min(scroll.y, destPage->pos.dy - viewPort.dy + windowMargin.top);
    }
    scroll.y = std::max(scroll.y, 0);
    // scroll.y is a screen-down offset. When the stack follows rotation that
    // is not the content axis, so it stays a screen Y after the content landing.
    auto scrollScreenY = [&]() {
        if (scroll.y <= 0) {
            return;
        }
        if (!ScrollFollowsRotation()) {
            GoToPage(pageNo, scroll.y, false, -1);
            return;
        }
        PageInfo* pi = GetPageInfo(pageNo);
        if (!pi) {
            return;
        }
        int y = pi->pos.y - windowMargin.top + scroll.y;
        y = limitValue(y, 0, std::max(0, canvasSize.dy - viewPort.dy));
        ScrollYTo(y);
    };
    if (isVirtualZoom) {
        scrollScreenY();
    } else if (ScrollFollowsRotation()) {
        GoToPage(pageNo, 0, true, -1);
        scrollScreenY();
    } else {
        GoToPage(pageNo, scroll.y, true, -1);
    }
    if (rect.x != kDestUseDefault) {
        float docY = (rect.y != kDestUseDefault) ? rect.y : 0.f;
        Rect destScreen = CvtToScreen(pageNo, RectF(rect.x, docY, 1, 1));
        ScrollScreenToRect(pageNo, destScreen);
    } else if (rect.dx != kDestUseDefault && rect.dy != kDestUseDefault) {
        Rect destScreen = CvtToScreen(pageNo, rect);
        ScrollScreenToRect(pageNo, destScreen);
    }
}
