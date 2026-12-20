/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/AutoWin.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/PlatformFont.h"
#include "gui/Gfx.h"

#include "Theme.h"
#include "FilterHighlightDraw.h"

// Ink that stays readable on a solid highlight underlay (black on yellow).
static Color TextColorContrasting(Color bg) {
    int lum = (GetRValue(bg) * 299 + GetGValue(bg) * 587 + GetBValue(bg) * 114) / 1000;
    return lum >= 140 ? kColBlack : kColWhite;
}

static Color FilterMatchBgColor(Color bg) {
    if (IsCurrentThemeDefault()) {
        return kColYellow;
    }
    return AccentColor(bg, 40);
}

// approximate "is this UTF-8 byte part of a word character?": any byte >= 0x80
// is part of a multi-byte rune (CJK / Cyrillic / accented Latin -> treat as a
// word char); ASCII bytes use the same rule as the search engine's isWordChar()
static bool IsWordByte(u8 b) {
    if (b >= 0x80) {
        return true;
    }
    return IsAlNumW(b) || b == '_';
}

void DrawMaybeHighlightedText(Gfx* gfx, Rect rc, Str text, const StrVec& filterWords, Vec<u8>& highlighted, Color colBg,
                              bool isRtl, bool matchWholeWord, u32 drawFlags, PlatformFont* font, Color colText) {
    int nWords = len(filterWords);
    if (nWords == 0) {
        gfx->DrawText(text, rc, drawFlags, font, colText);
        return;
    }

    // find all match ranges in text
    int textLen = text.len;
    u8* hl = VecGrow(highlighted, textLen);
    memset(hl, 0, textLen);
    for (int w = 0; w < nWords; w++) {
        Str word = filterWords[w];
        if (len(word) == 0) {
            continue;
        }
        Str rest = text;
        while (rest) {
            int wordLen = 0;
            int idx = FilterIndexOf(rest, word, &wordLen);
            if (idx < 0) {
                break;
            }
            int off = (int)(rest.s - text.s) + idx;
            int end = off + wordLen;
            // with "match whole word", skip occurrences that sit inside a larger
            // word so the snippet doesn't highlight non-matching substrings (e.g.
            // "cat" inside "category"). Mirrors TextSearch::MatchEnd's boundary
            // rule: a boundary is only required when both sides are word chars.
            bool wholeWordOk = true;
            if (matchWholeWord) {
                bool leftViolation = off > 0 && IsWordByte((u8)text.s[off - 1]) && IsWordByte((u8)text.s[off]);
                bool rightViolation = end < textLen && IsWordByte((u8)text.s[end - 1]) && IsWordByte((u8)text.s[end]);
                wholeWordOk = !leftViolation && !rightViolation;
            }
            if (wholeWordOk) {
                for (int k = 0; k < wordLen && off + k < textLen; k++) {
                    hl[off + k] = 1;
                }
            }
            rest = Str(text.s + end, textLen - end);
        }
    }

    // collect contiguous highlighted ranges (up to 16)
    struct ByteRange {
        int start;
        int end;
    };
    ByteRange byteRanges[16];
    int nRanges = 0;
    {
        int pos = 0;
        while (pos < textLen && nRanges < 16) {
            if (hl[pos]) {
                int start = pos;
                while (pos < textLen && hl[pos]) {
                    pos++;
                }
                byteRanges[nRanges++] = {start, pos};
            } else {
                pos++;
            }
        }
    }

    // measure the string for RTL positioning and the underlay's height
    Size sizeTotal = gfx->MeasureText(text, font);
    int strOriginX = rc.x;
    if (isRtl) {
        strOriginX = rc.x + rc.dx - sizeTotal.dx;
    }
    // the underlay covers the text's line, not the whole row
    int hlY = rc.y;
    int hlDy = rc.dy;
    if ((drawFlags & gfxTextVCenter) && sizeTotal.dy < rc.dy) {
        hlY = rc.y + ((rc.dy - sizeTotal.dy) / 2);
        hlDy = sizeTotal.dy;
    }

    // compute pixel rectangles for each highlighted range
    Rect highlightRects[16];
    for (int i = 0; i < nRanges; i++) {
        Size sizeStart = gfx->MeasureText(Str(text.s, byteRanges[i].start), font);
        Size sizeEnd = gfx->MeasureText(Str(text.s, byteRanges[i].end), font);
        highlightRects[i] = {strOriginX + sizeStart.dx, hlY, sizeEnd.dx - sizeStart.dx, hlDy};
    }

    // draw highlight background rectangles for matches
    Color highlightCol = FilterMatchBgColor(colBg);
    for (int i = 0; i < nRanges; i++) {
        // highlightRects are computed from the full (untruncated) string, but
        // the text is drawn clipped/ellipsized to rc. Clip to rc so a match
        // in the truncated-away tail doesn't paint a stray box outside the label.
        Rect clipped = highlightRects[i].Intersect(rc);
        if (!clipped.IsEmpty()) {
            gfx->FillRect(clipped, highlightCol);
        }
    }

    // draw the whole string at once over the highlights
    gfx->DrawText(text, rc, drawFlags, font, colText);
}

// Horizontal scrolling can move text into the indent, so use the tree's configured background.
void ResolveTreeFilterItemColors(Color treeBg, Color treeTxt, bool isSelected, bool hasFocus, Color* bgOut,
                                 Color* txtOut) {
    if (!bgOut || !txtOut) {
        ReportIf(true);
        return;
    }
    if (!ThemeIsWin11() && isSelected && hasFocus) {
        *bgOut = GetSysColor(COLOR_HIGHLIGHT);
        *txtOut = GetSysColor(COLOR_HIGHLIGHTTEXT);
        return;
    }
    Color base = IsSpecialColor(treeBg) ? ThemeControlBackgroundColor() : treeBg;
    if (ThemeIsWin11()) {
        *bgOut = isSelected ? Win11ListSelectionColor(base, hasFocus) : base;
        *txtOut = IsSpecialColor(treeTxt) ? ThemeWindowTextColor() : treeTxt;
        return;
    }
    // Theme the unfocused selection to keep dark-mode text legible (#5848).
    *bgOut = isSelected ? AccentColor(base, 40) : base;
    *txtOut = IsSpecialColor(treeTxt) ? ThemeWindowTextColor() : treeTxt;
}

int Win11TreeSelectionInsetDx() {
    return DpiScale(4);
}

// round the outer corners of `sel` into `bg` without overwriting pixels inside the curve
static void RoundCornersOver(Gfx* gfx, Rect sel, int radius, Color fill, Color bg) {
    for (int corner = 0; corner < 4; corner++) {
        bool right = corner == 1 || corner == 3;
        bool bottom = corner >= 2;
        for (int j = 0; j < radius; j++) {
            for (int i = 0; i < radius; i++) {
                // distance of the pixel's center from the corner circle's center
                float dx = (float)radius - ((float)i + 0.5f);
                float dy = (float)radius - ((float)j + 0.5f);
                float outside = sqrtf((dx * dx) + (dy * dy)) - (float)radius + 0.5f;
                if (outside <= 0.f) {
                    continue;
                }
                float a = outside >= 1.f ? 0.f : 1.f - outside;
                int x = right ? sel.Right() - 1 - i : sel.x + i;
                int y = bottom ? sel.Bottom() - 1 - j : sel.y + j;
                gfx->FillRect({x, y, 1, 1}, BlendOver(fill, bg, (u8)(a * 255.f)));
            }
        }
    }
}

void PaintWin11TreeSelection(Gfx* gfx, Rect row, Color treeBg, Color selBg, bool withPill, int firstRowDy,
                             bool showFocusRing) {
    int insetX = Win11TreeSelectionInsetDx();
    int insetY = std::max(1, DpiScale(2));
    Rect sel = row;
    sel.Inflate(-insetX, -insetY);
    if (sel.dx <= 0 || sel.dy <= 0) {
        return;
    }
    // the tree's ground around the fill: apart from its neighbors, off the edges
    gfx->FillRect({row.x, row.y, row.dx, insetY}, treeBg);
    gfx->FillRect({row.x, sel.Bottom(), row.dx, row.Bottom() - sel.Bottom()}, treeBg);
    gfx->FillRect({row.x, sel.y, insetX, sel.dy}, treeBg);
    gfx->FillRect({sel.Right(), sel.y, row.Right() - sel.Right(), sel.dy}, treeBg);
    int radius = std::min(DpiScale(4), sel.dy / 2);
    RoundCornersOver(gfx, sel, radius, selBg, treeBg);
    if (withPill) {
        int pillDx = DpiScale(3);
        int rowDy = firstRowDy > 0 ? std::min(firstRowDy, sel.dy) : sel.dy;
        int pillDy = std::max(pillDx, std::min(DpiScale(16), rowDy - DpiScale(8)));
        Rect pill = {sel.x, sel.y + ((rowDy - pillDy) / 2), pillDx, pillDy};
        gfx->FillRoundedRect(pill, pillDx / 2, ThemeHotEdgeColor());
    }
    if (showFocusRing) {
        GfxPaintWinUIFocusRing(gfx, sel, radius, IsLightColor(treeBg));
    }
}

static Size MeasureStyledTextPrefix(Gfx* gfx, Str text, int prefixLen, PlatformFont* font, PlatformFont* boldFont,
                                    int boldStart, int boldEnd) {
    Size res{};
    prefixLen = std::min(prefixLen, len(text));
    auto addRun = [&](int start, int end, PlatformFont* runFont) {
        if (end <= start) {
            return;
        }
        Size size = gfx->MeasureText(Str(text.s + start, end - start), runFont);
        res.dx += size.dx;
        res.dy = std::max(res.dy, size.dy);
    };
    addRun(0, std::min(prefixLen, boldStart), font);
    if (prefixLen > boldStart) {
        addRun(boldStart, std::min(prefixLen, boldEnd), boldFont);
    }
    if (prefixLen > boldEnd) {
        addRun(boldEnd, prefixLen, font);
    }
    return res;
}

// TreeView post-paint: repaint the label with multi-word match underlays
// (command-palette style) and, optionally, a bold byte range. `font` should be
// the tree's font (WM_GETFONT) so extents match the control's text; pass nullptr
// to keep the HDC font.
void DrawTreeItemFilterHighlight(Gfx* gfx, Rect labelRect, Str text, const StrVec& filterWords, Color bgCol,
                                 Color txtCol, PlatformFont* font, int boldTextOffset, int boldTextLen) {
    // TreeView has already painted the row. We repaint only the text label:
    // solid bg (selection or window) so themed double-draw artifacts go away,
    // yellow/accent underlays for each match word, then the string in runs so
    // match glyphs use ink that contrasts with the underlay (black on yellow).
    // Drawing the whole label in selection white over yellow made matches
    // disappear on the focused selected row.
    // Use the tree's font for GetTextExtentPoint32 / DrawText or the bars
    // misalign and look oversized relative to the control's text.
    if (len(text) == 0) {
        return;
    }

    int textLen = text.len;
    bool hasBold = font && boldTextOffset >= 0 && boldTextLen > 0 && boldTextOffset < textLen;
    int boldStart = hasBold ? boldTextOffset : textLen;
    int boldEnd = hasBold ? std::min(textLen, boldTextOffset + boldTextLen) : textLen;
    PlatformFont* boldFont = hasBold ? GetBoldPlatformFont(font) : font;
    u8* hl = AllocArrayTemp<u8>(textLen);
    memset(hl, 0, textLen);
    for (int w = 0; w < len(filterWords); w++) {
        Str word = filterWords[w];
        if (len(word) == 0) {
            continue;
        }
        Str rest = text;
        while (len(rest) > 0) {
            int wordLen = 0;
            int idx = FilterIndexOf(rest, word, &wordLen);
            if (idx < 0) {
                break;
            }
            int off = (int)(rest.s - text.s) + idx;
            for (int k = 0; k < wordLen && off + k < textLen; k++) {
                hl[off + k] = 1;
            }
            int skip = idx + wordLen;
            rest.s += skip;
            rest.len -= skip;
        }
    }

    struct ByteRange {
        int start;
        int end;
    };
    ByteRange byteRanges[16];
    int nRanges = 0;
    {
        int pos = 0;
        while (pos < textLen && nRanges < 16) {
            if (hl[pos]) {
                int start = pos;
                while (pos < textLen && hl[pos]) {
                    pos++;
                }
                byteRanges[nRanges++] = {start, pos};
            } else {
                pos++;
            }
        }
    }
    if (nRanges == 0 && !hasBold) {
        return;
    }

    Size sizeFull = MeasureStyledTextPrefix(gfx, text, textLen, font, boldFont, boldStart, boldEnd);
    // center underlay height on the glyph height (labelRect can be taller than
    // the font, which made yellow bars spill into neighboring rows)
    int textTop = labelRect.y + ((labelRect.dy - sizeFull.dy) / 2);
    textTop = std::max(textTop, labelRect.y);
    int textBottom = textTop + sizeFull.dy;
    if (textBottom > labelRect.y + labelRect.dy) {
        textBottom = labelRect.y + labelRect.dy;
        textTop = textBottom - sizeFull.dy;
        textTop = std::max(textTop, labelRect.y);
    }

    // clear label so we do not stack on top of the control's text
    if (hasBold) {
        labelRect.dx = std::max(labelRect.dx, sizeFull.dx);
    }
    gfx->FillRect(labelRect, bgCol);

    Color highlightCol = FilterMatchBgColor(bgCol);
    for (int i = 0; i < nRanges; i++) {
        Size sizeStart = MeasureStyledTextPrefix(gfx, text, byteRanges[i].start, font, boldFont, boldStart, boldEnd);
        Size sizeEnd = MeasureStyledTextPrefix(gfx, text, byteRanges[i].end, font, boldFont, boldStart, boldEnd);
        Rect hr{labelRect.x + sizeStart.dx, textTop, sizeEnd.dx - sizeStart.dx, textBottom - textTop};
        Rect clipped = hr.Intersect(labelRect);
        if (!clipped.IsEmpty()) {
            gfx->FillRect(clipped, highlightCol);
        }
    }

    // Draw non-match runs in the row text color (white when selected+focused);
    // match runs use ink that contrasts with the underlay so yellow+white does
    // not wash out. Prefix extents keep run x positions aligned with underlays.
    Color matchTxtCol = TextColorContrasting(highlightCol);
    int pos = 0;
    while (pos < textLen) {
        bool isHl = hl[pos] != 0;
        bool isBold = hasBold && pos >= boldStart && pos < boldEnd;
        int start = pos;
        while (pos < textLen && (hl[pos] != 0) == isHl && (hasBold && pos >= boldStart && pos < boldEnd) == isBold) {
            pos++;
        }
        Size sizeStart = MeasureStyledTextPrefix(gfx, text, start, font, boldFont, boldStart, boldEnd);
        Str run(text.s + start, pos - start);
        if (len(run) == 0) {
            continue;
        }
        Rect runRect = labelRect;
        runRect.x = labelRect.x + sizeStart.dx;
        runRect.y = textTop;
        runRect.dy = textBottom - textTop;
        PlatformFont* runFont = isBold ? boldFont : font;
        gfx->DrawText(run, runRect, gfxTextSingleLine | gfxTextNoClip, runFont, isHl ? matchTxtCol : txtCol);
    }
}
