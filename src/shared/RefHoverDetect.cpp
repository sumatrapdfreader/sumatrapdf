/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Popup-region heuristics tested with synthetic glyphs in RefHover_ut.cpp.

#include "base/Base.h"
#include "RefHover.h"

static constexpr float kAnchorTopMarginPt = 6.f;
// pt of padding around the detected entry box.
static constexpr float kEntryPadPt = 6.f;
static constexpr float kLatePageStartRatio = 0.70f;

bool ShouldSearchNextPage(RectF mediabox, float destY) {
    return mediabox.dy > 0.f && destY >= mediabox.dy * kLatePageStartRatio;
}

bool IsGlyphSpace(WCHAR c) {
    return c == L' ' || c == L'\t' || c == L'\n' || c == L'\r';
}

static bool IsAsciiAlnum(WCHAR c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9');
}

// Lowercase NFC words used in numbered captions and heading prefixes.
// clang-format off
static SeqStrings gCaptionWords =
    // en
    "figure\0" "table\0" "listing\0" "algorithm\0"
    // de
    "abbildung\0" "tabelle\0" "algorithmus\0"
    // es / it / pt (shared roots: figura, algoritmo)
    "figura\0" "algoritmo\0"
    // es
    "tabla\0"
    // it
    "tabella\0"
    // pt
    "tabela\0"
    // fr
    "tableau\0" "algorithme\0";
// clang-format on

// Heading words in addition to the caption vocabulary.
static SeqStrings gHeadingWords =
    "section\0"
    "chapter\0"
    "abschnitt\0"
    "kapitel\0"
    "capítulo\0"
    "sección\0"
    "sezione\0"
    "capitolo\0"
    "seção\0"
    "secção\0"
    "chapitre\0";

// Numbered statements of math papers ("Proposition 2.1.", "Lemma 3").
// clang-format off
static SeqStrings gTheoremWords =
    // en
    "theorem\0" "proposition\0" "lemma\0" "corollary\0" "definition\0" "remark\0" "example\0"
    "conjecture\0" "claim\0" "assumption\0" "hypothesis\0" "problem\0" "exercise\0" "observation\0"
    "notation\0" "condition\0"
    // de
    "satz\0" "korollar\0" "folgerung\0" "bemerkung\0" "beispiel\0" "vermutung\0" "behauptung\0" "aufgabe\0"
    // fr
    "théorème\0" "corollaire\0" "définition\0" "remarque\0" "exemple\0" "lemme\0"
    // es / it / pt
    "teorema\0" "proposición\0" "proposizione\0" "proposição\0" "lema\0" "corolario\0" "corollario\0"
    "corolário\0" "definición\0" "definizione\0" "definição\0" "observación\0" "osservazione\0"
    "observação\0" "ejemplo\0" "esempio\0" "exemplo\0";
// Words that start the text after a statement.
static SeqStrings gProofWords =
    "proof\0" "beweis\0" "preuve\0" "démonstration\0" "demostración\0" "dimostrazione\0" "prova\0"
    "demonstração\0";
// clang-format on

enum class LabelKind {
    Caption,
    Heading
};

static bool MatchWordAt(WStr text, int idx, WStr w, LabelKind kind) {
    bool requireTrailingDigit = kind == LabelKind::Caption;
    int n = w.len;
    if (idx + n > text.len) {
        return false;
    }
    if (requireTrailingDigit && idx + n + 1 >= text.len) {
        return false;
    }
    if (wstr::CmpI(WStr(text.s + idx, n), w) != 0) {
        return false;
    }
    if (!requireTrailingDigit) {
        // require a trailing word boundary so that e.g. "Sections of ..."
        // doesn't match "section" or "Tableaux ..." match "tableau"
        if (idx + n < text.len) {
            WCHAR next = text.s[idx + n];
            if ((next >= L'a' && next <= L'z') || (next >= L'A' && next <= L'Z')) {
                return false;
            }
        }
        return true;
    }
    int k = idx + n;
    while (k < text.len && (text.s[k] == L' ' || text.s[k] == L'\t')) {
        k++;
    }
    return k < text.len && text.s[k] >= L'0' && text.s[k] <= L'9';
}

static bool MatchesLabelWords(WStr text, int idx, SeqStrings words, LabelKind kind) {
    for (Str word = SeqStrFirst(words); word; word = SeqStrNext(word)) {
        if (MatchWordAt(text, idx, ToWStrTemp(word), kind)) {
            return true;
        }
    }
    return false;
}

static bool IsCaptionLabelAt(WStr text, int idx) {
    if (idx > 0 && IsAsciiAlnum(text.s[idx - 1])) {
        return false;
    }
    return MatchesLabelWords(text, idx, gCaptionWords, LabelKind::Caption);
}

// Clip detected regions to the page before rendering.
static void ClipToMediabox(RectF& box, RectF mediabox) {
    if (box.x < 0.f) {
        box.dx += box.x;
        box.x = 0.f;
    }
    if (box.y < 0.f) {
        box.dy += box.y;
        box.y = 0.f;
    }
    if (box.x + box.dx > mediabox.dx) {
        box.dx = mediabox.dx - box.x;
    }
    if (box.y + box.dy > mediabox.dy) {
        box.dy = mediabox.dy - box.y;
    }
}

// Group glyphs by baseline so punctuation does not split visual lines.
// out needs glyphCount slots and must not alias coords.
void NormalizeGlyphLines(const Rect* coords, Rect* out, int glyphCount) {
    if (!coords || !out || glyphCount <= 0) {
        return;
    }
    constexpr int kBaselineTolPt = 4;
    constexpr int kMaxLines = 4096;
    struct Line {
        int baseline, top, bottom;
    };
    auto* lines = AllocArrayTemp<Line>(kMaxLines);
    int nLines = 0;
    for (int i = 0; i < glyphCount; i++) {
        int bl = coords[i].y + coords[i].dy;
        int best = -1;
        int bestDist = kBaselineTolPt + 1;
        for (int L = 0; L < nLines; L++) {
            int dist = abs(bl - lines[L].baseline);
            if (dist < bestDist) {
                bestDist = dist;
                best = L;
            }
        }
        if (best < 0) {
            // new line (or, on the unlikely line overflow, fold into line 0)
            if (nLines < kMaxLines) {
                best = nLines++;
                lines[best] = {bl, coords[i].y, bl};
            } else {
                best = 0;
            }
        } else {
            lines[best].top = std::min(coords[i].y, lines[best].top);
            lines[best].bottom = std::max(bl, lines[best].bottom);
        }
        out[i] = coords[i];
        out[i].y = best; // Keep the line index until all bounds are known.
    }
    for (int i = 0; i < glyphCount; i++) {
        const Line& line = lines[out[i].y];
        out[i].y = line.top;
        out[i].dy = line.bottom - line.top;
    }
}

// Remove oversized glyphs on sparse baselines before NormalizeGlyphLines.
// Output arrays need glyphCount slots; returns the number kept.
int StripWatermarkGlyphs(WStr text, const Rect* coords, WCHAR* outText, Rect* outCoords) {
    int n = text.len;
    if (n <= 0 || !coords || !outText || !outCoords) {
        return 0;
    }
    // Use the modal non-space glyph height to exclude headings and watermarks.
    constexpr int kMaxHistogramGlyphHeight = 4096;
    int maxDy = 0;
    for (int i = 0; i < n; i++) {
        if (coords[i].dy > maxDy && coords[i].dy <= kMaxHistogramGlyphHeight) {
            maxDy = coords[i].dy;
        }
    }
    int modeDy = 0;
    if (maxDy > 0) {
        int* hist = AllocArrayTemp<int>(maxDy + 1);
        if (hist) {
            for (int i = 0; i < n; i++) {
                if (IsGlyphSpace(text.s[i])) {
                    continue;
                }
                int d = coords[i].dy;
                if (d > 0 && d <= maxDy) {
                    hist[d]++;
                }
            }
            int modeCount = 0;
            for (int d = 1; d <= maxDy; d++) {
                if (hist[d] > modeCount) {
                    modeCount = hist[d];
                    modeDy = d;
                }
            }
        }
    }

    // Use a generous height threshold to retain tall labels and capitals.
    constexpr int kMinBodyDy = 4;
    bool canStrip = modeDy >= kMinBodyDy;
    int hgtThresh = modeDy + (modeDy / 2); // 1.5 * modeDy
    constexpr int kBaselineTolPt = 4;
    constexpr int kMinRowGlyphs = 3; // a real text row has at least this many

    int outLen = 0;
    for (int i = 0; i < n; i++) {
        WCHAR c = text.s[i];
        bool isSpace = IsGlyphSpace(c);
        if (canStrip && !isSpace && coords[i].dy > hgtThresh) {
            // Sparse-row test: count non-space glyphs sharing this glyph's
            // baseline (y+dy, stable across a visual line) AND of comparable
            // height. A rotated watermark glyph stands nearly alone on its
            // baseline; a heading is a dense row of same-size glyphs. Requiring
            // *similar height* also catches a watermark glyph whose baseline
            // happens to coincide with a body line — it's then the lone tall
            // glyph on a row of small body text, not one of a tall row.
            int bl = coords[i].y + coords[i].dy;
            int hi = coords[i].dy;
            int rowGlyphs = 0;
            for (int j = 0; j < n; j++) {
                if (IsGlyphSpace(text.s[j])) {
                    continue;
                }
                if (abs((coords[j].y + coords[j].dy) - bl) > kBaselineTolPt) {
                    continue;
                }
                if (abs(coords[j].dy - hi) * 2 > hi) { // height differs by > 50%
                    continue;
                }
                rowGlyphs++;
                if (rowGlyphs >= kMinRowGlyphs) {
                    break;
                }
            }
            if (rowGlyphs < kMinRowGlyphs) {
                continue;
            }
        }
        outText[outLen] = c;
        outCoords[outLen] = coords[i];
        outLen++;
    }
    return outLen;
}

// Find digit runs on the outer edge of each visual line. Sorting the glyph
// coordinates once avoids scanning the page again for each candidate.
int StripMarginLineNumberGlyphs(WStr text, const Rect* coords, RectF mediabox, WCHAR* outText, Rect* outCoords) {
    int n = len(text);
    if (n <= 0 || !coords || !outText || !outCoords) {
        return 0;
    }
    constexpr int kMaxDigits = 9;
    constexpr int kMaxRunWidthPt = 30;
    constexpr int kSameLineTolPt = 4;
    constexpr int kAdjacentGapPt = 3;
    constexpr int kMinSideGapPt = 6;
    constexpr int kEdgeTolPt = 10;
    constexpr int kMinColRuns = 5;
    constexpr float kMarginFraction = 0.25f;

    struct Glyph {
        int idx, left, right, top, bottom;
    };
    Vec<Glyph> glyphs;
    for (int i = 0; i < n; i++) {
        if (!IsGlyphSpace(text.s[i])) {
            Rect r = coords[i];
            VecAppend(glyphs, Glyph{i, r.x, r.x + r.dx, r.y, r.y + r.dy});
        }
    }
    VecSort(glyphs, [](const Glyph* a, const Glyph* b) { return (a->bottom > b->bottom) - (a->bottom < b->bottom); });

    struct Run {
        int begin, end;
        int edge, top, bottom, value;
        bool left, isolated;
    };
    Vec<Run> runs;
    auto addCandidate = [&](int begin, int end, bool left) {
        int i = left ? begin : end - 1;
        int step = left ? 1 : -1;
        int limit = left ? end : begin - 1;
        for (; i != limit; i += step) {
            WCHAR c = text.s[glyphs[i].idx];
            if (c < L'0' || c > L'9') {
                break;
            }
            int next = i + step;
            if (next == limit) {
                i = next;
                break;
            }
            int gap = left ? glyphs[next].left - glyphs[i].right : glyphs[i].left - glyphs[next].right;
            if (gap > kAdjacentGapPt || abs(glyphs[next].idx - glyphs[i].idx) != 1) {
                i = next;
                break;
            }
        }
        int lo = left ? begin : i + 1;
        int hi = left ? i : end;
        int count = hi - lo;
        if (count < 1 || count > kMaxDigits) {
            return;
        }
        const Glyph& first = glyphs[lo];
        const Glyph& last = glyphs[hi - 1];
        bool inMargin =
            left ? last.right <= mediabox.dx * kMarginFraction : first.left >= mediabox.dx * (1.f - kMarginFraction);
        if (!inMargin || last.right - first.left > kMaxRunWidthPt) {
            return;
        }
        // With body text on the line, the number must sit outside it.
        // Keep close runs for now so a nearby bibliography label cannot
        // prevent stripping a consistently separated column.
        int gap = INT_MAX;
        if (left && hi < end) {
            gap = glyphs[hi].left - last.right;
        } else if (!left && lo > begin) {
            gap = first.left - glyphs[lo - 1].right;
        }
        if (gap < 0) {
            return;
        }
        int value = 0;
        for (int g = lo; g < hi; g++) {
            value = value * 10 + (text.s[glyphs[g].idx] - L'0');
        }
        VecAppend(runs, Run{lo, hi, left ? last.right : first.left, first.top, first.bottom, value, left,
                            gap >= kMinSideGapPt});
    };

    for (int begin = 0; begin < len(glyphs);) {
        int end = begin + 1;
        while (end < len(glyphs) && glyphs[end].bottom - glyphs[begin].bottom <= kSameLineTolPt) {
            end++;
        }
        qsort(glyphs.els + begin, (size_t)(end - begin), sizeof(Glyph), [](const void* ap, const void* bp) {
            auto* a = (const Glyph*)ap;
            auto* b = (const Glyph*)bp;
            return (a->left > b->left) - (a->left < b->left);
        });
        addCandidate(begin, end, true);
        addCandidate(begin, end, false);
        begin = end;
    }

    // Thus a cluster stays within the edge tolerance across its full span.
    VecSort(runs, [](const Run* a, const Run* b) {
        if (a->left != b->left) {
            return (int)a->left - (int)b->left;
        }
        return (a->edge > b->edge) - (a->edge < b->edge);
    });
    bool* drop = AllocArrayTemp<bool>(n);
    for (int begin = 0; begin < len(runs);) {
        int end = begin + 1;
        while (end < len(runs) && runs[end].left == runs[begin].left &&
               runs[end].edge - runs[begin].edge <= kEdgeTolPt) {
            end++;
        }
        int count = end - begin;
        if (count >= kMinColRuns) {
            qsort(runs.els + begin, (size_t)count, sizeof(Run), [](const void* ap, const void* bp) {
                auto* a = (const Run*)ap;
                auto* b = (const Run*)bp;
                return (a->top > b->top) - (a->top < b->top);
            });
            int nIsolated = 0;
            bool increasing = true;
            int prev = -1;
            for (int i = begin; i < end; i++) {
                nIsolated += runs[i].isolated ? 1 : 0;
                increasing = increasing && runs[i].value > prev;
                prev = runs[i].value;
            }
            bool spans = (float)(runs[end - 1].bottom - runs[begin].top) >= mediabox.dy * kMarginFraction;
            if (spans && increasing && nIsolated > count / 2) {
                for (int i = begin; i < end; i++) {
                    for (int g = runs[i].begin; g < runs[i].end; g++) {
                        drop[glyphs[g].idx] = true;
                    }
                }
            }
        }
        begin = end;
    }

    int outLen = 0;
    for (int i = 0; i < n; i++) {
        if (drop[i]) {
            continue;
        }
        outText[outLen] = text.s[i];
        outCoords[outLen] = coords[i];
        outLen++;
    }
    return outLen;
}

// An EPUB footnote, from its anchor: the lines of text that follow it, up to
// the first gap taller than most of a line (the next note) or the page end.
RectF NoteBox(RectF mediabox, float destY, WStr text, const Rect* coords) {
    if (!coords) {
        return {};
    }
    float anchor = std::max(destY - kAnchorTopMarginPt, 0.f);
    int firstTop = -1;
    int bottom = -1;
    int lineH = 0;
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if ((float)(r.y + r.dy) <= anchor) {
            continue;
        }
        if (bottom >= 0 && r.y > bottom + (lineH * 7 / 10)) {
            break;
        }
        if (firstTop < 0) {
            firstTop = r.y;
        }
        bottom = std::max(r.y + r.dy, bottom);
        lineH = std::max(r.dy, lineH);
    }
    if (bottom < 0) {
        return {};
    }
    // from the first line, not the anchor: the note's block may start with a margin
    float top = std::max((float)firstTop - kAnchorTopMarginPt, 0.f);
    return RectF{0.f, top, mediabox.dx, (float)bottom + kAnchorTopMarginPt - top};
}

// Full-width strip from destY to the last glyph or caption block.
// Used when no entry or equation can be identified.
RectF LandscapeBox(RectF mediabox, float destX, float destY, WStr text, const Rect* coords) {
    (void)destX;
    float ty = (destY >= 0.f) ? destY - kAnchorTopMarginPt : 0.f;
    ty = std::max(ty, 0.f);
    // Include the figure above a caption destination.
    bool destAtCaption = false;
    if (len(text) > 0 && coords && destY > 0.f) {
        int dY = (int)destY;
        for (int i = 0; i < text.len; i++) {
            int gy = coords[i].y;
            if (gy < dY - 5 || gy > dY + 15) {
                continue;
            }
            if (IsCaptionLabelAt(text, i)) {
                destAtCaption = true;
                break;
            }
        }
    }
    if (destAtCaption) {
        constexpr float kFigureBodyExtendPt = 250.f;
        float newTy = ty - kFigureBodyExtendPt;
        newTy = std::max(newTy, 0.f);
        ty = newTy;
    }
    float h = mediabox.dy - ty;
    if (h <= 0.f) {
        h = mediabox.dy;
        ty = 0.f;
    }
    // Captions need a taller region to include the figure and its text.
    constexpr float kMaxLandscapePt = 200.f;
    constexpr float kMaxLandscapeCaptionPt = 360.f;
    float maxLandscape = destAtCaption ? kMaxLandscapeCaptionPt : kMaxLandscapePt;
    h = std::min(h, maxLandscape);
    // Image-only figures reach this fallback without text at destY.
    // Include a caption below the region.
    if (len(text) > 0 && coords) {
        // Choose the topmost caption below the cap; glyph order may differ from reading order.
        int searchTop = (int)(ty + h);
        int searchBot = (int)mediabox.dy;
        int capStartIdx = -1;
        int capBestY = INT_MAX;
        for (int i = 0; i < text.len; i++) {
            int gy = coords[i].y;
            if (gy < searchTop || gy > searchBot || gy >= capBestY) {
                continue;
            }
            if (IsCaptionLabelAt(text, i)) {
                capStartIdx = i;
                capBestY = gy;
            }
        }
        if (capStartIdx >= 0) {
            int capStartY = coords[capStartIdx].y;
            int capLineH = coords[capStartIdx].dy;
            if (capLineH < 10) {
                capLineH = 12;
            }
            // Use the page text margin to identify lines that fill the column.
            int pageRightX = 0;
            for (int j = 0; j < text.len; j++) {
                int rx = coords[j].x + coords[j].dx;
                pageRightX = std::max(rx, pageRightX);
            }
            // A paragraph gap or a transition from short to full-width lines ends the caption.
            int prevLineBottom = capStartY + capLineH;
            bool seenShortLine = false;
            for (int lineIdx = 0; lineIdx < 3; lineIdx++) {
                int capTop, capBot;
                if (lineIdx == 0) {
                    capTop = capStartY - 3;
                    capBot = capStartY + 3;
                } else {
                    capTop = prevLineBottom + 1;
                    capBot = prevLineBottom + (capLineH * 18 / 10);
                }
                bool foundLine = false;
                int lineTopY = INT_MAX;
                int lineBottomY = -1;
                int lineRightX = 0;
                for (int j = 0; j < text.len; j++) {
                    int gy = coords[j].y;
                    if (gy < capTop || gy > capBot) {
                        continue;
                    }
                    foundLine = true;
                    lineTopY = std::min(gy, lineTopY);
                    int gb = gy + coords[j].dy;
                    lineBottomY = std::max(gb, lineBottomY);
                    int rx = coords[j].x + coords[j].dx;
                    lineRightX = std::max(rx, lineRightX);
                }
                if (!foundLine) {
                    break;
                }
                bool isShort = lineRightX < pageRightX - 30;
                if (lineIdx >= 1) {
                    int gap = lineTopY - prevLineBottom;
                    if (gap > capLineH * 7 / 10) {
                        break;
                    }
                    if (!isShort && seenShortLine) {
                        break;
                    }
                }
                prevLineBottom = lineBottomY;
                if (isShort) {
                    seenShortLine = true;
                }
            }
            float extendedH = (float)prevLineBottom + kAnchorTopMarginPt - ty;
            h = std::max(extendedH, h);
        }
    }
    // Trim blank space below the last glyph.
    if (len(text) > 0 && coords) {
        int boxTop = (int)ty;
        int boxBottom = (int)(ty + h);
        int lastTextBottom = boxTop;
        for (int i = 0; i < text.len; i++) {
            if (IsGlyphSpace(text.s[i])) {
                continue;
            }
            Rect r = coords[i];
            if (r.y < boxTop || r.y >= boxBottom) {
                continue;
            }
            int glyphBottom = r.y + r.dy;
            lastTextBottom = std::max(glyphBottom, lastTextBottom);
        }
        float trimmedH = (float)lastTextBottom + kAnchorTopMarginPt - ty;
        if (trimmedH > 20.f && trimmedH < h) {
            h = trimmedH;
        }
    }
    return RectF{0.f, ty, mediabox.dx, h};
}

// Tight equation box for a right-aligned '(N)' or '(N.M)' label near destY.
// Returns empty when no equation label is found.
RectF DetectEquationBox(WStr text, const Rect* coords, RectF mediabox, float destX, float destY) {
    (void)destX;
    RectF empty{};
    if (destY <= 0.f || len(text) == 0 || !coords) {
        return empty;
    }
    int dY = (int)destY;

    // Find a right-aligned numeric label near destY.
    int bestLabelY = -1;
    int bestLabelDy = 0;
    int bestDist = INT_MAX;
    for (int i = 0; i < text.len; i++) {
        if (text.s[i] != L')') {
            continue;
        }
        int ly = coords[i].y;
        if (ly < dY - 40 || ly > dY + 40) {
            continue;
        }
        // Walk backward through digits on the same line.
        int p = i - 1;
        int digits = 0;
        while (p >= 0 && wstr::IsDigit(text.s[p]) && coords[p].y == ly) {
            p--;
            digits++;
        }
        if (digits == 0) {
            continue;
        }
        // Optional ".M" form.
        bool hadDot = false;
        if (p >= 0 && text.s[p] == L'.' && coords[p].y == ly) {
            hadDot = true;
            p--;
            int d2 = 0;
            while (p >= 0 && wstr::IsDigit(text.s[p]) && coords[p].y == ly) {
                p--;
                d2++;
            }
            if (d2 == 0) {
                continue;
            }
        }
        if (p < 0 || text.s[p] != L'(' || coords[p].y != ly) {
            continue;
        }
        // Reject a 4-digit "(YYYY)" — a citation year at the end of a
        // bibliography line ("... IGI Global (2013).") is not a display-equation
        // label. Real equation numbers are 1-3 digits or an "N.M" form; a plain
        // 4-digit parenthesised number in a reference list is a year, and
        // matching it would render the whole (full-width) reference row.
        if (!hadDot && digits >= 4) {
            continue;
        }
        int labelLeftX = coords[p].x;
        int labelRightX = coords[i].x + coords[i].dx;
        // Reject if any non-space glyph on the same line sits further right
        // than the label — equation labels are line-trailing by construction.
        bool hasRightOf = false;
        for (int j = 0; j < text.len; j++) {
            if (j >= p && j <= i) {
                continue;
            }
            if (wstr::IsWs(text.s[j])) {
                continue;
            }
            if (coords[j].y != ly) {
                continue;
            }
            if (coords[j].x + coords[j].dx > labelRightX) {
                hasRightOf = true;
                break;
            }
        }
        if (hasRightOf) {
            continue;
        }
        // Reject if the label sits in the left half of the page (likely a
        // body-text "(N)" footnote marker, not a display-eq label).
        if (labelLeftX < (int)(mediabox.dx * 0.5f)) {
            continue;
        }
        int dist = abs(ly - dY);
        if (dist < bestDist) {
            bestDist = dist;
            bestLabelY = ly;
            bestLabelDy = coords[i].dy;
        }
    }
    if (bestLabelY < 0) {
        return empty;
    }
    if (bestLabelDy <= 0) {
        bestLabelDy = 12;
    }
    // Fit the labeled equation row; scrolling reveals surrounding context.
    float pad = (float)bestLabelDy + 6.f;
    RectF box{0.f, (float)bestLabelY - pad, mediabox.dx, (float)bestLabelDy + (2.f * pad)};
    ClipToMediabox(box, mediabox);
    return box;
}

struct LineRun {
    int leftIdx;
    int leftX;
    int rightX;
};

struct EntryColumn {
    int left = INT_MIN;
    int right = INT_MAX;

    bool Contains(int x) const { return x >= left && x < right; }
};

// Expand within the detected column even when its gutter is narrower than a word gap.
static LineRun LineRunExtent(WStr text, const Rect* coords, int anchorIdx, EntryColumn column = {}) {
    constexpr int kMaxLineGapPt = 20;
    int sy = coords[anchorIdx].y;
    LineRun run{anchorIdx, coords[anchorIdx].x, coords[anchorIdx].x + coords[anchorIdx].dx};
    bool extended = true;
    while (extended) {
        extended = false;
        for (int i = 0; i < text.len; i++) {
            if (IsGlyphSpace(text.s[i])) {
                continue;
            }
            Rect r = coords[i];
            if (r.y < sy - 3 || r.y > sy + 3) {
                continue;
            }
            if (!column.Contains(r.x)) {
                continue;
            }
            if (r.x < run.leftX && r.x + r.dx >= run.leftX - kMaxLineGapPt) {
                run.leftX = r.x;
                run.leftIdx = i;
                extended = true;
            }
            if (r.x + r.dx > run.rightX && r.x <= run.rightX + kMaxLineGapPt) {
                run.rightX = r.x + r.dx;
                extended = true;
            }
        }
    }
    return run;
}

static constexpr int kColumnGutterPt = 8;

static char* MarkGlyphColumns(WStr text, const Rect* coords, int xLo, int xHi, int top, int bottom) {
    char* occ = AllocArrayTemp<char>(xHi - xLo);
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.y < top || r.y > bottom) {
            continue;
        }
        int a = std::max(r.x - xLo, 0);
        int b = std::min(r.x + r.dx - xLo, xHi - xLo);
        for (int x = a; x < b; x++) {
            occ[x] = 1;
        }
    }
    return occ;
}

// Find a gutter ending at a repeated line start. An empty strip by itself
// could be a word gap or the space before one justified line's tail.
static EntryColumn FindEntryColumn(WStr text, const Rect* coords, int pageWidth, int destX, int destY) {
    constexpr int kMinGutterPt = 2;
    constexpr int kMinColumnTextPt = 60;
    constexpr int kAboveDestPt = 30;
    constexpr int kBelowDestPt = 70;
    constexpr int kAlignPt = 2;
    constexpr int kSameLinePt = 3;
    if (destX < 0 || pageWidth < 2 * kMinColumnTextPt) {
        return {};
    }

    int top = destY - kAboveDestPt;
    int bottom = destY + kBelowDestPt;
    const char* occ = MarkGlyphColumns(text, coords, 0, pageWidth, top, bottom);
    int* starts = AllocArrayTemp<int>(pageWidth);
    std::fill_n(starts, pageWidth, INT_MAX);
    int prevIdx = -1;
    for (int i = 0; i < len(text); i++) {
        WCHAR c = text.s[i];
        if (IsGlyphSpace(c)) {
            if (c == L'\n' || c == L'\r') {
                prevIdx = -1;
            }
            continue;
        }
        Rect r = coords[i];
        bool newRun = prevIdx < 0 || abs(coords[prevIdx].y - r.y) > kSameLinePt || r.x < coords[prevIdx].x;
        prevIdx = i;
        if (!newRun || r.y < top || r.y > bottom || r.x < 0 || r.x >= pageWidth) {
            continue;
        }
        for (int x = std::max(0, r.x - kAlignPt); x <= std::min(pageWidth - 1, r.x + kAlignPt); x++) {
            if (starts[x] == INT_MAX) {
                starts[x] = r.y;
            } else if (starts[x] != INT_MIN && abs(starts[x] - r.y) > kSameLinePt) {
                starts[x] = INT_MIN;
            }
        }
    }

    int gutterLeft = 0;
    int gutterRight = 0;
    int firstText = -1;
    int lastText = -1;
    for (int x = 0; x < pageWidth; x++) {
        if (!occ[x]) {
            continue;
        }
        if (firstText < 0) {
            firstText = x;
        }
        int left = lastText + 1;
        lastText = x;
        if (left < firstText + kMinColumnTextPt || left > 2 * pageWidth / 3 || x < pageWidth / 3 ||
            starts[x] != INT_MIN || x - left < kMinGutterPt || x - left <= gutterRight - gutterLeft) {
            continue;
        }
        gutterLeft = left;
        gutterRight = x;
    }
    if (gutterRight == 0 || lastText - gutterRight + 1 < kMinColumnTextPt) {
        return {};
    }
    if (destX < gutterLeft + (gutterRight - gutterLeft) / 2) {
        return {INT_MIN, gutterLeft};
    }
    return {gutterRight, INT_MAX};
}

// Stop at the first gutter empty across the selected band of text lines.
static int FindColumnRight(WStr text, const Rect* coords, int startX, int top, int bottom, int pageWidth) {
    int xLo = std::max(startX - 5, 0);
    if (pageWidth <= xLo + 2) {
        return INT_MIN;
    }
    const char* occ = MarkGlyphColumns(text, coords, xLo, pageWidth, top, bottom);
    int right = startX;
    for (int x = startX; x < pageWidth; x++) {
        if (x >= xLo && occ[x - xLo]) {
            right = x + 1;
        } else if (x - right >= kColumnGutterPt) {
            break;
        }
    }
    return right;
}

// Find an unlabeled bibliography tail at the top of the next column.
// Return empty when the entry does not continue there.
static RectF FindColumnWrapContinuation(WStr text, const Rect* coords, RectF mediabox, int oldColumnRightX) {
    // Find the next column past the gutter.
    int nextColLeftX = INT_MAX;
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x > oldColumnRightX + kColumnGutterPt && r.x < nextColLeftX) {
            nextColLeftX = r.x;
        }
    }
    if (nextColLeftX == INT_MAX) {
        return RectF{};
    }

    // Exclude running headers, including short fragments near the page top.
    constexpr int kColWidthMax = 280;
    constexpr int kMinTopMarginPt = 30;
    int topY = INT_MAX;
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < nextColLeftX - 5 || r.y < kMinTopMarginPt) {
            continue;
        }
        LineRun run = LineRunExtent(text, coords, i);
        if (run.rightX - run.leftX > kColWidthMax || run.leftX < nextColLeftX - 20) {
            continue;
        }
        topY = std::min(r.y, topY);
    }
    if (topY == INT_MAX) {
        return RectF{};
    }
    int topLeftX = INT_MAX;
    int topDy = 12;
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < nextColLeftX - 5 || r.y < topY - 3 || r.y > topY + 3) {
            continue;
        }
        if (r.x < topLeftX) {
            topLeftX = r.x;
            topDy = r.dy > 0 ? r.dy : 12;
        }
    }

    // A bracket label starts a new entry.
    for (int i = 0; i < text.len; i++) {
        if (text.s[i] != L'[') {
            continue;
        }
        Rect r = coords[i];
        if (r.y >= topY - 3 && r.y <= topY + 3 && r.x >= topLeftX - 3 && r.x <= topLeftX + 3) {
            return RectF{};
        }
    }

    int colRightX = nextColLeftX + 250;
    int right = FindColumnRight(text, coords, nextColLeftX, topY - 2, topY + (6 * topDy), (int)mediabox.dx);
    if (right > nextColLeftX) {
        colRightX = right;
    }

    // Cap short wrapped tails to avoid capturing unrelated body text.
    constexpr int kMaxContinuationPt = 60;
    int capY = topY + kMaxContinuationPt;
    int boundaryY = capY;
    for (int i = 0; i < text.len; i++) {
        if (text.s[i] != L'[') {
            continue;
        }
        Rect r = coords[i];
        if (r.x < nextColLeftX - 5 || r.x > nextColLeftX + 30) {
            continue;
        }
        if (r.y <= topY + (topDy / 2) || r.y >= capY) {
            continue;
        }
        boundaryY = std::min(boundaryY, r.y);
    }
    int bMinX = INT_MAX, bMinY = INT_MAX, bMaxX = INT_MIN, bMaxY = INT_MIN;
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < nextColLeftX - 20 || r.x > colRightX) {
            continue;
        }
        // Without a closing sibling, a continuation must end within the cap.
        if (boundaryY == capY && r.y >= capY - topDy) {
            return RectF{};
        }
        if (r.y < topY - 5 || r.y >= boundaryY) {
            continue;
        }
        bMinX = std::min(r.x, bMinX);
        bMinY = std::min(r.y, bMinY);
        bMaxX = std::max(r.x + r.dx, bMaxX);
        bMaxY = std::max(r.y + r.dy, bMaxY);
    }
    if (bMinX == INT_MAX || (bMaxX - bMinX) < 30 || (bMaxY - bMinY) < 8) {
        return RectF{};
    }
    RectF box{(float)bMinX - kEntryPadPt, (float)bMinY - kEntryPadPt, (float)(bMaxX - bMinX) + (2.f * kEntryPadPt),
              (float)(bMaxY - bMinY) + (2.f * kEntryPadPt)};
    ClipToMediabox(box, mediabox);
    return box;
}

// glyph tops within this distance are on the same line
static constexpr int kLineTolPt = 3;
// runs narrower than this (page and line numbers) are not body text
static constexpr int kMinBodyRunPt = 30;

// Distinct line tops of the glyphs within [xLo, xHi], sorted top to bottom.
static int CollectLineTops(WStr text, const Rect* coords, int xLo, int xHi, int* tops, int maxTops) {
    int nTops = 0;
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < xLo || r.x > xHi) {
            continue;
        }
        int t = r.y;
        int pos = 0;
        bool found = false;
        for (; pos < nTops; pos++) {
            if (abs(tops[pos] - t) <= kLineTolPt) {
                tops[pos] = std::min(tops[pos], t);
                found = true;
                break;
            }
            if (tops[pos] > t) {
                break;
            }
        }
        if (found || nTops >= maxTops) {
            continue;
        }
        for (int m = nTops; m > pos; m--) {
            tops[m] = tops[m - 1];
        }
        tops[pos] = t;
        nTops++;
    }
    return nTops;
}

// Leftmost glyph within [xLo, xHi] on the line at `top`; -1 if none.
static int LineLeftGlyph(WStr text, const Rect* coords, int top, int xLo, int xHi) {
    int leftIdx = -1;
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < xLo || r.x > xHi || abs(r.y - top) > kLineTolPt) {
            continue;
        }
        if (leftIdx < 0 || r.x < coords[leftIdx].x) {
            leftIdx = i;
        }
    }
    return leftIdx;
}

// Right edge of the glyphs within [xLo, xHi] on the line at `top`.
static int LineRightX(WStr text, const Rect* coords, int top, int xLo, int xHi) {
    int right = INT_MIN;
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < xLo || r.x > xHi || abs(r.y - top) > kLineTolPt) {
            continue;
        }
        right = std::max(r.x + r.dx, right);
    }
    return right;
}

// Left X of the page's first text column: the leftmost start of a body-wide
// run in the left half of the page. Margin line numbers and the page number of
// a running header are narrow runs and don't count. INT_MAX if none.
static int FirstColumnLeftX(WStr text, const Rect* coords, RectF mediabox) {
    constexpr int kMaxTops = 128;
    constexpr int kMaxRunsPerLine = 4;
    int xMid = (int)(mediabox.x + (mediabox.dx / 2));
    int tops[kMaxTops];
    int nTops = CollectLineTops(text, coords, INT_MIN, xMid, tops, kMaxTops);
    int colLeftX = INT_MAX;
    for (int t = 0; t < nTops; t++) {
        int xLo = INT_MIN;
        for (int k = 0; k < kMaxRunsPerLine; k++) {
            int idx = LineLeftGlyph(text, coords, tops[t], xLo, xMid);
            if (idx < 0) {
                break;
            }
            LineRun run = LineRunExtent(text, coords, idx);
            if (run.rightX - run.leftX >= kMinBodyRunPt) {
                colLeftX = std::min(run.leftX, colLeftX);
                break;
            }
            xLo = run.rightX + 1;
        }
    }
    return colLeftX;
}

// Tail of a bibliography entry that wraps onto the top of the next page,
// called with that page's text. It continues in the page's first column, whose
// X can differ from the entry's page (alternating margins, or an entry at the
// bottom of a right column). Running headers are dropped. The tail is the
// leading run of lines at the entry's continuation indent indentDx (0 when
// unknown: any hanging indent), up to the first flush line, which starts the
// next entry. Empty when the column starts with a new entry or a line at
// another indent (an indented paragraph), or no boundary is found within the
// cap (so unrelated body text is never captured).
RectF FindPageWrapContinuation(WStr text, const Rect* coords, RectF mediabox, int indentDx) {
    if (len(text) == 0 || !coords) {
        return RectF{};
    }
    constexpr int kIndentSlackPt = 4;
    constexpr int kMaxHangingIndentPt = 60;
    constexpr int kColSlackPt = 5;
    // a running header has a hole this wide between page number and title
    constexpr int kHeaderHolePt = 40;
    constexpr int kMaxTops = 64;
    constexpr int kMaxHeaderLines = 2;
    constexpr int kMaxContinuationLines = 8;

    int colLeftX = FirstColumnLeftX(text, coords, mediabox);
    if (colLeftX == INT_MAX) {
        return RectF{};
    }
    int colRightX = FindColumnRight(text, coords, colLeftX, 0, (int)(mediabox.dy / 2), (int)mediabox.dx);
    if (colRightX <= colLeftX) {
        return RectF{};
    }
    int xLo = colLeftX - kColSlackPt;
    int tops[kMaxTops];
    int nTops = CollectLineTops(text, coords, xLo, colRightX, tops, kMaxTops);
    if (nTops < 3) {
        return RectF{};
    }
    auto lineLeftX = [&](int top) {
        int idx = LineLeftGlyph(text, coords, top, xLo, colRightX);
        return idx >= 0 ? coords[idx].x : INT_MAX;
    };

    // Drop running-header lines: a header is separated from the body by more
    // than 1.5x the body's own line pitch, or has a wide internal hole (page
    // number left, running title right) that no body line has.
    int first = 0;
    while (first + 2 < nTops && first < kMaxHeaderLines) {
        bool bigGap = 2 * (tops[first + 1] - tops[first]) > 3 * (tops[first + 2] - tops[first + 1]);
        bool wideHole = false;
        int leftIdx = LineLeftGlyph(text, coords, tops[first], xLo, colRightX);
        if (leftIdx >= 0) {
            LineRun run = LineRunExtent(text, coords, leftIdx);
            wideHole = run.rightX < LineRightX(text, coords, tops[first], xLo, colRightX) - kHeaderHolePt;
        }
        if (!bigGap && !wideHole) {
            break;
        }
        first++;
    }

    // The first body line decides: at the continuation indent, the previous
    // page's entry goes on; flush, a new entry starts the page.
    int firstIndent = lineLeftX(tops[first]) - colLeftX;
    if (indentDx > 0) {
        if (abs(firstIndent - indentDx) > kIndentSlackPt) {
            return RectF{};
        }
    } else if (firstIndent <= kIndentSlackPt || firstIndent > kMaxHangingIndentPt) {
        return RectF{};
    }

    // Boundary: the first flush line below, which starts the next entry.
    int boundaryY = -1;
    int lastTail = first;
    for (int k = first + 1; k < nTops && k <= first + kMaxContinuationLines; k++) {
        if (lineLeftX(tops[k]) <= colLeftX + kIndentSlackPt) {
            boundaryY = tops[k];
            break;
        }
        lastTail = k;
    }
    if (boundaryY < 0) {
        return RectF{};
    }

    int bMinX = INT_MAX, bMinY = INT_MAX, bMaxX = INT_MIN, bMaxY = INT_MIN;
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < xLo || r.x > colRightX) {
            continue;
        }
        if (r.y < tops[first] - kLineTolPt || r.y > tops[lastTail] + kLineTolPt) {
            continue;
        }
        bMinX = std::min(r.x, bMinX);
        bMinY = std::min(r.y, bMinY);
        bMaxX = std::max(r.x + r.dx, bMaxX);
        bMaxY = std::max(r.y + r.dy, bMaxY);
    }
    if (bMinX == INT_MAX || (bMaxX - bMinX) < kMinBodyRunPt || (bMaxY - bMinY) < 8) {
        return RectF{};
    }
    RectF box{(float)bMinX - kEntryPadPt, (float)bMinY - kEntryPadPt, (float)(bMaxX - bMinX) + (2.f * kEntryPadPt),
              (float)(bMaxY - bMinY) + (2.f * kEntryPadPt)};
    ClipToMediabox(box, mediabox);
    return box;
}

// True when no body text follows `box` in its column on this page: the entry
// is the column's last and may continue on the next page. A page number or
// other narrow run below it doesn't count.
static bool NoColumnTextBelow(WStr text, const Rect* coords, RectF box) {
    int x0 = (int)box.x;
    int x1 = (int)(box.x + box.dx);
    int yBot = (int)(box.y + box.dy);
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        int cx = r.x + (r.dx / 2);
        if (cx < x0 || cx > x1 || r.y < yBot) {
            continue;
        }
        LineRun run = LineRunExtent(text, coords, i);
        if (run.rightX - run.leftX >= kMinBodyRunPt) {
            return false;
        }
    }
    return true;
}

// A footnote marker's named destination can be broken (hyperref emits
// "Hfootnote.n" as a page-1 /Fit in some LaTeX setups), but the note text
// itself sits at the bottom of the marker's own page, flagged with the same
// digits. Find it: the bottom-half line starting with the marker, extended
// down to the next note marker, a gap, or the page end. srcRect is the
// marker's link rectangle on this page. Empty when nothing matches.
RectF FindFootnoteBox(WStr text, const Rect* coords, RectF mediabox, RectF srcRect) {
    if (len(text) == 0 || !coords) {
        return RectF{};
    }
    constexpr int kMaxMarkerLen = 3;
    constexpr int kMaxTops = 256;
    constexpr int kLeftAlignTolPt = 3;

    auto isMarkerChar = [](WCHAR c) {
        return (c >= L'0' && c <= L'9') || c == L'*' || c == 0x2020 || c == 0x2021; // * dagger double-dagger
    };

    // the marker string: the non-space glyphs whose horizontal center lies in
    // the link rectangle on its line
    WCHAR marker[kMaxMarkerLen];
    int nMarker = 0;
    int srcBottom = (int)(srcRect.y + srcRect.dy);
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        float cx = (float)r.x + ((float)r.dx / 2.f);
        if (cx < srcRect.x - 1.f || cx > srcRect.x + srcRect.dx + 1.f) {
            continue;
        }
        if ((float)(r.y + r.dy) <= srcRect.y || (float)r.y >= srcRect.y + srcRect.dy) {
            continue;
        }
        if (!isMarkerChar(text.s[i])) {
            // neighboring punctuation can poke into the link rectangle; only
            // a letter disqualifies the glyphs as a marker
            WCHAR c = text.s[i];
            bool letter = (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
            if (letter) {
                return RectF{};
            }
            continue;
        }
        if (nMarker >= kMaxMarkerLen) {
            return RectF{};
        }
        marker[nMarker++] = text.s[i];
    }
    if (nMarker == 0) {
        return RectF{};
    }

    // does the line at `top` start with `want` glyphs followed by a non-digit?
    // Returns the leftmost glyph index, or -1.
    auto lineStartsWith = [&](int top, const WCHAR* want, int nWant) {
        int idx = LineLeftGlyph(text, coords, top, INT_MIN, INT_MAX);
        if (idx < 0 || idx + nWant >= text.len) {
            return -1;
        }
        for (int k = 0; k < nWant; k++) {
            if (text.s[idx + k] != want[k] || abs(coords[idx + k].y - top) > kLineTolPt) {
                return -1;
            }
        }
        WCHAR next = text.s[idx + nWant];
        if (next >= L'0' && next <= L'9') {
            return -1;
        }
        return idx;
    };

    int tops[kMaxTops];
    int nTops = CollectLineTops(text, coords, INT_MIN, INT_MAX, tops, kMaxTops);
    int noteLine = -1;
    int noteIdx = -1;
    for (int t = 0; t < nTops; t++) {
        if (tops[t] <= srcBottom || (float)tops[t] < mediabox.dy / 2.f) {
            continue;
        }
        int idx = lineStartsWith(tops[t], marker, nMarker);
        if (idx >= 0) {
            noteLine = t;
            noteIdx = idx;
            break;
        }
    }
    if (noteLine < 0) {
        return RectF{};
    }

    // the note's lines: down to a gap, a line starting with another marker at
    // the same left edge, or the page end
    int noteLeftX = coords[noteIdx].x;
    int lineH = coords[noteIdx].dy > 0 ? coords[noteIdx].dy : 12;
    int minX = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    int prevBottom = -1;
    for (int t = noteLine; t < nTops; t++) {
        int top = tops[t];
        if (prevBottom >= 0 && top > prevBottom + (lineH * 2)) {
            break;
        }
        int idx = LineLeftGlyph(text, coords, top, noteLeftX - kLeftAlignTolPt, INT_MAX);
        if (idx < 0) {
            continue;
        }
        if (t > noteLine && abs(coords[idx].x - noteLeftX) <= kLeftAlignTolPt) {
            // another note starts here?
            WCHAR m2[kMaxMarkerLen];
            int n2 = 0;
            while (n2 < kMaxMarkerLen && idx + n2 < text.len && isMarkerChar(text.s[idx + n2]) &&
                   abs(coords[idx + n2].y - top) <= kLineTolPt) {
                m2[n2] = text.s[idx + n2];
                n2++;
            }
            if (n2 > 0 && (n2 != nMarker || wstr::Cmp(WStr(m2, n2), WStr(marker, nMarker)) != 0)) {
                break;
            }
        }
        LineRun run = LineRunExtent(text, coords, idx);
        minX = std::min(run.leftX, minX);
        maxX = std::max(run.rightX, maxX);
        maxY = std::max(top + coords[idx].dy, maxY);
        prevBottom = top + coords[idx].dy;
    }
    if (minX == INT_MAX || maxX - minX < 20) {
        return RectF{};
    }
    RectF box{(float)minX - kEntryPadPt, (float)tops[noteLine] - kEntryPadPt,
              (float)(maxX - minX) + (2.f * kEntryPadPt), (float)(maxY - tops[noteLine]) + (2.f * kEntryPadPt)};
    ClipToMediabox(box, mediabox);
    return box;
}

// Tightest pitch between consecutive line tops in [leftX, rightX] x [top, bottom]:
// the in-entry leading even when the first gap below an entry is the wider
// gap to the next entry. Lines closer than minPitch are the same line. 0 = unknown.
// entryLeadingOut: some gap is clearly wider than the tightest one, as when
// flush-left entries are separated by extra leading.
static int MinLinePitch(WStr text, const Rect* coords, int leftX, int rightX, int top, int bottom, int glyphDy,
                        int minPitch, bool* entryLeadingOut) {
    *entryLeadingOut = false;
    constexpr int kMaxTops = 32;
    int tops[kMaxTops];
    int nTops = 0;
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < leftX || r.x > rightX || r.y < top || r.y > bottom || r.dy * 2 < glyphDy) {
            continue;
        }
        bool known = false;
        for (int k = 0; k < nTops && !known; k++) {
            known = abs(tops[k] - r.y) <= 2;
        }
        if (!known && nTops < kMaxTops) {
            tops[nTops++] = r.y;
        }
    }
    std::sort(tops, tops + nTops);
    int pitch = 0;
    for (int k = 1; k < nTops; k++) {
        int p = tops[k] - tops[k - 1];
        if (p >= minPitch && (pitch == 0 || p < pitch)) {
            pitch = p;
        }
    }
    for (int k = 1; k < nTops && pitch > 0; k++) {
        int p = tops[k] - tops[k - 1];
        // wider than the wrap tolerance, short of a heading or footer gap
        if (p * 8 > pitch * 9 + 8 && p * 2 <= pitch * 5) {
            *entryLeadingOut = true;
        }
    }
    return pitch;
}

static bool IsTheoremLabelAt(WStr text, const Rect* coords, int idx) {
    // a word ending in "lemma" isn't a label; one ending the line above can be
    if (idx > 0 && IsAsciiAlnum(text.s[idx - 1]) && abs(coords[idx - 1].y - coords[idx].y) <= kLineTolPt) {
        return false;
    }
    for (Str word = SeqStrFirst(gTheoremWords); word; word = SeqStrNext(word)) {
        WStr w = ToWStrTemp(word);
        if (!MatchWordAt(text, idx, w, LabelKind::Heading)) {
            continue;
        }
        // numbered: "Lemma 3", or "Proposition A.1" / "Theorem B" in an appendix
        int k = idx + w.len;
        while (k < text.len && text.s[k] == L' ') {
            k++;
        }
        if (k >= text.len) {
            return false;
        }
        WCHAR c = text.s[k];
        if (c >= L'0' && c <= L'9') {
            return true;
        }
        WCHAR next = k + 1 < text.len ? text.s[k + 1] : L' ';
        return c >= L'A' && c <= L'Z' && !IsAsciiAlnum(next);
    }
    return false;
}

// A numbered statement ("Proposition 2.1. Let ...") from its label line down
// to where the text after it starts: an indented line (a new paragraph), a
// "Proof" or another statement at the margin, or a gap taller than a few
// lines. Display formulas inside the statement are centered, so they neither
// end it (as an aligned line ends a list entry) nor start a paragraph.
// Empty when the statement can't be measured.
static RectF TheoremBox(WStr text, const Rect* coords, RectF mediabox, EntryColumn column, int startIdx,
                        int lineRunRightX) {
    // indent of a paragraph's first line; centered formulas start further right
    constexpr int kMinParaIndentPt = 4;
    constexpr int kMaxParaIndentPt = 30;
    constexpr int kMaxTops = 256;
    int labelX = coords[startIdx].x;
    int labelY = coords[startIdx].y;
    int lineDy = std::max(coords[startIdx].dy, 6);
    int pageW = (int)mediabox.dx;
    // A wide space after the label can look like a gutter. Keep at least
    // the first line's run, which already respects the detected column (#6820).
    int right = FindColumnRight(text, coords, labelX, labelY, labelY + lineDy, pageW);
    right = std::max(right, lineRunRightX);
    right = std::min(right, column.right - 1);
    if (right < labelX + 50) {
        return {};
    }
    int xLo = std::max(labelX - 5, column.left);
    int xHi = right + 5;
    int* tops = AllocArrayTemp<int>(kMaxTops);
    int nTops = CollectLineTops(text, coords, xLo, xHi, tops, kMaxTops);
    int maxGap = 3 * lineDy;
    int endY = INT_MAX;
    int prevBottom = labelY + lineDy;
    for (int k = 0; k < nTops; k++) {
        int top = tops[k];
        if (top <= labelY + kLineTolPt) {
            continue;
        }
        int leftIdx = LineLeftGlyph(text, coords, top, xLo, xHi);
        if (leftIdx < 0) {
            continue;
        }
        int indent = coords[leftIdx].x - labelX;
        WCHAR c = text.s[leftIdx];
        // "(i)" and bullet items of the statement can be indented
        bool item = c == L'(' || c == L'\x2022' || c == L'-' || c == L'\x2013';
        bool paraStart = indent > kMinParaIndentPt && indent <= kMaxParaIndentPt && !item;
        bool atMargin = indent <= kMaxParaIndentPt;
        bool nextBlock = atMargin && (IsTheoremLabelAt(text, coords, leftIdx) ||
                                      MatchesLabelWords(text, leftIdx, gProofWords, LabelKind::Heading));
        if (paraStart || nextBlock || top > prevBottom + maxGap) {
            endY = top;
            break;
        }
        for (int i = 0; i < len(text); i++) {
            Rect r = coords[i];
            if (!IsGlyphSpace(text.s[i]) && r.x >= xLo && r.x <= xHi && abs(r.y - top) <= kLineTolPt) {
                prevBottom = std::max(r.y + r.dy, prevBottom);
            }
        }
    }
    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    for (int i = 0; i < len(text); i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.x < xLo || r.x > xHi || r.y < labelY - kLineTolPt || r.y >= endY - kLineTolPt || r.y > prevBottom) {
            continue;
        }
        minX = std::min(r.x, minX);
        minY = std::min(r.y, minY);
        maxX = std::max(r.x + r.dx, maxX);
        maxY = std::max(r.y + r.dy, maxY);
    }
    if (minX == INT_MAX) {
        return {};
    }
    RectF box{(float)minX - kEntryPadPt, (float)minY - kEntryPadPt, (float)(maxX - minX) + (2.f * kEntryPadPt),
              (float)(maxY - minY) + (2.f * kEntryPadPt)};
    ClipToMediabox(box, mediabox);
    return box;
}

// Fit a bibliography, glossary, or abbreviation entry; otherwise use LandscapeBox.
// continuationOut optionally receives the entry's tail in the next column.
// pageWrapOut optionally reports that the entry ends its column with no
// following text, so it may continue on the next page.
RectF DetectEntryBox(WStr text, const Rect* coords, RectF mediabox, float destX, float destY, RectF* continuationOut,
                     EntryPageWrap* pageWrapOut) {
    if (continuationOut) {
        *continuationOut = RectF{};
    }
    if (pageWrapOut) {
        *pageWrapOut = {};
    }
    // Show the whole page when sparse text would hide its images.
    constexpr int kSparsePageTextLen = 50;
    if (len(text) == 0 || text.len < kSparsePageTextLen || !coords) {
        return RectF{0.f, 0.f, mediabox.dx, mediabox.dy};
    }
    if (destY < 0.f) {
        return LandscapeBox(mediabox, destX, destY, text, coords);
    }

    int dY = (int)destY;
    int dX = (int)destX;
    EntryColumn column = FindEntryColumn(text, coords, (int)mediabox.dx, destX >= 0.f ? dX : -1, dY);
    // Let an outdented label compete on distance within the target column.
    constexpr int kOutdentTolerancePt = 15;
    int anchorLeft = destX >= 0.f ? std::max(dX - kOutdentTolerancePt, column.left) : column.left;

    int startIdx = -1;
    int bestDistY = INT_MAX;
    int bestX = INT_MAX;
    for (int i = 0; i < text.len; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        if (r.y < dY - 5 || r.y > dY + 30 || r.x < anchorLeft || r.x >= column.right) {
            continue;
        }
        int distY = abs(r.y - dY);
        if (distY < bestDistY || (distY == bestDistY && r.x < bestX)) {
            bestDistY = distY;
            bestX = r.x;
            startIdx = i;
        }
    }
    if (startIdx < 0) {
        return {};
    }

    // Links can point mid-line. Recover its left edge without crossing a column gutter.
    LineRun run = LineRunExtent(text, coords, startIdx, column);
    int lineRunRightX = run.rightX;
    // Keep an existing bracket label; walking left could cross a narrow gutter.
    if (text.s[startIdx] != L'[') {
        startIdx = run.leftIdx;
    }

    // An XYZ link dest often anchors a few points above the entry's first line,
    // inside the previous entry's last line, which then wins the nearest-line
    // pick. In a hanging-indent bibliography the entry head is out-dented: a
    // line just below the pick that starts further left is the head the dest
    // meant, so the box must not swallow the previous entry's tail.
    if (text.s[startIdx] != L'[') {
        constexpr int kMinOutdentPt = 4;
        constexpr int kMaxOutdentPt = 60;
        int pickedY = coords[startIdx].y;
        int headIdx = -1;
        int headY = INT_MAX;
        int headX = INT_MAX;
        for (int i = 0; i < text.len; i++) {
            if (IsGlyphSpace(text.s[i])) {
                continue;
            }
            Rect r = coords[i];
            if (r.y <= pickedY + 2 || r.y > dY + 30) {
                continue;
            }
            if (r.x < anchorLeft || r.x >= run.leftX - kMinOutdentPt || r.x < run.leftX - kMaxOutdentPt) {
                continue;
            }
            if (r.y < headY || (r.y == headY && r.x < headX)) {
                headY = r.y;
                headX = r.x;
                headIdx = i;
            }
        }
        if (headIdx >= 0) {
            run = LineRunExtent(text, coords, headIdx, column);
            startIdx = run.leftIdx;
            lineRunRightX = run.rightX;
        }
    }

    // Recover a bracket label whose baseline differs from the body, within one hanging indent.
    if (text.s[startIdx] != L'[') {
        constexpr int kMaxHangingIndentPt = 60;
        int sy = coords[startIdx].y;
        int sDy = coords[startIdx].dy;
        int yTol = sDy > 10 ? sDy : 10;
        int bracketIdx = -1;
        int bracketX = coords[startIdx].x;
        int minBracketX = std::max(coords[startIdx].x - kMaxHangingIndentPt, column.left);
        for (int i = 0; i < text.len; i++) {
            if (text.s[i] != L'[') {
                continue;
            }
            Rect r = coords[i];
            if (r.y < sy - yTol || r.y > sy + yTol) {
                continue;
            }
            if (r.x >= bracketX || r.x < minBracketX) {
                continue;
            }
            bracketX = r.x;
            bracketIdx = i;
        }
        if (bracketIdx >= 0) {
            startIdx = bracketIdx;
        }
    }

    // A numbered statement isn't a list entry: its lines start at the margin
    // like list siblings do, and display formulas break its line pitch.
    if (IsTheoremLabelAt(text, coords, startIdx)) {
        RectF box = TheoremBox(text, coords, mediabox, column, startIdx, lineRunRightX);
        if (box.dx > 0.f && box.dy > 0.f) {
            return box;
        }
    }

    // Estimate the column edge from the line run until the gutter scan below.
    int columnRightX = lineRunRightX + 40;
    // Start the column scan past the label gap so it is not mistaken for a gutter.
    int entryBodyLeftX = -1;

    int firstLineLeftX = coords[startIdx].x;
    int entryLeftX = std::max(firstLineLeftX - 20, column.left);
    int firstLineY = coords[startIdx].y;
    int firstLineDy = coords[startIdx].dy;
    if (firstLineDy <= 0) {
        firstLineDy = 12;
    }

    // A bracket entry's body starts after "]"; its label gap is not a column gutter.
    if (text.s[startIdx] == L'[') {
        int yTol = firstLineDy > 6 ? firstLineDy : 8;
        for (int i = startIdx + 1; i < text.len; i++) {
            if (abs(coords[i].y - firstLineY) > yTol) {
                continue;
            }
            if (text.s[i] == L']') {
                for (int j = i + 1; j < text.len; j++) {
                    if (IsGlyphSpace(text.s[j])) {
                        continue;
                    }
                    if (abs(coords[j].y - firstLineY) <= yTol && coords[j].x > coords[i].x) {
                        entryBodyLeftX = coords[j].x;
                    }
                    break;
                }
                break;
            }
        }
    }

    // Bridge the label gap only for a short label run; a full line could bridge into the next column.
    constexpr int kMaxLabelWidthPt = 70;
    if (text.s[startIdx] == L'[' && (lineRunRightX - firstLineLeftX) < kMaxLabelWidthPt) {
        constexpr int kMaxLabelSepPt = 50;
        int bandBot = firstLineY + (firstLineDy > 10 ? firstLineDy : 10);
        int bodyIdx = -1;
        int bodyX = INT_MAX;
        for (int i = 0; i < text.len; i++) {
            if (IsGlyphSpace(text.s[i])) {
                continue;
            }
            Rect r = coords[i];
            if (r.y < firstLineY - 3 || r.y > bandBot) {
                continue;
            }
            if (!column.Contains(r.x) || r.x <= lineRunRightX + 3 || r.x > lineRunRightX + kMaxLabelSepPt) {
                continue;
            }
            if (r.x < bodyX) {
                bodyX = r.x;
                bodyIdx = i;
            }
        }
        if (bodyIdx >= 0) {
            LineRun bodyRun = LineRunExtent(text, coords, bodyIdx, column);
            entryBodyLeftX = bodyRun.leftX;
            columnRightX = std::max(bodyRun.rightX + 40, columnRightX);
        }
    }

    // Measure line pitch within the column; tall bracket glyphs overestimate spacing.
    int linePitch = firstLineDy > 0 ? firstLineDy : 12;
    {
        constexpr int kColWidthMax = 250;
        int nextTop = INT_MAX;
        for (int i = 0; i < text.len; i++) {
            if (IsGlyphSpace(text.s[i])) {
                continue;
            }
            Rect r = coords[i];
            if (r.x < entryLeftX || r.x >= column.right || r.x > firstLineLeftX + kColWidthMax) {
                continue;
            }
            if (r.y > firstLineY + 2 && r.y < nextTop) {
                nextTop = r.y;
            }
        }
        if (nextTop != INT_MAX) {
            int p = nextTop - firstLineY;
            if (p >= 4 && p < linePitch * 2) {
                linePitch = p;
            }
        }
    }

    int scanStartX = entryBodyLeftX >= 0 ? entryBodyLeftX : firstLineLeftX;
    int right = FindColumnRight(text, coords, scanStartX, firstLineY - (2 * linePitch), firstLineY + (6 * linePitch),
                                (int)mediabox.dx);
    if (right > firstLineLeftX) {
        columnRightX = right;
    }
    columnRightX = std::min(columnRightX, column.right - 1);

    // Bracket entries use the next label's y-coordinate because PDF text order can interleave entries.
    if (text.s[startIdx] == L'[') {
        int entryYBoundary = (int)mediabox.dy;
        // A final entry without a sibling may continue in the next column.
        bool foundSibling = false;
        for (int i = 0; i < text.len; i++) {
            if (i == startIdx) {
                continue;
            }
            if (text.s[i] != L'[') {
                continue;
            }
            Rect r = coords[i];
            // Allow a small prefix before the sibling label, excluding indented body-text brackets.
            if (r.x < firstLineLeftX - 5 || r.x > firstLineLeftX + 30) {
                continue;
            }
            // Half a glyph height distinguishes the next line even when a tall bracket spans the line pitch.
            if (r.y <= firstLineY + (firstLineDy / 2)) {
                continue;
            }
            if (r.y < entryYBoundary) {
                entryYBoundary = r.y;
                foundSibling = true;
            }
        }
        // Cap to a reasonable entry height so a last-on-page entry (no next
        // "[") doesn't sweep the page footer / page number into the popup.
        constexpr int kMaxBracketEntryPt = 250;
        int capY = firstLineY + kMaxBracketEntryPt;
        entryYBoundary = std::min(capY, entryYBoundary);
        // Exclude the next entry's glyphs even when their tops differ slightly from its bracket.
        entryYBoundary -= 6;
        // Stop at a paragraph gap so the final entry excludes the footer.
        {
            // Use line pitch; bracket height can exceed line spacing.
            int lineH = linePitch;
            int gapThresh = lineH * 3 / 2;
            gapThresh = std::max(gapThresh, 12);
            int prevBottom = firstLineY + lineH;
            int blockBottom = prevBottom;
            for (;;) {
                int nextBottom = -1;
                for (int i = 0; i < text.len; i++) {
                    if (IsGlyphSpace(text.s[i])) {
                        continue;
                    }
                    Rect r = coords[i];
                    if (r.x < entryLeftX || r.x > columnRightX) {
                        continue;
                    }
                    // a glyph on a line strictly below the current block but
                    // within one gap of it (line tops cluster near the top y)
                    if (r.y <= prevBottom - 2 || r.y > prevBottom + gapThresh) {
                        continue;
                    }
                    nextBottom = std::max(r.y + r.dy, nextBottom);
                }
                if (nextBottom <= prevBottom) {
                    break;
                }
                blockBottom = nextBottom;
                prevBottom = nextBottom;
            }
            entryYBoundary = std::min(blockBottom + 1, entryYBoundary);
        }
        int bMinX = INT_MAX, bMinY = INT_MAX, bMaxX = INT_MIN, bMaxY = INT_MIN;
        for (int i = 0; i < text.len; i++) {
            if (IsGlyphSpace(text.s[i])) {
                continue;
            }
            Rect r = coords[i];
            if (r.x < entryLeftX || r.x > columnRightX) {
                continue;
            }
            if (r.y < firstLineY - 5) {
                continue;
            }
            if (r.y >= entryYBoundary) {
                continue;
            }
            bMinX = std::min(r.x, bMinX);
            bMinY = std::min(r.y, bMinY);
            bMaxX = std::max(r.x + r.dx, bMaxX);
            bMaxY = std::max(r.y + r.dy, bMaxY);
        }
        if (bMinX != INT_MAX && (bMaxX - bMinX) >= 50 && (bMaxY - bMinY) >= 12) {
            RectF box{(float)bMinX - kEntryPadPt, (float)bMinY - kEntryPadPt,
                      (float)(bMaxX - bMinX) + (2.f * kEntryPadPt), (float)(bMaxY - bMinY) + (2.f * kEntryPadPt)};
            ClipToMediabox(box, mediabox);
            if (box.dx >= 50.f && box.dy >= 20.f) {
                // Without a sibling or further body text, look for continuation in the next column.
                if (continuationOut && !foundSibling) {
                    // Short footer tokens do not count as following body text.
                    constexpr int kMinBodyLineWidthPt = 30;
                    bool moreBelowInColumn = false;
                    for (int i = 0; i < text.len && !moreBelowInColumn; i++) {
                        if (IsGlyphSpace(text.s[i])) {
                            continue;
                        }
                        Rect r = coords[i];
                        if (r.x < entryLeftX || r.x > columnRightX) {
                            continue;
                        }
                        if (r.y <= bMaxY) {
                            continue;
                        }
                        LineRun footerRun = LineRunExtent(text, coords, i);
                        // Exclude footer lines that span both columns.
                        bool confinedToColumn = footerRun.rightX <= columnRightX + 10;
                        if (footerRun.rightX - footerRun.leftX >= kMinBodyLineWidthPt && confinedToColumn) {
                            moreBelowInColumn = true;
                        }
                    }
                    if (!moreBelowInColumn) {
                        *continuationOut = FindColumnWrapContinuation(text, coords, mediabox, columnRightX);
                    }
                }
                if (pageWrapOut && !foundSibling && NoColumnTextBelow(text, coords, box)) {
                    // continuation lines align with the body after the label
                    pageWrapOut->mayWrap = true;
                    pageWrapOut->indentDx = entryBodyLeftX > firstLineLeftX ? entryBodyLeftX - firstLineLeftX : 0;
                }
                return box;
            }
        }
        // Fall through to the iterative-scan logic on degenerate result.
    }

    int endIdx = text.len;
    // Track overlapping glyph bounds rather than identical tops; fonts and extraction order vary.
    int currentLineY = firstLineY;
    int currentLineMaxBottom = firstLineY + firstLineDy;
    int prevBottom = firstLineY + firstLineDy;
    int lineHeight = firstLineDy;

    // Indent changes distinguish author-year entries.
    int currentLineLeftX = firstLineLeftX;
    int prevLineLeftX = INT_MAX;
    // Right edges tell a wrapped line from a sibling in flush-left entries.
    int currentLineRightX = coords[startIdx].x + coords[startIdx].dx;
    int prevLineRightX = -1;
    // In-entry leading of flush-left entries; linePitch is the gap to the next
    // entry when this entry has a single line. Only extra leading between
    // entries tells a wrap from a sibling: with uniform leading (e.g. a list of
    // single-line entries) every aligned line stays a sibling.
    bool entryLeading = false;
    int wrapPitch =
        MinLinePitch(text, coords, entryLeftX, columnRightX, firstLineY - (3 * linePitch), firstLineY + (8 * linePitch),
                     firstLineDy, std::max(4, firstLineDy / 2), &entryLeading);
    if (wrapPitch <= 0 || wrapPitch > linePitch) {
        wrapPitch = linePitch;
    }
    // X of the entry's continuation lines (captured from line 2). -1 = unknown.
    int indentX = -1;
    // An aligned sibling with no hanging indent identifies a description list, even for single-line entries.
    bool descListSibling = false;
    // Whether the scan ended at a following entry (vs. running out of column
    // text): only a sibling-less entry can continue on the next page.
    bool sawSibling = false;

    for (int i = startIdx + 1; i < text.len; i++) {
        WCHAR c = text.s[i];
        if (IsGlyphSpace(c)) {
            continue;
        }
        Rect r = coords[i];

        // Stop on column wrap: y goes significantly above the current row.
        if (r.y < firstLineY - 5) {
            endIdx = i;
            break;
        }
        // Skip glyphs in other columns (left or right of the entry's column).
        if (r.x < entryLeftX || r.x > columnRightX) {
            continue;
        }

        // Small punctuation must not trigger a new line or distort its spacing.
        bool isMajorGlyph = (r.dy * 2 >= firstLineDy);
        bool isNewLine = isMajorGlyph && (r.y > currentLineMaxBottom - 2);
        if (isNewLine) {
            prevLineLeftX = currentLineLeftX;
            prevLineRightX = currentLineRightX;
            currentLineLeftX = r.x;
            currentLineRightX = r.x + r.dx;
            // Measure gaps from the immediately preceding line.
            prevBottom = currentLineMaxBottom;
        } else {
            if (r.x < currentLineLeftX) {
                currentLineLeftX = r.x;
            }
            if (r.x + r.dx > currentLineRightX) {
                currentLineRightX = r.x + r.dx;
            }
        }

        bool pastFirstLine = (r.y > firstLineY + (firstLineDy * 3 / 4) + 2);
        bool atFirstLineLeftX = (r.x >= firstLineLeftX - 5 && r.x <= firstLineLeftX + 5);

        // Capture the continuation X from the entry's second line.
        if (isNewLine && pastFirstLine && indentX < 0 && !atFirstLineLeftX) {
            indentX = r.x;
        }

        // Aligned brackets or a return from a hanging indent start a sibling.
        // An aligned new line with no continuation indent also counts, unless
        // it wraps a flush-left entry: where entries are separated by extra
        // leading, an aligned line at the tight in-entry pitch after a line
        // that filled the column is a continuation.
        bool alignedNewLine = isNewLine && pastFirstLine && atFirstLineLeftX && prevLineLeftX != INT_MAX;
        bool prevIndented = prevLineLeftX < firstLineLeftX - 5 || prevLineLeftX > firstLineLeftX + 5;
        bool prevLineFull = prevLineRightX >= columnRightX - 15;
        bool regularPitch = (r.y - currentLineY) * 8 <= wrapPitch * 9;
        bool wrappedLine = alignedNewLine && !prevIndented && prevLineFull && regularPitch && entryLeading;
        bool nextEntry =
            (c == L'[' && atFirstLineLeftX) || (alignedNewLine && (prevIndented || indentX < 0) && !wrappedLine);

        // Paragraph gaps end the entry; an aligned next line identifies a sibling.
        if (nextEntry || r.y > prevBottom + (lineHeight * 5 / 4)) {
            descListSibling = atFirstLineLeftX;
            sawSibling = nextEntry;
            endIdx = i;
            break;
        }
        // (e) Cap entries without a hanging indent at six lines to avoid swallowing the next entry.
        WCHAR entryFirstC = text.s[startIdx];
        bool markedEntry = (entryFirstC == L'[' || entryFirstC == L'(' || (entryFirstC >= L'0' && entryFirstC <= L'9'));
        if (!markedEntry && isNewLine && indentX < 0) {
            int linesSinceStart = (lineHeight > 0) ? (r.y - firstLineY + lineHeight - 1) / lineHeight : 0;
            if (linesSinceStart >= 6) {
                endIdx = i;
                break;
            }
        }

        // Track current line height as we go (catches changing leading).
        if (isNewLine) {
            int dy = r.y - currentLineY;
            if (dy > 4 && dy < 60) {
                lineHeight = dy;
            }
            // prevBottom already promoted above (before rule checks).
            currentLineY = r.y;
            currentLineMaxBottom = r.y + r.dy;
        } else {
            // Only major glyphs update line bounds; punctuation would inflate the baseline.
            if (isMajorGlyph) {
                currentLineY = std::min(r.y, currentLineY);
                currentLineMaxBottom = std::max(r.y + r.dy, currentLineMaxBottom);
            }
        }
    }

    int minX = INT_MAX, minY = INT_MAX, maxX = INT_MIN, maxY = INT_MIN;
    for (int i = startIdx; i < endIdx; i++) {
        if (IsGlyphSpace(text.s[i])) {
            continue;
        }
        Rect r = coords[i];
        // Exclude glyphs that aren't in the entry's column.
        if (r.x < entryLeftX || r.x > columnRightX) {
            continue;
        }
        if (r.y < firstLineY - 5) {
            continue;
        }
        minX = std::min(r.x, minX);
        minY = std::min(r.y, minY);
        maxX = std::max(r.x + r.dx, maxX);
        maxY = std::max(r.y + r.dy, maxY);
    }
    if (minX == INT_MAX) {
        return LandscapeBox(mediabox, destX, destY, text, coords);
    }

    RectF box{(float)minX - kEntryPadPt, (float)minY - kEntryPadPt, (float)(maxX - minX) + (2.f * kEntryPadPt),
              (float)(maxY - minY) + (2.f * kEntryPadPt)};
    ClipToMediabox(box, mediabox);
    if (box.dx < 50.f || box.dy < 20.f) {
        return LandscapeBox(mediabox, destX, destY, text, coords);
    }
    // A caption below the box identifies a figure or listing, even if its text resembles bracket entries.
    {
        int boxBottomY = (int)(box.y + box.dy);
        for (int i = 0; i < text.len; i++) {
            if (coords[i].y <= boxBottomY) {
                continue;
            }
            if (IsCaptionLabelAt(text, i)) {
                // LandscapeBox extends to the caption without swallowing following paragraphs.
                return LandscapeBox(mediabox, destX, destY, text, coords);
            }
        }
    }
    // Bracket labels identify bibliography entries.
    if (text.s[startIdx] == L'[') {
        if (pageWrapOut && !sawSibling && NoColumnTextBelow(text, coords, box)) {
            pageWrapOut->mayWrap = true;
            pageWrapOut->indentDx = indentX > firstLineLeftX ? indentX - firstLineLeftX : 0;
        }
        return box;
    }
    // A wide continuation offset is a table column gap, not a hanging indent.
    if (indentX > 0 && (indentX - firstLineLeftX) > 80) {
        return LandscapeBox(mediabox, destX, destY, text, coords);
    }
    // Numbers and heading labels distinguish sections or captions from author-year entries.
    WCHAR firstC = text.s[startIdx];
    bool digitStart = (firstC >= L'0' && firstC <= L'9');
    bool labelStart = MatchesLabelWords(text, startIdx, gCaptionWords, LabelKind::Heading) ||
                      MatchesLabelWords(text, startIdx, gHeadingWords, LabelKind::Heading);
    if (digitStart || labelStart) {
        return LandscapeBox(mediabox, destX, destY, text, coords);
    }
    // Dense code punctuation identifies a listing; include its caption in the landscape view.
    {
        int codeChars = 0;
        int totalChars = 0;
        for (int i = startIdx; i < endIdx; i++) {
            WCHAR c = text.s[i];
            if (IsGlyphSpace(c)) {
                continue;
            }
            totalChars++;
            if (c == L'{' || c == L'}' || c == L';' || c == L'(' || c == L')') {
                codeChars++;
            }
        }
        if (totalChars > 50 && codeChars * 12 > totalChars) {
            return LandscapeBox(mediabox, destX, destY, text, coords);
        }
    }
    // Keep the fitted box when an aligned sibling identifies a list or footnote entry.
    if (descListSibling) {
        return box;
    }
    // Isolated single lines may be captions, headings or in-text destinations.
    if (box.dy < 30.f && indentX < 0) {
        return LandscapeBox(mediabox, destX, destY, text, coords);
    }
    // Keep the fitted author-year entry.
    if (pageWrapOut && !sawSibling && NoColumnTextBelow(text, coords, box)) {
        pageWrapOut->mayWrap = true;
        pageWrapOut->indentDx = indentX > firstLineLeftX ? indentX - firstLineLeftX : 0;
    }
    return box;
}
