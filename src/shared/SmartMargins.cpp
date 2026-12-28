/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).

// A running header or footer is a line of text that sits by itself at the top
// or bottom of most pages: a page number, a chapter title, a book title. The
// engine's content box counts it as content, so smart margins would keep the
// whole band even though it carries nothing the reader is reading. Detecting
// it needs more than one page: a single page cannot tell a header apart from
// the first line of a paragraph.

#include "base/Base.h"
#include "base/Win.h"
#include "base/Pixmap.h"
#include "base/Crypto.h"
#include "base/File.h"
#include "base/Timer.h"
#include "base/DirScan.h"

#include <cmath>

#include "gui/UIModels.h"
#include "AppTools.h"
#include "EngineBase.h"
#include "SmartMargins.h"

// the same footer on another page must get the same key: all that matters is
// that this is deterministic and portable (the file also builds for macOS and
// Linux), not that it is a full Unicode case mapping
static bool IsLetterCodepoint(int c) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
        return true;
    }
    if (c < 0xC0) {
        return c == 0xAA || c == 0xB5 || c == 0xBA;
    }
    if (c == 0xD7 || c == 0xF7) {
        return false;
    }
    return c <= 0x24F ||                   // Latin-1, Latin Extended-A/B
           (c >= 0x370 && c <= 0x3FF) ||   // Greek
           (c >= 0x400 && c <= 0x52F) ||   // Cyrillic
           (c >= 0x531 && c <= 0x587) ||   // Armenian
           (c >= 0x5D0 && c <= 0x5EA) ||   // Hebrew
           (c >= 0x620 && c <= 0x64A) ||   // Arabic
           (c >= 0x900 && c <= 0xDFF) ||   // Indic scripts
           (c >= 0xE00 && c <= 0xE7F) ||   // Thai
           (c >= 0x1E00 && c <= 0x1FFF) || // Latin Extended Additional, Greek Extended
           (c >= 0x3040 && c <= 0x30FF) || // kana
           (c >= 0x4E00 && c <= 0x9FFF) || // CJK
           (c >= 0xAC00 && c <= 0xD7A3);   // Hangul
}

static int LowerCodepoint(int c) {
    if (c >= 'A' && c <= 'Z') {
        return c + 32;
    }
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) {
        return c + 32;
    }
    if (c >= 0x100 && c <= 0x17F) {
        // pairs of upper (even) and lower (odd) case, with a few exceptions
        // that only cost us a missed match
        return (c & 1) ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3A9) {
        return c + 32;
    }
    if (c >= 0x410 && c <= 0x42F) {
        return c + 32;
    }
    if (c >= 0x400 && c <= 0x40F) {
        return c + 80;
    }
    return c;
}

static void AddToLineKey(TextLine& line, int c) {
    if (c <= 0) {
        return;
    }
    if (c >= '0' && c <= '9') {
        line.hasDigit = true;
        return;
    }
    if (!IsLetterCodepoint(c)) {
        return;
    }
    int lower = LowerCodepoint(c);
    line.hash = (line.hash ^ (u32)lower) * 16777619u; // FNV-1a
    line.nLetters++;
}

static void FinishLineKey(TextLine& line) {
    if (line.nLetters >= 2) {
        line.key = line.hash ? line.hash : 1;
    } else if (line.nLetters == 0 && line.hasDigit) {
        line.key = kPageNumberKey;
    }
}

// Two candidate bands are "the same header" when they sit at the same height.
// Wording is deliberately NOT compared: in a book divided into sections the
// running header carries the section's name, so it reads differently on every
// sampled page while being the same header throughout.
constexpr float kBandTol = 3.0f;

static bool SameBand(const TextLine& a, const TextLine& b) {
    return fabsf(a.top - b.top) <= kBandTol && fabsf(a.bottom - b.bottom) <= kBandTol;
}

// more than wstr::IsWs(): also control characters and the zero-width space
static bool IsSpaceCodepoint(int c) {
    return (c > 0 && c <= ' ') || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200B) || c == 0x202F ||
           c == 0x205F || c == 0x3000;
}

// Group a page's per-codepoint boxes into lines. Boxes whose vertical spans
// overlap belong to the same line. Spaces are dropped so they do not become a
// line of their own: most have an empty box, but some documents set stray
// spaces in a tiny font below the footer.
void LinesFromCodepoints(Str text, int n, const Rect* coords, Vec<TextLine>& out) {
    if (!coords || !text.s) {
        return;
    }
    int byteIdx = 0; // the text is UTF-8, walked in step with the boxes
    for (int i = 0; i < n; i++) {
        int c = byteIdx < text.len ? Utf8CodepointNext(text, byteIdx) : 0;
        Rect r = coords[i];
        if (r.dy <= 0 || r.dx <= 0 || IsSpaceCodepoint(c)) {
            continue;
        }
        float top = (float)r.y;
        float bottom = (float)(r.y + r.dy);
        TextLine* into = nullptr;
        for (int j = 0; j < len(out); j++) {
            TextLine& line = out[j];
            // any vertical overlap at all: superscripts and accents ride along
            if (top < line.bottom && bottom > line.top) {
                line.top = std::min(line.top, top);
                line.bottom = std::max(line.bottom, bottom);
                into = &line;
                break;
            }
        }
        if (!into) {
            TextLine line;
            line.top = top;
            line.bottom = bottom;
            VecAppend(out, line);
            into = &VecLast(out);
        }
        AddToLineKey(*into, c);
    }
    // sorted top-down, so the first and last entries are the candidate bands
    VecSort(out, [](const TextLine* a, const TextLine* b) -> int {
        float d = a->top != b->top ? a->top - b->top : a->bottom - b->bottom;
        return d < 0 ? -1 : (d > 0 ? 1 : 0);
    });
    // A line grows after it was created, so two lines can end up overlapping: a
    // URL beside a two-line copyright notice. The gap above the last one was
    // then negative and the footer was not found.
    int nLines = 0;
    for (int i = 0; i < len(out); i++) {
        if (nLines > 0 && out[i].top < out[nLines - 1].bottom) {
            TextLine& into = out[nLines - 1];
            into.bottom = std::max(into.bottom, out[i].bottom);
            into.hash = (into.hash * 16777619u) ^ out[i].hash;
            into.nLetters += out[i].nLetters;
            into.hasDigit = into.hasDigit || out[i].hasDigit;
            continue;
        }
        out[nLines++] = out[i];
    }
    if (nLines < len(out)) {
        VecRemoveAtN(out, nLines, len(out) - nLines);
    }
    for (int i = 0; i < nLines; i++) {
        FinishLineKey(out[i]);
    }
}

// A candidate band has to be separated from the body by a gap noticeably larger
// than the line spacing in the body itself, or every first line of every
// paragraph would qualify.
float BodyLineGap(const Vec<TextLine>& lines) {
    if (len(lines) < 3) {
        return 0.0f;
    }
    // the median gap between consecutive body lines, ignoring the two ends
    Vec<float> gaps;
    for (int i = 2; i < len(lines) - 1; i++) {
        VecAppend(gaps, lines[i].top - lines[i - 1].bottom);
    }
    if (len(gaps) == 0) {
        return 0.0f;
    }
    VecSort(gaps, [](const float* a, const float* b) -> int {
        float d = *a - *b;
        return d < 0 ? -1 : (d > 0 ? 1 : 0);
    });
    return gaps[len(gaps) / 2];
}

// The band the most pages agree on wins, rather than whichever page happened to
// be sampled first - one odd page must not lock out the real header. "Most
// pages", not "some", so a lone pull quote or a single chapter title never
// crops the whole book.
static bool ModalBand(const Vec<TextLine>& cands, int nSampled, TextLine* out) {
    int best = 0;
    for (int i = 0; i < len(cands); i++) {
        int n = 0;
        for (int j = 0; j < len(cands); j++) {
            if (SameBand(cands[i], cands[j])) {
                n++;
            }
        }
        if (n > best) {
            best = n;
            *out = cands[i];
        }
    }
    return best * 2 > nSampled;
}

void DetectRunningBands(const Vec<Vec<TextLine>*>& pages, const Vec<RectF>& medias, float* topPt, float* bottomPt) {
    *topPt = 0.0f;
    *bottomPt = 0.0f;
    // every sampled page's candidate band, where the page had one
    Vec<TextLine> headerCands;
    Vec<TextLine> footerCands;
    int sampled = 0;
    for (int p = 0; p < len(pages) && p < len(medias); p++) {
        const Vec<TextLine>& lines = *pages[p];
        const RectF& media = medias[p];
        if (media.IsEmpty()) {
            continue;
        }
        if (len(lines) < 4) {
            continue; // a title page or a plate: not enough body to judge
        }
        sampled++;
        float bodyGap = BodyLineGap(lines);
        // a header has to stand off by more than one blank body line
        float minGap = std::max(bodyGap * 1.8f, 6.0f);

        const TextLine& first = lines[0];
        float firstGap = lines[1].top - first.bottom;
        // near the top edge, not a heading halfway down the page
        bool nearTop = (first.top - media.y) < media.dy * 0.14f;
        // and running-header sized: a section title or a slide heading is set
        // large, a running header is one small line
        bool thinTop = (first.bottom - first.top) <= media.dy * 0.06f;
        if (firstGap >= minGap && nearTop && thinTop) {
            VecAppend(headerCands, first);
        }

        const TextLine& last = lines[len(lines) - 1];
        float lastGap = last.top - lines[len(lines) - 2].bottom;
        bool nearBottom = (media.y + media.dy - last.bottom) < media.dy * 0.14f;
        bool thinBottom = (last.bottom - last.top) <= media.dy * 0.06f;
        if (lastGap >= minGap && nearBottom && thinBottom) {
            VecAppend(footerCands, last);
        }
    }
    if (sampled < 2) {
        return;
    }
    // bands are measured against the first sampled page's media box
    RectF media0;
    for (int p = 0; p < len(medias); p++) {
        if (!medias[p].IsEmpty()) {
            media0 = medias[p];
            break;
        }
    }
    TextLine band;
    if (ModalBand(headerCands, sampled, &band)) {
        *topPt = band.bottom - media0.y;
    }
    if (ModalBand(footerCands, sampled, &band)) {
        *bottomPt = media0.y + media0.dy - band.top;
    }
}

// A lone line at the very edge of one page, standing off from the rest by a
// gap no body spacing produces: a source URL under a hymn, a page number, a
// date line. The document-wide pass needs most sampled pages to agree on a
// band, and a book whose pages vary in layout (a Menaion, where one page ends
// with a URL and the next with nothing) never reaches that agreement - so each
// page is also judged on its own, with stricter thresholds since there is no
// second page to confirm it against.
bool IsLoneEdgeLine(const Vec<TextLine>& lines, int idx, bool atBottom, const RectF& media, GapClearFn gapClear,
                    void* ctx) {
    int n = len(lines);
    if (n < 3 || idx < 0 || idx >= n) {
        return false;
    }
    if (atBottom ? idx != n - 1 : idx != 0) {
        return false;
    }
    const TextLine& line = lines[idx];
    const TextLine& neighbor = atBottom ? lines[idx - 1] : lines[idx + 1];
    float gap = atBottom ? line.top - neighbor.bottom : neighbor.top - line.bottom;
    float bodyGap = BodyLineGap(lines);
    float minGap = std::max(bodyGap * 2.0f, 8.0f);
    float edgeDist = atBottom ? (media.y + media.dy - line.bottom) : (line.top - media.y);
    bool nearEdge = edgeDist < media.dy * 0.12f;
    bool thin = (line.bottom - line.top) <= media.dy * 0.05f;
    if (!(gap >= minGap && nearEdge && thin)) {
        return false;
    }
    if (gapClear) {
        float y0 = atBottom ? neighbor.bottom : line.bottom;
        float y1 = atBottom ? line.top : neighbor.top;
        if (!gapClear(ctx, y0, y1)) {
            return false;
        }
    }
    return true;
}

// A line that repeats - the same wording at the same height - as the first (or
// last) line of many pages is a running header (footer), however little it
// stands off from the body. The band detection wants a gap wider than the
// body's line spacing, which a page of music never shows: its text is lyrics,
// with whole staves between the lines, so a copyright footer 30pt under the
// last line looked like one more line of lyrics. Wording is compared here, so
// the pages need not all agree: a quarter of them is enough (and at least
// two), which also covers footers only on odd or on even pages, and a URL
// under some hymns of a Menaion but not others.
// A footer can have more than one line (a URL above a copyright notice), so the
// few lines nearest the edge are all candidates.
constexpr int kMaxRepeatedEdgeLines = 3;

void FindRepeatedEdgeLines(const Vec<TextLine>& lines, const Vec<int>& starts, bool atBottom, Vec<RepeatedLine>& out) {
    struct Cand {
        u32 key;
        float top;
        int count;
    };
    Vec<Cand> cands;
    int nPagesWithText = 0;
    for (int p = 0; p + 1 < len(starts); p++) {
        int b = starts[p];
        int e = starts[p + 1];
        if (e - b < 2) {
            continue;
        }
        nPagesWithText++;
        int nEdge = std::min(kMaxRepeatedEdgeLines, e - b - 1);
        for (int k = 0; k < nEdge; k++) {
            const TextLine& l = atBottom ? lines[e - 1 - k] : lines[b + k];
            if (l.key == 0) {
                continue;
            }
            bool found = false;
            for (int i = 0; i < len(cands); i++) {
                Cand& c = cands[i];
                if (c.key == l.key && fabsf(c.top - l.top) <= kBandTol) {
                    c.count++;
                    found = true;
                    break;
                }
            }
            if (!found) {
                VecAppend(cands, Cand{l.key, l.top, 1});
            }
        }
    }
    int minPages = std::max(2, (nPagesWithText + 3) / 4);
    for (int i = 0; i < len(cands); i++) {
        if (cands[i].count >= minPages) {
            VecAppend(out, RepeatedLine{cands[i].key, cands[i].top});
        }
    }
}

static bool IsRepeatedLine(const TextLine& line, const Vec<RepeatedLine>& repeated) {
    for (int i = 0; i < len(repeated); i++) {
        if (repeated[i].key == line.key && fabsf(repeated[i].top - line.top) <= kBandTol) {
            return true;
        }
    }
    return false;
}

// Detection says whether this document has running bands at all; this says
// whether THIS page carries one, and which lines are its body. Both halves
// matter: trimming only to the header band would leave the whole gap between
// the last body line and the footer, and trimming a page that has no header
// would eat whatever sits above its first line - a plate, a title ornament.
bool ClassifyPageLines(const Vec<TextLine>& lines, const RectF& media, float hfTopPt, float hfBottomPt,
                       const Vec<RepeatedLine>& repTop, const Vec<RepeatedLine>& repBottom, int* firstBody,
                       int* lastBody, bool* hasHeader, bool* hasFooter, GapClearFn gapClear, void* ctx) {
    *firstBody = -1;
    *lastBody = -1;
    *hasHeader = false;
    *hasFooter = false;
    if (media.IsEmpty() || len(lines) < 2) {
        return false; // no body to speak of: leave this page alone
    }
    // a little slack, so a header that sits a point lower on one page than on
    // the sampled ones is still recognised as the header
    constexpr float kBandSlack = 2.0f;
    float headerBottom = media.y + hfTopPt + kBandSlack;
    float footerTop = media.y + media.dy - hfBottomPt - kBandSlack;
    int n = len(lines);
    int first = -1;
    int last = -1;
    for (int i = 0; i < n; i++) {
        bool isHeader = hfTopPt > 0.0f && lines[i].bottom <= headerBottom;
        bool isFooter = hfBottomPt > 0.0f && lines[i].top >= footerTop;
        if (isHeader) {
            *hasHeader = true;
            continue;
        }
        if (isFooter) {
            *hasFooter = true;
            continue;
        }
        if (first < 0) {
            first = i;
        }
        last = i;
    }
    // the lines repeated word for word at the top / bottom of many pages, from
    // the edge inwards
    if (!*hasHeader && first == 0) {
        while (first < kMaxRepeatedEdgeLines && first < last && IsRepeatedLine(lines[first], repTop)) {
            *hasHeader = true;
            first++;
        }
    }
    if (!*hasFooter && last == n - 1) {
        while (n - 1 - last < kMaxRepeatedEdgeLines && last > first && IsRepeatedLine(lines[last], repBottom)) {
            *hasFooter = true;
            last--;
        }
    }
    // this page's own lone edge lines, where the document-wide bands did not
    // account for them (or the document has none)
    if (!*hasHeader && first >= 0 && IsLoneEdgeLine(lines, first, false, media, gapClear, ctx)) {
        *hasHeader = true;
        first++;
    }
    if (!*hasFooter && last > first && IsLoneEdgeLine(lines, last, true, media, gapClear, ctx)) {
        *hasFooter = true;
        last--;
    }
    if (first < 0 || last < first) {
        return false; // the whole page looked like header/footer: do not crop it
    }
    *firstBody = first;
    *lastBody = last;
    return true;
}

// --- engine ---

void CollectTextLines(EngineBase* engine, int pageNo, Vec<TextLine>& out) {
    // the engine caches this, so re-laying out a page does not re-extract it
    int nCodepoints = 0; // GetTextForPage reports codepoints, one per coords entry
    Rect* coords = nullptr;
    Str text = engine->GetTextForPage(pageNo, &nCodepoints, &coords);
    LinesFromCodepoints(text, nCodepoints, coords, out);
}

void DetectRunningHeaderFooter(EngineBase* engine, float* topPt, float* bottomPt) {
    *topPt = 0.0f;
    *bottomPt = 0.0f;
    int nPages = engine ? engine->PageCount() : 0;
    if (nPages < 3) {
        return; // nothing to compare against
    }
    // sample rather than read every page: text extraction is not cheap
    constexpr int kMaxSamples = 6;
    int step = std::max(1, nPages / kMaxSamples);
    Vec<Vec<TextLine>*> pages;
    Vec<RectF> medias;
    int sampled = 0;
    for (int pageNo = 1; pageNo <= nPages && sampled < kMaxSamples; pageNo += step) {
        RectF media = engine->PageMediabox(pageNo);
        if (media.IsEmpty()) {
            continue;
        }
        Vec<TextLine>* lines = new Vec<TextLine>();
        CollectTextLines(engine, pageNo, *lines);
        VecAppend(pages, lines);
        VecAppend(medias, media);
        sampled++;
    }
    DetectRunningBands(pages, medias, topPt, bottomPt);
    for (int i = 0; i < len(pages); i++) {
        delete pages[i];
    }
}

struct GapCheckCtx {
    EngineBase* engine;
    int pageNo;
    RectF media;
};

// nothing but a hairline (a rule) is drawn in the gap
static bool EngineGapClear(void* p, float y0, float y1) {
    auto* c = (GapCheckCtx*)p;
    constexpr float kTol = 1.0f;
    constexpr float kMaxRuleDy = 6.0f;
    if (y1 - y0 <= 2 * kTol) {
        return true;
    }
    RectF drawn =
        c->engine->PageContentBoxWithin(c->pageNo, RectF{c->media.x, y0 + kTol, c->media.dx, y1 - y0 - 2 * kTol});
    return drawn.IsEmpty() || drawn.dy <= kMaxRuleDy;
}

bool ComputePageBody(EngineBase* engine, int pageNo, const Vec<TextLine>& lines, float hfTopPt, float hfBottomPt,
                     const Vec<RepeatedLine>& repTop, const Vec<RepeatedLine>& repBottom, PageBody* out) {
    *out = PageBody();
    RectF media = engine->PageMediabox(pageNo);
    int first, last;
    bool hasHeader, hasFooter;
    GapCheckCtx gapCtx{engine, pageNo, media};
    if (!ClassifyPageLines(lines, media, hfTopPt, hfBottomPt, repTop, repBottom, &first, &last, &hasHeader, &hasFooter,
                           EngineGapClear, &gapCtx)) {
        return false;
    }
    out->hasHeader = hasHeader;
    out->hasFooter = hasFooter;
    int n = len(lines);
    // The body is what the page draws between the header and the footer -
    // drawings as well as text. Cropping to the text lines alone cut the staff
    // off the top of a page of music, whose first text is the lyrics under it.
    float regionTop = media.y;
    float regionBottom = media.y + media.dy;
    for (int i = 0; i < first; i++) {
        regionTop = std::max(regionTop, lines[i].bottom + 0.5f);
    }
    for (int i = last + 1; i < n; i++) {
        regionBottom = std::min(regionBottom, lines[i].top - 0.5f);
    }
    if (regionBottom <= regionTop) {
        return false;
    }
    RectF region{media.x, regionTop, media.dx, regionBottom - regionTop};
    RectF body = engine->PageContentBoxWithin(pageNo, region);
    if (body.IsEmpty()) {
        return false;
    }
    float limitTop = regionTop;
    float limitBottom = regionBottom;
    // A rule under a header (over a footer) goes with it: a thin drawing on its
    // own at the edge of the body, with a clear gap before what follows. Kept
    // as body it held the crop at the rule, and the padding around the body
    // brought half the header's text back into view. The strip is generous
    // because a stroked line's box is padded for its joins; it only counts if
    // no text line falls in it, so a small first line of text is never taken
    // for a rule.
    constexpr float kRuleDy = 8.0f;
    constexpr float kRuleGap = 2.0f;
    if (hasHeader) {
        float ruleBottom = body.y + kRuleDy;
        float bodyBottom = body.y + body.dy;
        bool noText = lines[first].top >= ruleBottom;
        RectF rest =
            engine->PageContentBoxWithin(pageNo, RectF{media.x, ruleBottom, media.dx, bodyBottom - ruleBottom});
        if (noText && !rest.IsEmpty() && rest.y >= ruleBottom + kRuleGap) {
            limitTop = ruleBottom;
            body = RectF{body.x, rest.y, body.dx, bodyBottom - rest.y};
        }
    }
    if (hasFooter) {
        float ruleTop = body.y + body.dy - kRuleDy;
        bool noText = lines[last].bottom <= ruleTop;
        RectF rest = engine->PageContentBoxWithin(pageNo, RectF{media.x, body.y, media.dx, ruleTop - body.y});
        if (noText && !rest.IsEmpty() && rest.y + rest.dy <= ruleTop - kRuleGap) {
            limitBottom = ruleTop;
            body.dy = rest.y + rest.dy - body.y;
        }
    }
    out->top = body.y;
    out->bottom = body.y + body.dy;
    out->limitTop = limitTop;
    out->limitBottom = limitBottom;
    return true;
}

// --- scanned pages ---
// A scanned book is one image per page, and the image covers the whole page:
// what the page draws says nothing about where its margins end, and there is
// no text to read either. The page is rendered small (a few milliseconds) and
// the ink is found in the pixels instead.

// the size the page is rendered at to look for ink; enough to see a line of
// text, small enough to be cheap on a book of hundreds of pages
constexpr float kInkScanDpi = 24.0f;
// a row counts as inked when this much of its width is darker than the paper
constexpr float kInkRowFraction = 0.01f;

bool ComputeInkBox(EngineBase* engine, int pageNo, const RectF& media, RectF* out) {
    if (media.IsEmpty()) {
        return false;
    }
    RenderPageArgs args(pageNo, kInkScanDpi / 72.0f, 0);
    // the engine can hand back an 8-bit palette DIB or 24bpp pixels:
    // PixmapToBgra makes them BGRA8 (and takes the original)
    Pixmap* pix = PixmapToBgra(engine->RenderPage(args));
    if (!pix || !pix->data || pix->format != PixmapFormat::BGRA8 || pix->width < 8 || pix->height < 8) {
        FreePixmap(pix);
        return false;
    }
    int w = pix->width;
    int h = pix->height;
    int bpp = PixmapBytesPerPixel(pix->format);
    // the paper's own shade, so a grey or yellowed scan is not all "ink": the
    // brightness nine tenths of the pixels are below
    Vec<u8> lum;
    VecReserve(lum, w * h);
    for (int y = 0; y < h; y++) {
        const u8* row = pix->data + (size_t)y * pix->stride;
        for (int x = 0; x < w; x++) {
            const u8* p = row + (size_t)x * bpp;
            VecAppend(lum, (u8)((p[0] * 29 + p[1] * 150 + p[2] * 77) >> 8)); // B, G, R
        }
    }
    FreePixmap(pix);
    Vec<u8> sorted = lum;
    VecSort(sorted, [](const u8* a, const u8* b) -> int { return (int)*a - (int)*b; });
    int paper = sorted[(int)(len(sorted) * 0.9)];
    int threshold = std::max(24, paper - 48);
    int minDark = std::max(2, (int)(w * kInkRowFraction));

    int top = -1;
    int bottom = -1;
    int left = w;
    int right = -1;
    for (int y = 0; y < h; y++) {
        int dark = 0;
        int rowLeft = w;
        int rowRight = -1;
        for (int x = 0; x < w; x++) {
            if (lum[y * w + x] < threshold) {
                dark++;
                rowLeft = std::min(rowLeft, x);
                rowRight = std::max(rowRight, x);
            }
        }
        if (dark >= minDark) {
            if (top < 0) {
                top = y;
            }
            bottom = y;
            left = std::min(left, rowLeft);
            right = std::max(right, rowRight);
        }
    }
    if (top < 0 || bottom <= top) {
        return false; // a blank page: leave it alone
    }
    // one pixel of slack, so a stroke's faint edge is not clipped
    float sx = media.dx / (float)w;
    float sy = media.dy / (float)h;
    float y0 = media.y + std::max(0, top - 1) * sy;
    float y1 = media.y + std::min(h, bottom + 2) * sy;
    float x0 = media.x + std::max(0, left - 1) * sx;
    float x1 = media.x + std::min(w, right + 2) * sx;
    *out = RectF{x0, y0, std::max(1.0f, x1 - x0), std::max(1.0f, y1 - y0)};
    return true;
}

// --- background scan and its disk cache ---

// Reading every page of a 600-page scan takes tens of seconds and nothing about
// the result changes until the file does, so it is kept on disk keyed by the
// document's path, size and modification time. Anything that doesn't match is a
// miss and the scan runs as usual.
constexpr u32 kTrimCacheMagic = 0x314d5254; // "TRM1"
// 2: finds more headers and footers (overlapping lines, stray spaces, several lines)
constexpr u32 kTrimCacheVersion = 2;

struct TrimCacheHeader {
    u32 magic;
    u32 version;
    u32 entrySize; // sizeof(PageTrimInfo): a layout change invalidates the file
    i32 nPages;
    u32 flags; // bit 0: the running header / footer pass was part of the scan
    float hfTopPt;
    float hfBottomPt;
};

static TempStr TrimCachePathTemp(Str docPath, bool withHeaders) {
    if (!len(docPath)) {
        return {};
    }
    i64 size = file::GetSize(docPath);
    u64 mtime = FileTimeToU64(file::GetModificationTime(docPath));
    if (size < 0) {
        return {};
    }
    TempStr dir = GetPathInAppDataDirTemp(StrL("trim-cache"));
    if (!len(dir)) {
        return {};
    }
    // a scan without the headers pass must not replace one with it
    TempStr key = fmt("%s|%lld|%llu|%d", docPath, (long long)size, (unsigned long long)mtime, (int)withHeaders);
    u8 digest[16];
    CalcMD5Digest(key, digest);
    TempStr hex = str::MemToHexTemp(Str((const char*)digest, dimofi(digest)));
    return path::JoinTemp(dir, str::JoinTemp(hex, StrL(".bin")));
}

static bool LoadTrimCache(TrimScanJob* job) {
    if (!job->useCache) {
        return false;
    }
    TempStr cachePath = TrimCachePathTemp(job->engine->FilePath(), job->withHeaders);
    if (!len(cachePath)) {
        return false;
    }
    Str data = file::ReadFile(cachePath);
    if (!data.s) {
        return false;
    }
    defer {
        str::Free(data);
    };
    int n = job->nPages;
    if ((i64)len(data) != (i64)sizeof(TrimCacheHeader) + (i64)n * (i64)sizeof(PageTrimInfo)) {
        return false;
    }
    TrimCacheHeader h;
    memcpy(&h, data.s, sizeof(h));
    u32 flags = job->withHeaders ? 1 : 0;
    if (h.magic != kTrimCacheMagic || h.version != kTrimCacheVersion || h.entrySize != (u32)sizeof(PageTrimInfo) ||
        h.nPages != n || h.flags != flags) {
        return false;
    }
    job->hfTopPt = h.hfTopPt;
    job->hfBottomPt = h.hfBottomPt;
    const char* p = data.s + sizeof(h);
    for (int i = 0; i < n; i++) {
        PageTrimInfo e;
        memcpy(&e, p + (size_t)i * sizeof(e), sizeof(e));
        VecAppend(job->results, e);
    }
    return true;
}

static void SaveTrimCache(TrimScanJob* job) {
    if (!job->useCache) {
        return;
    }
    TempStr cachePath = TrimCachePathTemp(job->engine->FilePath(), job->withHeaders);
    if (!len(cachePath) || len(job->results) != job->nPages) {
        return;
    }
    TrimCacheHeader h{};
    h.magic = kTrimCacheMagic;
    h.version = kTrimCacheVersion;
    h.entrySize = (u32)sizeof(PageTrimInfo);
    h.nPages = job->nPages;
    h.flags = job->withHeaders ? 1 : 0;
    h.hfTopPt = job->hfTopPt;
    h.hfBottomPt = job->hfBottomPt;
    size_t total = sizeof(h) + (size_t)job->nPages * sizeof(PageTrimInfo);
    AutoFree buf(AllocArray<char>((int)total));
    if (!buf) {
        return;
    }
    memcpy(buf.Get(), &h, sizeof(h));
    for (int i = 0; i < job->nPages; i++) {
        memcpy(buf.Get() + sizeof(h) + (size_t)i * sizeof(PageTrimInfo), &job->results[i], sizeof(PageTrimInfo));
    }
    if (!dir::CreateForFile(cachePath)) {
        return;
    }
    // a temp file renamed over the cache: a reader never sees half a file
    TempStr tmpPath = str::JoinTemp(cachePath, StrL(".tmp"));
    if (file::WriteFile(tmpPath, Str(buf.Get(), (int)total))) {
        if (!file::RenameReplace(cachePath, tmpPath)) {
            file::Delete(tmpPath);
        }
    }
}

void ForgetTrimCache(Str docPath) {
    for (int withHeaders = 0; withHeaders < 2; withHeaders++) {
        TempStr cachePath = TrimCachePathTemp(docPath, withHeaders != 0);
        if (len(cachePath)) {
            file::Delete(cachePath);
        }
    }
}

// Cache files nobody wrote for 60 days are dropped, and no more than 200 are
// kept (the oldest go). Once per process run, on the scan's worker.
static void PruneTrimCache() {
    static AtomicInt done = 0;
    if (AtomicIntInc(&done) != 1) {
        return;
    }
    constexpr int kMaxFiles = 200;
    constexpr i64 kMaxAgeSec = (i64)60 * 24 * 3600;
    TempStr dir = GetPathInAppDataDirTemp(StrL("trim-cache"));
    if (!len(dir) || !dir::Exists(dir)) {
        return;
    }
    struct Entry {
        TempStr path;
        u64 time;
    };
    Vec<Entry> entries;
    DirIter di{dir};
    for (DirIterEntry* de : di) {
        VecAppend(entries, Entry{str::DupTemp(de->filePath), FileTimeToU64(de->modificationTime)});
    }
    VecSort(entries,
            [](const Entry* a, const Entry* b) -> int { return a->time < b->time ? 1 : (a->time > b->time ? -1 : 0); });
    for (int i = 0; i < len(entries); i++) {
        i64 ageSec = FileAgeSec(FileTimeFromU64(entries[i].time));
        if (ageSec > kMaxAgeSec || i >= kMaxFiles) {
            file::Delete(entries[i].path);
        }
    }
}

static bool TrimScanCancelled(TrimScanJob* job) {
    return job->cancel && AtomicIntGet(job->cancel) != 0;
}

void RunTrimScan(TrimScanJob* job) {
    auto timer = TimeGet();
    EngineBase* engine = job->engine;
    int nPages = job->nPages;
    PruneTrimCache();
    if (LoadTrimCache(job)) {
        job->fromCache = true;
        job->ms = TimeSinceInMs(timer);
        if (job->onProgress) {
            job->onProgress(job, nPages, nPages);
        }
        job->onDone(job);
        return;
    }
    if (TrimScanCancelled(job)) {
        job->onDone(job);
        return;
    }
    if (job->withHeaders) {
        DetectRunningHeaderFooter(engine, &job->hfTopPt, &job->hfBottomPt);
    }
    constexpr int kProgressEvery = 20;
    int total = 2 * nPages; // the text of every page, then every page's body
    // every page's lines first: the repeated header / footer lines can only be
    // told once all of them are known
    Vec<TextLine> allLines;
    Vec<int> starts;
    for (int pageNo = 1; pageNo <= nPages; pageNo++) {
        if (TrimScanCancelled(job)) {
            job->onDone(job);
            return;
        }
        VecAppend(starts, len(allLines));
        Vec<TextLine> lines;
        CollectTextLines(engine, pageNo, lines);
        for (const TextLine& l : lines) {
            VecAppend(allLines, l);
        }
        if (job->onProgress && pageNo % kProgressEvery == 0) {
            job->onProgress(job, pageNo, total);
        }
    }
    VecAppend(starts, len(allLines));
    Vec<RepeatedLine> repTop;
    Vec<RepeatedLine> repBottom;
    if (job->withHeaders) {
        FindRepeatedEdgeLines(allLines, starts, false, repTop);
        FindRepeatedEdgeLines(allLines, starts, true, repBottom);
    }
    for (int pageNo = 1; pageNo <= nPages; pageNo++) {
        if (TrimScanCancelled(job)) {
            job->onDone(job);
            return;
        }
        Vec<TextLine> lines;
        for (int i = starts[pageNo - 1]; i < starts[pageNo]; i++) {
            VecAppend(lines, allLines[i]);
        }
        PageTrimInfo entry;
        entry.contentBox = engine->PageContentBox(pageNo);
        // a page whose content fills it (a scan: one image, edge to edge) has
        // told us nothing: read its pixels instead
        RectF media = engine->PageMediabox(pageNo);
        bool fullBleed = !media.IsEmpty() && entry.contentBox.dy >= media.dy * 0.97f;
        if (fullBleed) {
            RectF ink;
            if (ComputeInkBox(engine, pageNo, media, &ink) && ink.dy < media.dy * 0.97f) {
                entry.contentBox = ink;
            }
        }
        PageBody body;
        if (ComputePageBody(engine, pageNo, lines, job->hfTopPt, job->hfBottomPt, repTop, repBottom, &body)) {
            entry.body = body;
            entry.hasBody = true;
        }
        VecAppend(job->results, entry);
        if (job->onProgress && pageNo % kProgressEvery == 0) {
            job->onProgress(job, nPages + pageNo, total);
        }
    }
    job->ms = TimeSinceInMs(timer);
    if (!TrimScanCancelled(job)) {
        SaveTrimCache(job);
    }
    job->onDone(job);
}
