/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

enum class DisplayMode;

// upper bound for the explicit multi-column page layouts (View / Page Display)
constexpr int kMaxPageColumns = 8;

struct DocumentLayoutMargin {
    int top = 0;
    int right = 0;
    int bottom = 0;
    int left = 0;
};

struct DocumentLayoutPage {
    RectF mediaBox;
    Rect pos;
    Rect pageOnScreen;
    float visibleRatio = 0;
    float zoomReal = 1;
    // the page's own display rotation (DisplayModel::PageRotation)
    int rotation = 0;
    bool isShown = false;
};

struct DocumentLayoutParams {
    DisplayMode displayMode{};
    int startPage = 1;
    Size viewPortSize;
    Point viewPortOffset;
    float zoomVirtual = 100;
    float dpiFactor = 1;
    int rotation = 0;
    bool displayR2L = false;
    bool usePageZooms = false;
    // extra scroll room after last page in continuous view (issue #411)
    bool paddingAfterLastPage = false;
    // continuous rows advance along the rotated down direction (issue #6337)
    bool scrollFollowsRotation = false;
    // comic/image facing and book view: a page wider than it is tall occupies
    // the whole two-page row (issues #1324, #872)
    bool landscapeAsSpread = false;
    // Pages scaled to fit their own row need no alignment with other rows.
    bool fitEachRow = false;
    Vec<u8> spreadFlags;
    // non-continuous facing / book view: the row starts at startPage (#6487)
    bool stepOnePage = false;
    // half a viewport of scroll room around the pages, so any point of a page
    // can be brought to the center of the window
    bool freePan = false;
    DocumentLayoutMargin windowMargin{};
    Size pageSpacing;
    // pages per row in facing / multi-column layouts. 0 uses the mode's
    // default (2 for facing / book view); single page mode is always 1
    int columns = 0;
    // Automatic layout shares row boundaries with navigation. Indexed by page - 1.
    Vec<int> automaticRowEnds;
};

struct FacingRow {
    int firstPage = 1;
    int lastPage = 1;
    bool isSpread = false;
};

// up to `columns` pages in a row, keeping book view's lone cover page and
// rows with a landscape spread on their own
FacingRow PageRowAt(int firstPage, int pageCount, int columns, bool bookView, const Vec<u8>& spreadFlags);
void CollectPageRows(Vec<FacingRow>& out, int pageCount, int columns, bool bookView, const Vec<u8>& spreadFlags);
Size PagePixelSize(SizeF pageSize, float zoom);
int AutomaticRowEnd(int first, int last, const Vec<int>& widths, int available, int spacing);
float FitColumnZoom(float available, float pageWidth, int columns, int spacing);
Size FreePanSlack(Size viewPort);

struct DocumentLayout {
    Vec<DocumentLayoutPage> pages;
    DocumentLayoutParams params;
    Size canvasSize;
    Rect viewPort;
    float zoomReal = 1;

    void Reset(int pageCount);
    bool ValidPageNo(int pageNo) const;
    DocumentLayoutPage* GetPage(int pageNo);
    const DocumentLayoutPage* GetPage(int pageNo) const;
    void Relayout(const DocumentLayoutParams& params);
    void RecalcVisibleParts();
};

#if IS_DEBUG
bool DocumentLayout_UnitTestColumns();
#endif
