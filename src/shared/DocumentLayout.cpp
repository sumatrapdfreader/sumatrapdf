/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"

#include "Settings.h"
#include "DisplayMode.h"
#include "DocumentLayout.h"

static bool PageIsSpread(const Vec<u8>& flags, int pageNo) {
    int i = pageNo - 1;
    if (i < 0 || i >= len(flags)) {
        return false;
    }
    return flags[i] != 0;
}

// a page wider than it is tall fills the whole row
FacingRow PageRowAt(int firstPage, int pageCount, int columns, bool bookView, const Vec<u8>& spreadFlags) {
    FacingRow row{firstPage, firstPage, false};
    if (firstPage > pageCount) {
        return row;
    }
    if (PageIsSpread(spreadFlags, firstPage)) {
        row.isSpread = true;
        return row;
    }
    // book view keeps its cover page alone
    if (bookView && firstPage == 1 && columns > 1) {
        return row;
    }
    if (columns < 1) {
        columns = 1;
    }
    while (row.lastPage - firstPage + 1 < columns && row.lastPage + 1 <= pageCount &&
           !PageIsSpread(spreadFlags, row.lastPage + 1)) {
        row.lastPage++;
    }
    return row;
}

// Landscape spreads occupy a full row; book view keeps the first page alone.
void CollectPageRows(Vec<FacingRow>& out, int pageCount, int columns, bool bookView, const Vec<u8>& spreadFlags) {
    VecClear(out);
    if (pageCount <= 0) {
        return;
    }
    if (columns < 1) {
        columns = 1;
    }
    VecReserve(out, pageCount);

    int page = 1;
    while (page <= pageCount) {
        FacingRow row = PageRowAt(page, pageCount, columns, bookView, spreadFlags);
        VecAppend(out, row);
        page = row.lastPage + 1;
    }
}

// A page wider than the viewport gets a row to itself. The caller limits
// last to the next cover/spread boundary and the maximum column count.
int AutomaticRowEnd(int first, int last, const Vec<int>& widths, int available, int spacing) {
    int used = widths[first - 1];
    int end = first;
    while (end < last && used > 0 && widths[end] > 0 && widths[end] <= available - used - spacing) {
        used += spacing + widths[end];
        end++;
    }
    return end;
}

// Gaps are device pixels. Each page rounds up independently in PagePixelSize,
// so a zoom even slightly too big makes a page 1px too wide and adds a scrollbar.
float FitColumnZoom(float available, float pageWidth, int columns, int spacing) {
    float width = available;
    if (columns > 1) {
        width = floorf((available - (columns - 1) * spacing) / columns);
    }
    if (width <= 0) {
        return 0;
    }
    float zoom = width / pageWidth;
    return pageWidth * zoom > width ? nextafterf(zoom, 0.f) : zoom;
}

static const FacingRow* FindFacingRow(const Vec<FacingRow>& rows, int pageNo) {
    for (int i = 0; i < len(rows); i++) {
        if (rows[i].firstPage <= pageNo && pageNo <= rows[i].lastPage) {
            return &rows[i];
        }
    }
    return nullptr;
}

void DocumentLayout::Reset(int pageCount) {
    VecReset(pages);
    if (pageCount > 0) {
        VecResize(pages, pageCount);
    }
    canvasSize = {};
    viewPort = {};
    zoomReal = 1;
}

bool DocumentLayout::ValidPageNo(int pageNo) const {
    return pageNo >= 1 && pageNo <= pages.len;
}

DocumentLayoutPage* DocumentLayout::GetPage(int pageNo) {
    return const_cast<DocumentLayoutPage*>(((const DocumentLayout*)this)->GetPage(pageNo));
}

const DocumentLayoutPage* DocumentLayout::GetPage(int pageNo) const {
    if (!ValidPageNo(pageNo)) {
        return nullptr;
    }
    return &pages[pageNo - 1];
}

static SizeF PageSizeAfterRotation(const DocumentLayoutPage* page) {
    SizeF size = page ? page->mediaBox.Size() : SizeF();
    int rotation = NormalizeRotation(page ? page->rotation : 0);
    if (rotation == 90 || rotation == 270) {
        std::swap(size.dx, size.dy);
    }
    return size;
}

// Match engine/tile rounding so zero page spacing leaves no background hairlines.
Size PagePixelSize(SizeF pageSize, float zoom) {
    if (zoom <= 0 || pageSize.dx <= 0 || pageSize.dy <= 0) {
        return {};
    }
    return RectF(0, 0, pageSize.dx * zoom, pageSize.dy * zoom).Round().Size();
}

static int ColumnsForLayout(const DocumentLayoutParams& params) {
    if (IsSingle(params.displayMode)) {
        return 1;
    }
    if (params.columns <= 0) {
        return 2;
    }
    return limitValue(params.columns, 1, kMaxPageColumns);
}

static float ZoomRealFromVirtualForPage(const DocumentLayout& layout, float zoomVirtual, int pageNo) {
    const DocumentLayoutParams& params = layout.params;
    if (zoomVirtual != kZoomFitWidth && zoomVirtual != kZoomFitHeight && zoomVirtual != kZoomFitPage) {
        return zoomVirtual * 0.01f * params.dpiFactor;
    }

    int nCols = ColumnsForLayout(params);
    SizeF row = PageSizeAfterRotation(layout.GetPage(pageNo));
    if (nCols > 1 && params.landscapeAsSpread && PageIsSpread(params.spreadFlags, pageNo)) {
        nCols = 1;
    }

    if (RectF(PointF(), row).IsEmpty()) {
        return 0;
    }

    int areaForPagesDx = layout.viewPort.dx - params.windowMargin.left - params.windowMargin.right;
    int areaForPagesDy = layout.viewPort.dy - params.windowMargin.top - params.windowMargin.bottom;
    if (areaForPagesDx <= 0 || areaForPagesDy <= 0) {
        return 0;
    }

    float zoomX = FitColumnZoom((float)areaForPagesDx, row.dx, nCols, params.pageSpacing.dx);
    float zoomY = FitColumnZoom((float)areaForPagesDy, row.dy, 1, 0);
    if (zoomVirtual == kZoomFitWidth) {
        return zoomX;
    }
    if (zoomVirtual == kZoomFitHeight) {
        return zoomY;
    }
    return (zoomX < zoomY) ? zoomX : zoomY;
}

static void CalcZoomReal(DocumentLayout& layout, float zoomVirtual) {
    bool fitZoom = zoomVirtual == kZoomFitWidth || zoomVirtual == kZoomFitHeight || zoomVirtual == kZoomFitPage;
    if (!layout.params.usePageZooms && !fitZoom) {
        layout.zoomReal = zoomVirtual * 0.01f * layout.params.dpiFactor;
        for (DocumentLayoutPage& page : layout.pages) {
            page.zoomReal = layout.zoomReal;
        }
        return;
    }

    float minZoom = (float)HUGE_VAL;
    for (int pageNo = 1; pageNo <= len(layout.pages); pageNo++) {
        DocumentLayoutPage* page = layout.GetPage(pageNo);
        if (!page->isShown) {
            continue;
        }
        if (!layout.params.usePageZooms) {
            page->zoomReal = ZoomRealFromVirtualForPage(layout, zoomVirtual, pageNo);
        }
        minZoom = std::min(minZoom, page->zoomReal);
    }
    layout.zoomReal = minZoom == (float)HUGE_VAL ? 1 : minZoom;
}

Size FreePanSlack(Size viewPort) {
    return Size(viewPort.dx / 2, viewPort.dy / 2);
}

static void FinishRelayout(DocumentLayout& layout, int canvasDx, int canvasDy, bool isFitContent) {
    const DocumentLayoutParams& params = layout.params;
    Rect& viewPort = layout.viewPort;

    if (canvasDy < viewPort.dy) {
        int offY = (viewPort.dy - canvasDy) / 2;
        for (DocumentLayoutPage& page : layout.pages) {
            if (page.isShown) {
                page.pos.y += offY;
            }
        }
    }

    // Clamp noncontinuous Fit Page to the viewport. Content fit needs margin scroll room.
    if (params.zoomVirtual == kZoomFitPage && !isFitContent && !IsContinuous(params.displayMode)) {
        canvasDy = std::min(canvasDy, viewPort.dy);
        canvasDx = std::min(canvasDx, viewPort.dx);
    }

    // Allow the last page's top to reach the viewport top in continuous mode.
    // PaddingAfterLastPage controls this extra scroll room.
    if (params.paddingAfterLastPage && IsContinuous(params.displayMode) && viewPort.dy > 0) {
        int lastPageTop = -1;
        for (int pageNo = layout.pages.len; pageNo >= 1; pageNo--) {
            DocumentLayoutPage* page = layout.GetPage(pageNo);
            if (page->isShown) {
                lastPageTop = page->pos.y;
                break;
            }
        }
        if (lastPageTop >= 0) {
            int minCanvasDy = lastPageTop + viewPort.dy;
            canvasDy = std::max(canvasDy, minCanvasDy);
        }
    }

    // Free pan adds scroll room, not window margins: fit zooms and navigation stay unchanged.
    if (params.freePan) {
        Size slack = FreePanSlack(viewPort.Size());
        for (DocumentLayoutPage& page : layout.pages) {
            if (page.isShown) {
                page.pos.Offset(slack.dx, slack.dy);
            }
        }
        canvasDx = std::max(canvasDx, viewPort.dx) + (2 * slack.dx);
        canvasDy = std::max(canvasDy, viewPort.dy) + (2 * slack.dy);
    }

    layout.canvasSize = Size(std::max(canvasDx, viewPort.dx), std::max(canvasDy, viewPort.dy));
    viewPort.x = std::min(viewPort.x, layout.canvasSize.dx - viewPort.dx);
    viewPort.y = std::min(viewPort.y, layout.canvasSize.dy - viewPort.dy);
    layout.RecalcVisibleParts();
}

static int CenterCanvasX(DocumentLayout& layout, int& canvasDx) {
    if (canvasDx >= layout.viewPort.dx) {
        return 0;
    }
    layout.viewPort.x = 0;
    int offX = (layout.viewPort.dx - canvasDx) / 2;
    canvasDx = layout.viewPort.dx;
    return offX;
}

static bool CollectAutomaticRows(Vec<FacingRow>& rows, const DocumentLayoutParams& params, int pageCount) {
    if (pageCount == 0 || len(params.automaticRowEnds) != pageCount) {
        return false;
    }
    bool continuous = IsContinuous(params.displayMode);
    int end = continuous ? pageCount : params.startPage;
    for (int first = continuous ? 1 : params.startPage; first <= end;) {
        int last = params.automaticRowEnds[first - 1];
        VecAppend(rows, FacingRow{first, last, false});
        first = last + 1;
    }
    return true;
}

static int RowPixelSize(DocumentLayout& layout, const FacingRow& row, bool stacked) {
    int size = (row.lastPage - row.firstPage) * layout.params.pageSpacing.dx;
    for (int p = row.firstPage; p <= row.lastPage; p++) {
        const Rect& pos = layout.GetPage(p)->pos;
        size += stacked ? pos.dy : pos.dx;
    }
    return size;
}

static int PageCrossSize(const DocumentLayoutPage* page, bool alongX) {
    return alongX ? page->pos.dy : page->pos.dx;
}

static int PageMainSize(const DocumentLayoutPage* page, bool alongX) {
    return alongX ? page->pos.dx : page->pos.dy;
}

static void SetPageCrossPos(DocumentLayoutPage* page, bool alongX, int cross) {
    if (alongX) {
        page->pos.y = cross;
    } else {
        page->pos.x = cross;
    }
}

static int PageCrossPos(const DocumentLayoutPage* page, bool alongX) {
    return alongX ? page->pos.y : page->pos.x;
}

static int RowColumn(const FacingRow& row, int pageNo, int columns, bool cover) {
    int col = cover ? columns - 1 : pageNo - row.firstPage;
    if (col < 0 || col >= columns) {
        return 0;
    }
    return col;
}

static int CrossCanvasSize(const Vec<int>& columnMax, int columns, int spacing, int maxFullRow, bool single,
                           bool packRow, bool landscapeAsSpread) {
    int pagesCross = 0;
    if (single || packRow) {
        pagesCross = maxFullRow;
    } else if (columns == 2) {
        pagesCross = columnMax[0] + spacing + columnMax[1];
    } else {
        int nonEmptyCols = 0;
        for (int col = 0; col < columns; col++) {
            if (columnMax[col] <= 0) {
                continue;
            }
            if (nonEmptyCols > 0) {
                pagesCross += spacing;
            }
            pagesCross += columnMax[col];
            nonEmptyCols++;
        }
    }
    if (landscapeAsSpread) {
        pagesCross = std::max(pagesCross, maxFullRow);
    }
    return pagesCross;
}

static void FillColumnOffsets(Vec<int>& colOff, const Vec<int>& columnMax, int columns, int spacing) {
    VecClear(colOff);
    VecAppendBlanks(colOff, columns);
    if (columns == 2) {
        colOff[1] = columnMax[0] + spacing;
        return;
    }
    int pos = 0;
    int nonEmptyCols = 0;
    for (int col = 0; col < columns; col++) {
        if (columnMax[col] <= 0) {
            continue;
        }
        if (nonEmptyCols > 0) {
            pos += spacing;
        }
        colOff[col] = pos;
        pos += columnMax[col];
        nonEmptyCols++;
    }
}

// Place pages in main/cross coordinates. alongX is the rotated continuous stack:
// rows advance on X and columns sit on Y. Otherwise rows advance on Y.
static void RelayoutPages(DocumentLayout& layout, bool isFitContent, bool alongX, bool flipMain) {
    const DocumentLayoutParams& params = layout.params;
    const int pageCount = layout.pages.len;
    const int columns = ColumnsForLayout(params);
    bool single = IsSingle(params.displayMode);
    bool continuous = IsContinuous(params.displayMode);
    Vec<FacingRow> rows;
    bool automatic = CollectAutomaticRows(rows, params, pageCount);
    bool rowAtStart = !params.landscapeAsSpread || params.stepOnePage;
    if (!alongX && !automatic && !single && rowAtStart && !continuous) {
        VecAppend(rows,
                  PageRowAt(params.startPage, pageCount, columns, IsBookView(params.displayMode), params.spreadFlags));
    } else if (!automatic && !single) {
        Vec<u8> noSpreads;
        CollectPageRows(rows, pageCount, columns, IsBookView(params.displayMode),
                        params.landscapeAsSpread ? params.spreadFlags : noSpreads);
    }

    int startFirst = params.startPage;
    int startLast = params.startPage;
    const FacingRow* startRow = FindFacingRow(rows, params.startPage);
    if (startRow) {
        startFirst = startRow->firstPage;
        startLast = startRow->lastPage;
    }

    for (int pageNo = 1; pageNo <= pageCount; pageNo++) {
        auto& page = layout.pages[pageNo - 1];
        page.pos = {};
        page.isShown = alongX || continuous || (startFirst <= pageNo && pageNo <= startLast);
    }

    int currMain = alongX ? params.windowMargin.left : params.windowMargin.top;
    CalcZoomReal(layout, params.zoomVirtual);

    bool packRow = automatic || params.fitEachRow;
    Vec<int> columnMax;
    VecAppendBlanks(columnMax, columns);
    int maxFullRowCross = 0;
    int nRows = single ? pageCount : len(rows);
    for (int ri = 0; ri < nRows; ri++) {
        FacingRow row = single ? FacingRow{ri + 1, ri + 1, false} : rows[ri];
        if (!layout.GetPage(row.firstPage)->isShown) {
            continue;
        }
        int rowMaxMain = 0;
        bool cover = row.firstPage == row.lastPage && IsBookView(params.displayMode) && row.firstPage == 1;
        for (int pageNo = row.firstPage; pageNo <= row.lastPage; pageNo++) {
            DocumentLayoutPage* page = layout.GetPage(pageNo);
            Size px = PagePixelSize(PageSizeAfterRotation(page), page->zoomReal);
            page->pos.dx = px.dx;
            page->pos.dy = px.dy;
            if (!alongX) {
                page->pos.y = currMain;
            }
            rowMaxMain = single ? PageMainSize(page, alongX) : std::max(rowMaxMain, PageMainSize(page, alongX));
            if (packRow) {
                continue;
            }
            if (single || row.isSpread) {
                maxFullRowCross = std::max(maxFullRowCross, PageCrossSize(page, alongX));
            } else {
                int col = RowColumn(row, pageNo, columns, cover);
                ReportIf(col >= columns);
                columnMax[col] = std::max(columnMax[col], PageCrossSize(page, alongX));
            }
        }
        if (packRow) {
            maxFullRowCross = std::max(maxFullRowCross, RowPixelSize(layout, row, alongX));
        }
        currMain += rowMaxMain + params.pageSpacing.dy;
    }

    int canvasMain =
        currMain + (alongX ? params.windowMargin.right : params.windowMargin.bottom) - params.pageSpacing.dy;

    // facing view with a single page keeps the blank facing page beside it
    if (pageCount == 1 && columns == 2) {
        if (IsBookView(params.displayMode)) {
            columnMax[0] = columnMax[1];
        } else {
            columnMax[1] = columnMax[0];
        }
    }

    int pagesCross = CrossCanvasSize(columnMax, columns, params.pageSpacing.dx, maxFullRowCross, single, packRow,
                                     params.landscapeAsSpread);
    int canvasCross = (alongX ? params.windowMargin.top : params.windowMargin.left) + pagesCross +
                      (alongX ? params.windowMargin.bottom : params.windowMargin.right);

    int offCross = 0;
    if (alongX) {
        if (canvasCross < layout.viewPort.dy) {
            layout.viewPort.y = 0;
            offCross = (layout.viewPort.dy - canvasCross) / 2;
            canvasCross = layout.viewPort.dy;
        }
    } else {
        offCross = CenterCanvasX(layout, canvasCross);
    }

    Vec<int> colOff;
    FillColumnOffsets(colOff, columnMax, columns, params.pageSpacing.dx);

    currMain = alongX ? params.windowMargin.left : params.windowMargin.top;
    for (int ri = 0; ri < nRows; ri++) {
        FacingRow row = single ? FacingRow{ri + 1, ri + 1, false} : rows[ri];
        if (!layout.GetPage(row.firstPage)->isShown) {
            continue;
        }
        bool cover = row.firstPage == row.lastPage && IsBookView(params.displayMode) && row.firstPage == 1;
        int rowMaxMain = 0;
        int pageOffCross = offCross + (alongX ? params.windowMargin.top : params.windowMargin.left);
        if (packRow) {
            int rowSize = RowPixelSize(layout, row, alongX);
            int rowPages = row.lastPage - row.firstPage + 1;
            if (!automatic && cover && (continuous || alongX)) {
                // Keep continuous book view's cover on the right side (left in R2L).
                pageOffCross += std::max(0, std::min((pagesCross + params.pageSpacing.dx) / 2, pagesCross - rowSize));
            } else if (!automatic && !cover && !row.isSpread && rowPages < columns) {
                // Keep partial fixed-column rows aligned with the leading columns
                // instead of centering them.
                if (columns == 2) {
                    pageOffCross += std::max(0, (pagesCross - params.pageSpacing.dx) / 2 - rowSize);
                }
            } else {
                pageOffCross += (pagesCross - rowSize) / 2;
            }
        }
        for (int pageNo = row.firstPage; pageNo <= row.lastPage; pageNo++) {
            DocumentLayoutPage* page = layout.GetPage(pageNo);
            if (alongX) {
                page->pos.x = currMain;
            }
            rowMaxMain = std::max(rowMaxMain, PageMainSize(page, alongX));
            int crossSize = PageCrossSize(page, alongX);
            if (packRow) {
                SetPageCrossPos(page, alongX, pageOffCross);
                pageOffCross += crossSize + params.pageSpacing.dx;
            } else if (single || columns == 1 || row.isSpread || (cover && !continuous && !alongX)) {
                SetPageCrossPos(page, alongX, pageOffCross + ((pagesCross - crossSize) / 2));
            } else {
                int col = RowColumn(row, pageNo, columns, cover);
                int cross = pageOffCross + colOff[col];
                if (!cover && pageNo == row.firstPage) {
                    cross += columnMax[col] - crossSize;
                }
                SetPageCrossPos(page, alongX, cross);
            }
            if (!single && params.displayR2L) {
                SetPageCrossPos(page, alongX, canvasCross - PageCrossPos(page, alongX) - crossSize);
            }
        }
        currMain += rowMaxMain + params.pageSpacing.dy;
    }

    if (!alongX) {
        FinishRelayout(layout, canvasCross, canvasMain, isFitContent);
        return;
    }

    int canvasDx = canvasMain;
    int canvasDy = canvasCross;
    // Shorter than the window: center, and keep every page inside the canvas so the flip stays positive.
    if (canvasDx < layout.viewPort.dx) {
        int offX = (layout.viewPort.dx - canvasDx) / 2;
        canvasDx = layout.viewPort.dx;
        for (DocumentLayoutPage& page : layout.pages) {
            if (page.isShown) {
                page.pos.x += offX;
            }
        }
    }

    if (params.paddingAfterLastPage && layout.viewPort.dx > 0) {
        int lastStart = -1;
        for (int pageNo = pageCount; pageNo >= 1; pageNo--) {
            DocumentLayoutPage* page = layout.GetPage(pageNo);
            if (page->isShown) {
                lastStart = page->pos.x;
                break;
            }
        }
        if (lastStart >= 0) {
            canvasDx = std::max(canvasDx, lastStart + layout.viewPort.dx);
        }
    }

    if (params.freePan) {
        Size slack = FreePanSlack(layout.viewPort.Size());
        for (DocumentLayoutPage& page : layout.pages) {
            if (page.isShown) {
                page.pos.Offset(slack.dx, slack.dy);
            }
        }
        canvasDx = std::max(canvasDx, layout.viewPort.dx) + (2 * slack.dx);
        canvasDy = std::max(canvasDy, layout.viewPort.dy) + (2 * slack.dy);
    }

    // Place ran toward +x. Rotate Right reads the other way, so mirror the canvas.
    if (flipMain) {
        for (DocumentLayoutPage& page : layout.pages) {
            if (!page.isShown || page.pos.dx <= 0) {
                continue;
            }
            page.pos.x = canvasDx - (page.pos.x + page.pos.dx);
        }
    }

    layout.canvasSize = Size(std::max(canvasDx, layout.viewPort.dx), std::max(canvasDy, layout.viewPort.dy));
    Rect& viewPort = layout.viewPort;
    viewPort.x = std::min(viewPort.x, layout.canvasSize.dx - viewPort.dx);
    viewPort.y = std::min(viewPort.y, layout.canvasSize.dy - viewPort.dy);
    layout.RecalcVisibleParts();
}

// Half a turn puts page 1 at the bottom. Padding and free-pan slack flip with it.
static void FlipLayoutY(DocumentLayout& layout) {
    int canvasDy = layout.canvasSize.dy;
    for (DocumentLayoutPage& page : layout.pages) {
        if (!page.isShown || page.pos.dy <= 0) {
            continue;
        }
        page.pos.y = canvasDy - (page.pos.y + page.pos.dy);
    }
    layout.RecalcVisibleParts();
}

void DocumentLayout::Relayout(const DocumentLayoutParams& newParams) {
    if (len(pages) == 0) {
        Reset(0);
        return;
    }

    params = newParams;
    params.rotation = NormalizeRotation(params.rotation);
    params.startPage = limitValue(params.startPage, 1, pages.len);
    if (params.dpiFactor <= 0) {
        params.dpiFactor = 1;
    }
    if (params.zoomVirtual == kZoomFitByOrientation) {
        params.zoomVirtual = params.viewPortSize.dx > params.viewPortSize.dy ? kZoomFitWidth : kZoomFitPage;
    }
    // Content fit uses per-page zoom and must retain scroll room to hide margins.
    // ShrinkToFit stays within page fit and may use its canvas clamp.
    bool isFitContent = params.zoomVirtual == kZoomFitContent || params.zoomVirtual == kZoomFitVisible;
    if (isFitContent || params.zoomVirtual == kZoomShrinkToFit) {
        params.zoomVirtual = kZoomFitPage;
    }

    viewPort = Rect(params.viewPortOffset, params.viewPortSize);

    int rot = params.rotation;
    bool follow = params.scrollFollowsRotation && IsContinuous(params.displayMode);
    if (follow && (rot == 90 || rot == 270)) {
        RelayoutPages(*this, isFitContent, true, rot == 90);
    } else {
        RelayoutPages(*this, isFitContent, false, false);
        if (follow && rot == 180) {
            FlipLayoutY(*this);
        }
    }
}

void DocumentLayout::RecalcVisibleParts() {
    for (DocumentLayoutPage& page : pages) {
        Rect pageRect = page.pos;
        Rect visiblePart = pageRect.Intersect(viewPort);
        page.visibleRatio = 0;
        if (!visiblePart.IsEmpty() && !pageRect.IsEmpty()) {
            page.visibleRatio =
                1.0f * (float)visiblePart.dx * (float)visiblePart.dy / ((float)pageRect.dx * (float)pageRect.dy);
        }
        page.pageOnScreen = pageRect;
        page.pageOnScreen.Offset(-viewPort.x, -viewPort.y);
    }
}

#if IS_DEBUG
// Pure layout checks for the multi-column work (issue #4184). Uses fixed
// 200x400 pages and absolute zoom so no window or engine is needed.
bool DocumentLayout_UnitTestColumns() {
    // rows: 3 columns, book cover, and a landscape spread taking a full row
    Vec<u8> noSpreads;
    Vec<FacingRow> rows;
    CollectPageRows(rows, 8, 3, false, noSpreads);
    if (len(rows) != 3 || rows[0].firstPage != 1 || rows[0].lastPage != 3 || rows[1].firstPage != 4 ||
        rows[1].lastPage != 6 || rows[2].firstPage != 7 || rows[2].lastPage != 8) {
        return false;
    }
    CollectPageRows(rows, 5, 3, true, noSpreads);
    if (len(rows) != 3 || rows[0].firstPage != 1 || rows[0].lastPage != 1 || rows[1].firstPage != 2 ||
        rows[1].lastPage != 4 || rows[2].firstPage != 5 || rows[2].lastPage != 5) {
        return false;
    }
    Vec<u8> spreads;
    VecResize(spreads, 5);
    spreads[0] = 0;
    spreads[1] = 1;
    spreads[2] = 0;
    spreads[3] = 0;
    spreads[4] = 0;
    CollectPageRows(rows, 5, 3, false, spreads);
    if (len(rows) != 3 || rows[0].firstPage != 1 || rows[0].lastPage != 1 || rows[0].isSpread ||
        rows[1].firstPage != 2 || rows[1].lastPage != 2 || !rows[1].isSpread || rows[2].firstPage != 3 ||
        rows[2].lastPage != 5) {
        return false;
    }

    Size vp{800, 600};
    Vec<int> widths;
    for (int w : {200, 300, 280, 900, 200}) {
        VecAppend(widths, w);
    }
    if (AutomaticRowEnd(1, 5, widths, 800, 10) != 3 || AutomaticRowEnd(1, 5, widths, 799, 10) != 2 ||
        AutomaticRowEnd(4, 5, widths, 800, 10) != 4 || AutomaticRowEnd(2, 3, widths, 800, 10) != 3) {
        return false;
    }

    // continuous facing with 3 columns: 3 pages per row, centered in the viewport
    DocumentLayout layout;
    layout.Reset(9);
    for (int pageNo = 1; pageNo <= 9; pageNo++) {
        DocumentLayoutPage* page = layout.GetPage(pageNo);
        page->mediaBox = RectF(0, 0, 200, 400);
    }
    DocumentLayoutParams params;
    params.displayMode = DisplayMode::ContinuousFacing;
    params.viewPortSize = vp;
    params.zoomVirtual = 100;
    params.dpiFactor = 1;
    params.columns = 3;
    params.pageSpacing = Size{10, 10};
    layout.Relayout(params);
    const DocumentLayoutPage* p1 = layout.GetPage(1);
    const DocumentLayoutPage* p2 = layout.GetPage(2);
    const DocumentLayoutPage* p3 = layout.GetPage(3);
    const DocumentLayoutPage* p4 = layout.GetPage(4);
    if (p1->pos.dx != 200 || p1->pos.dy != 400 || p1->pos.x != 90 || p2->pos.x != 300 || p3->pos.x != 510 ||
        p1->pos.y != 0 || p2->pos.y != 0 || p3->pos.y != 0 || p4->pos.x != 90 || p4->pos.y != 410) {
        return false;
    }
    if (layout.canvasSize.dx != 800 || layout.canvasSize.dy != 1220) {
        return false;
    }

    // non-continuous facing starts at the requested page and shows 4 columns
    params.displayMode = DisplayMode::Facing;
    params.columns = 4;
    params.startPage = 2;
    layout.Relayout(params);
    if (layout.GetPage(1)->isShown || !layout.GetPage(2)->isShown || !layout.GetPage(3)->isShown ||
        !layout.GetPage(4)->isShown || !layout.GetPage(5)->isShown || layout.GetPage(6)->isShown) {
        return false;
    }
    if (layout.GetPage(2)->pos.x != 0 || layout.GetPage(3)->pos.x != 210 || layout.GetPage(4)->pos.x != 420 ||
        layout.GetPage(5)->pos.x != 630 || layout.GetPage(2)->pos.y != layout.GetPage(5)->pos.y ||
        layout.canvasSize.dx != 830) {
        return false;
    }

    // one automatic column: pages of different widths are centered
    DocumentLayout oneCol;
    oneCol.Reset(2);
    oneCol.GetPage(1)->mediaBox = RectF(0, 0, 200, 400);
    oneCol.GetPage(2)->mediaBox = RectF(0, 0, 400, 400);
    DocumentLayoutParams oneColParams = params;
    oneColParams.displayMode = DisplayMode::ContinuousFacing;
    oneColParams.columns = 1;
    oneColParams.startPage = 1;
    oneCol.Relayout(oneColParams);
    if (oneCol.GetPage(1)->pos.x != 300 || oneCol.GetPage(2)->pos.x != 200) {
        return false;
    }

    // R2L mirrors the columns across the canvas
    params.displayR2L = true;
    layout.Relayout(params);
    if (layout.GetPage(2)->pos.x != 630 || layout.GetPage(5)->pos.x != 0) {
        return false;
    }
    params.displayR2L = false;

    // rotated continuous layout with 3 columns: pages in a row share x and
    // sit in the three cross-axis slots
    DocumentLayout rotated;
    rotated.Reset(6);
    for (int pageNo = 1; pageNo <= 6; pageNo++) {
        DocumentLayoutPage* page = rotated.GetPage(pageNo);
        page->mediaBox = RectF(0, 0, 200, 400);
        page->rotation = 90;
    }
    params.displayMode = DisplayMode::ContinuousFacing;
    params.columns = 3;
    params.startPage = 1;
    params.rotation = 90;
    params.scrollFollowsRotation = true;
    rotated.Relayout(params);
    const DocumentLayoutPage* r1 = rotated.GetPage(1);
    const DocumentLayoutPage* r2 = rotated.GetPage(2);
    const DocumentLayoutPage* r3 = rotated.GetPage(3);
    const DocumentLayoutPage* r4 = rotated.GetPage(4);
    if (r1->pos.dx != 400 || r1->pos.dy != 200 || r1->pos.x != r2->pos.x || r2->pos.x != r3->pos.x ||
        !(r1->pos.y < r2->pos.y && r2->pos.y < r3->pos.y) || !(r4->pos.x < r1->pos.x) || r4->pos.y != r1->pos.y) {
        return false;
    }

    // fitEachRow in continuous book view keeps the lone cover on the right (left in R2L)
    DocumentLayout bookFit;
    bookFit.Reset(3);
    for (int pageNo = 1; pageNo <= 3; pageNo++) {
        bookFit.GetPage(pageNo)->mediaBox = RectF(0, 0, 200, 400);
    }
    DocumentLayoutParams fitParams;
    fitParams.displayMode = DisplayMode::ContinuousBookView;
    fitParams.viewPortSize = vp;
    fitParams.zoomVirtual = 100;
    fitParams.dpiFactor = 1;
    fitParams.columns = 2;
    fitParams.pageSpacing = Size{10, 10};
    fitParams.fitEachRow = true;
    bookFit.Relayout(fitParams);
    if (bookFit.GetPage(1)->pos.x != bookFit.GetPage(3)->pos.x ||
        !(bookFit.GetPage(2)->pos.x < bookFit.GetPage(1)->pos.x)) {
        return false;
    }
    fitParams.displayR2L = true;
    bookFit.Relayout(fitParams);
    if (bookFit.GetPage(1)->pos.x != bookFit.GetPage(3)->pos.x ||
        !(bookFit.GetPage(1)->pos.x < bookFit.GetPage(2)->pos.x)) {
        return false;
    }

    // fitEachRow in continuous facing keeps a lone last page aligned with column 0
    fitParams.displayMode = DisplayMode::ContinuousFacing;
    fitParams.displayR2L = false;
    bookFit.Relayout(fitParams);
    if (bookFit.GetPage(3)->pos.x != bookFit.GetPage(1)->pos.x) {
        return false;
    }
    return true;
}
#endif
