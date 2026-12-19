/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).
// Smart margins: finding a page's body between its running header and footer.
// The first group of functions is pure (no engine) so it is unit tested; the
// second group reads an engine and is safe to call on a worker thread.

// how much blank page is left above and below the content when trimming, so a
// cropped page still reads as a page rather than as text butted against an edge
constexpr float kSmartMarginPadPt = 6.0f;

// A line of a page's text in page (unrotated, unzoomed) space: the band the
// boxes of its characters span, and a key built from its wording.
struct TextLine {
    float top = 0.0f;
    float bottom = 0.0f;
    // The line's wording reduced to its letters (lower case) and hashed, so the
    // same footer on another page gets the same key whatever its page number
    // or punctuation. A line of digits alone (a page number) gets
    // kPageNumberKey. 0: nothing to compare (a stray mark, punctuation).
    u32 key = 0;
    // while the key is being built
    u32 hash = 2166136261u;
    int nLetters = 0;
    bool hasDigit = false;
};

constexpr u32 kPageNumberKey = 0x9e3779b9u;

// a page's body between its header and footer
struct PageBody {
    float top = 0.0f; // content box of the body, page space
    float bottom = 0.0f;
    // never trim past these (e.g. the rule under a header)
    float limitTop = 0.0f;
    float limitBottom = 0.0f;
    bool hasHeader = false;
    bool hasFooter = false;
};

// a line that repeats word for word at the top / bottom of many pages
struct RepeatedLine {
    u32 key = 0;
    float top = 0.0f;
};

class EngineBase;

// --- pure ---

// Groups per-codepoint boxes into lines, sorted top to bottom. text is UTF-8
// with n codepoints, coords has one box per codepoint (empty for spaces).
void LinesFromCodepoints(Str text, int n, const Rect* coords, Vec<TextLine>& out);

// median gap between consecutive body lines, ignoring the two ends; 0 if unknown
float BodyLineGap(const Vec<TextLine>& lines);

// Document-wide running bands from the lines of the sampled pages (medias are
// their media boxes, same order). *topPt / *bottomPt are the band heights in
// points from the page's top / bottom edge, 0 when there is none.
void DetectRunningBands(const Vec<Vec<TextLine>*>& pages, const Vec<RectF>& medias, float* topPt, float* bottomPt);

// `lines` holds every page's lines back to back; page i's run from starts[i]
// to starts[i + 1]
void FindRepeatedEdgeLines(const Vec<TextLine>& lines, const Vec<int>& starts, bool atBottom, Vec<RepeatedLine>& out);

// a lone line at the very edge of one page, standing off from the rest by a
// gap no body spacing produces (a source URL, a page number)
// gapClear (optional) says whether nothing but text is drawn between page-space
// y0 and y1: a caption under a figure or a heading above one stands off from the
// text lines just as a footer does, but the figure fills the gap
using GapClearFn = bool (*)(void* ctx, float y0, float y1);
bool IsLoneEdgeLine(const Vec<TextLine>& lines, int idx, bool atBottom, const RectF& media,
                    GapClearFn gapClear = nullptr, void* ctx = nullptr);

// Which lines are the page's header and footer. On true, lines[*firstBody..*lastBody]
// is the body; false means leave the page alone.
bool ClassifyPageLines(const Vec<TextLine>& lines, const RectF& media, float hfTopPt, float hfBottomPt,
                       const Vec<RepeatedLine>& repTop, const Vec<RepeatedLine>& repBottom, int* firstBody,
                       int* lastBody, bool* hasHeader, bool* hasFooter, GapClearFn gapClear = nullptr,
                       void* ctx = nullptr);

// --- engine ---

void CollectTextLines(EngineBase* engine, int pageNo, Vec<TextLine>& out);

// samples at most 6 pages; both 0 when the document has no running bands
void DetectRunningHeaderFooter(EngineBase* engine, float* topPt, float* bottomPt);

bool ComputePageBody(EngineBase* engine, int pageNo, const Vec<TextLine>& lines, float hfTopPt, float hfBottomPt,
                     const Vec<RepeatedLine>& repTop, const Vec<RepeatedLine>& repBottom, PageBody* out);

// scanned pages: renders the page at 24 dpi and finds the rows with ink
bool ComputeInkBox(EngineBase* engine, int pageNo, const RectF& media, RectF* out);

// --- background scan and its disk cache ---

// one page's scan result
struct PageTrimInfo {
    RectF contentBox; // empty: blank page or unknown
    PageBody body;    // valid when hasBody
    bool hasBody = false;
};

// A scan of every page of a document: text lines, the document-wide bands (when
// headers are requested), repeated edge lines, then per page the content box
// (ink box for full-bleed scans) and the body. RunTrimScan runs on a worker
// thread; the callbacks are called on it too and must hand over to the UI
// thread themselves. The job is owned by whoever created it.
struct TrimScanJob {
    EngineBase* engine = nullptr; // the creator keeps it alive for the scan
    int nPages = 0;
    bool withHeaders = false;
    // false: don't read or write the disk cache (the content is not the file's)
    bool useCache = true;
    // optional: set (from another thread) to stop the scan early; the results
    // are then incomplete, onDone is still called and nothing is cached
    AtomicInt* cancel = nullptr;
    // results
    float hfTopPt = 0.0f;
    float hfBottomPt = 0.0f;
    Vec<PageTrimInfo> results;
    bool fromCache = false;
    double ms = 0.0;
    // done is out of total; called every few pages
    void (*onProgress)(TrimScanJob*, int done, int total) = nullptr;
    // called once, last; the job's results are complete
    void (*onDone)(TrimScanJob*) = nullptr;
    void* user = nullptr;
};

void RunTrimScan(TrimScanJob* job);

// drops what was remembered on disk for this document
void ForgetTrimCache(Str docPath);
