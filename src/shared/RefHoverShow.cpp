/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"

#include "DocController.h"
#include "EngineBase.h"
#include "RefHover.h"

// Zero leaves that axis under automatic control.
Size RefHoverPopupLimits() {
    auto pixels = [](int v) { return v > 0 ? DpiScale(limitValue(v, 64, 8192)) : 0; };
    return Size(pixels(gSettings->citationHoverMaxWidth), pixels(gSettings->citationHoverMaxHeight));
}

enum class MissingEntry {
    Empty,
    Landscape,
};

// the page's text with watermark glyphs dropped and glyphs snapped to lines
static TempWStr RegionTextTemp(EngineBase* engine, int pageNo, Rect** coordsOut) {
    Rect* coords = nullptr;
    int textLen = 0;
    Str textUtf8 = engine->GetTextForPage(pageNo, &textLen, &coords);
    TempWStr text = RefHoverPageTextToWStrTemp(textUtf8);
    *coordsOut = coords;
    if (!coords || len(text) == 0) {
        return text;
    }
    WCHAR* cleanText = AllocArrayTemp<WCHAR>(textLen);
    Rect* cleanCoords = AllocArrayTemp<Rect>(textLen);
    int cleanLen = StripWatermarkGlyphs(text, coords, cleanText, cleanCoords);
    WCHAR* noLinenoText = AllocArrayTemp<WCHAR>(cleanLen);
    Rect* noLinenoCoords = AllocArrayTemp<Rect>(cleanLen);
    RectF mediabox = engine->PageMediabox(pageNo);
    cleanLen =
        StripMarginLineNumberGlyphs(WStr(cleanText, cleanLen), cleanCoords, mediabox, noLinenoText, noLinenoCoords);
    Rect* normCoords = AllocArrayTemp<Rect>(cleanLen);
    NormalizeGlyphLines(noLinenoCoords, normCoords, cleanLen);
    *coordsOut = normCoords;
    return WStr(noLinenoText, cleanLen);
}

static RectF DetectNoteRegion(EngineBase* engine, int pageNo, RectF mediabox, float destY) {
    AutoArenaSavepoint tempScope;
    Rect* coords = nullptr;
    TempWStr text = RegionTextTemp(engine, pageNo, &coords);
    return NoteBox(mediabox, destY, text, coords);
}

// the footnote text at the bottom of the marker's own page (see FindFootnoteBox)
static RectF DetectFootnoteOnSourcePage(EngineBase* engine, int srcPage, RectF srcRect) {
    if (srcPage < 1 || srcPage > engine->PageCount() || srcRect.dx <= 0.f) {
        return RectF{};
    }
    AutoArenaSavepoint tempScope;
    Rect* coords = nullptr;
    TempWStr text = RegionTextTemp(engine, srcPage, &coords);
    return FindFootnoteBox(text, coords, engine->PageMediabox(srcPage), srcRect);
}

static RectF DetectRegion(EngineBase* engine, int pageNo, RectF mediabox, float destX, float destY, RectF* continuation,
                          MissingEntry missingEntry, EntryPageWrap* pageWrap) {
    *pageWrap = {};
    AutoArenaSavepoint tempScope;

    Rect* normCoords = nullptr;
    TempWStr text = RegionTextTemp(engine, pageNo, &normCoords);

    RectF region = DetectEquationBox(text, normCoords, mediabox, destX, destY);
    if (region.dx <= 0.f || region.dy <= 0.f) {
        region = DetectEntryBox(text, normCoords, mediabox, destX, destY, continuation, pageWrap);
    }
    if ((region.dx <= 0.f || region.dy <= 0.f) && missingEntry == MissingEntry::Landscape) {
        region = LandscapeBox(mediabox, destX, destY, text, normCoords);
    }
    return region;
}

// pageZoom is the destination page's current display zoom (px-per-pt) —
// used as the initial render zoom so popup text height matches the page.
void RefHoverOnTimer(RefHoverState* s, EngineBase* engine, float pageZoom) {
    if (!s || !engine || s->pending.destPage <= 0) {
        return;
    }
    if (s->hitEngine != engine) {
        if (s->hitEngine) {
            s->hitEngine->Release();
        }
        s->hitEngine = engine;
        engine->AddRef();
    }
    int destPage = s->pending.destPage;
    float destX = s->pending.destX;
    float destY = s->pending.destY;

    RectF mediabox = engine->PageMediabox(destPage);
    if (mediabox.dx <= 0.f || mediabox.dy <= 0.f) {
        return;
    }
    // the footnote text on the marker's own page, when the link's destination
    // is unusable (e.g. hyperref's broken page-1 /Fit "Hfootnote.n" dests)
    RectF region = s->pending.destRegion;
    bool hasDestRegion = !region.IsEmpty();
    RectF srcNoteRegion{};
    if (!hasDestRegion && (destY <= 0.f || destY >= mediabox.dy - 1.f)) {
        destY = 0.f;
        float resolved = RefHoverResolveDestYFromSourceText(engine, s->pending.srcPage, s->pending.srcRect, destPage);
        if (resolved >= 0.f) {
            destY = resolved;
            destX = std::max(destX, 0.f);
        } else if (s->pending.brokenPdfFootnote && destPage != s->pending.srcPage) {
            srcNoteRegion = DetectFootnoteOnSourcePage(engine, s->pending.srcPage, s->pending.srcRect);
            if (srcNoteRegion.dx > 0.f && srcNoteRegion.dy > 0.f) {
                destPage = s->pending.srcPage;
                mediabox = engine->PageMediabox(destPage);
            }
        }
    }

    float linkZoom = s->pending.destZoom;
    bool useLinkZoom = !hasDestRegion && (linkZoom > 0.f);
    if (useLinkZoom && pageZoom > linkZoom) {
        linkZoom = pageZoom;
    }

    // Set when a bracket-style entry wraps across a 2-column page break (e.g.
    // "[63]"): a second crop, stitched below `region` in the delivered
    // bitmap. Empty (dx/dy <= 0) otherwise.
    RectF continuation{};
    EntryPageWrap pageWrap;
    RectF noteRegion =
        !hasDestRegion && s->pending.noteRef ? DetectNoteRegion(engine, destPage, mediabox, destY) : RectF{};
    if (hasDestRegion) {
        region = region.Intersect(mediabox);
    } else if (noteRegion.dx > 0.f && noteRegion.dy > 0.f) {
        region = noteRegion;
    } else if (srcNoteRegion.dx > 0.f && srcNoteRegion.dy > 0.f) {
        region = srcNoteRegion;
    } else if (useLinkZoom) {
        region = RectF{0.f, destY, mediabox.dx, mediabox.dy - destY};
    } else {
        region = DetectRegion(engine, destPage, mediabox, destX, destY, &continuation, MissingEntry::Empty, &pageWrap);
        bool regionEmpty = region.dx <= 0.f || region.dy <= 0.f;
        bool searchNext = regionEmpty || ShouldSearchNextPage(mediabox, destY);
        if (searchNext && !regionEmpty) {
            float currentY = RefHoverResolveDestYFromSourceText(engine, s->pending.srcPage, s->pending.srcRect,
                                                                destPage, RefHoverTextMatch::Best);
            searchNext = currentY < 0.f;
        }

        float nextY = -1.f;
        if (searchNext) {
            int nextPage = destPage + 1;
            if (nextPage <= engine->PageCount()) {
                nextY = RefHoverResolveDestYFromSourceText(engine, s->pending.srcPage, s->pending.srcRect, nextPage,
                                                           RefHoverTextMatch::Best);
            }
            if (nextY >= 0.f) {
                destPage = nextPage;
                destY = nextY;
                destX = std::max(destX, 0.f);
                mediabox = engine->PageMediabox(destPage);
                region = DetectRegion(engine, destPage, mediabox, destX, destY, &continuation, MissingEntry::Landscape,
                                      &pageWrap);
            }
        }
        if (regionEmpty && nextY < 0.f) {
            region = DetectRegion(engine, destPage, mediabox, destX, destY, &continuation, MissingEntry::Landscape,
                                  &pageWrap);
        }
    }
    // The entry ends its column with nothing below: look for its tail at the
    // top of the next page's reference column and stitch it below the popup.
    int continuationPageNo = 0;
    if (pageWrap.mayWrap && continuation.dx <= 0.f && destPage < engine->PageCount()) {
        AutoArenaSavepoint tempScope;
        Rect* nextCoords = nullptr;
        TempWStr nextText = RegionTextTemp(engine, destPage + 1, &nextCoords);
        RectF nextMediabox = engine->PageMediabox(destPage + 1);
        RectF tail = FindPageWrapContinuation(nextText, nextCoords, nextMediabox, pageWrap.indentDx);
        if (tail.dx > 0.f && tail.dy > 0.f) {
            continuation = tail;
            continuationPageNo = destPage + 1;
        }
    }
    bool hasContinuation = continuation.dx > 0.f && continuation.dy > 0.f;
    s->displayed.userZoom = 1.f;
    float baseZoom = kRefHoverRenderZoom;
    if (useLinkZoom) {
        baseZoom = linkZoom;
    } else if (pageZoom > 0.f) {
        baseZoom = pageZoom;
    }

    int popupWCap = RefHoverPopupWidthCap(s, DpiScale(kRefHoverMaxPopupWidth));
    // Combined content extent (region stacked above continuation, if any) used
    // for sizing below; req.region itself stays just the primary crop.
    float contentDy = region.dy + (hasContinuation ? continuation.dy : 0.f);
    float contentDx = hasContinuation && continuation.dx > region.dx ? continuation.dx : region.dx;

    int popupHCap;
    int cursorPad = DpiScale(kRefHoverCursorPad);
    if (contentDy > 250.f && s->pending.pageScreenRect.dy > 0) {
        Rect pr = s->pending.pageScreenRect;
        int curY = s->pending.screenPt.y;
        int spaceAbove = curY - pr.y - cursorPad;
        int spaceBelow = (pr.y + pr.dy) - curY - cursorPad;
        int maxSpace = (spaceAbove > spaceBelow) ? spaceAbove : spaceBelow;
        maxSpace = std::max(maxSpace, 0);
        int pageBased = pr.dy * 75 / 100;
        popupHCap = (pageBased > maxSpace) ? pageBased : maxSpace;
    } else {
        popupHCap = DpiScale(kRefHoverMaxPopupHeight);
        if (s->pending.pageScreenRect.dy > 0) {
            int pageBased = s->pending.pageScreenRect.dy * 45 / 100;
            popupHCap = std::min(pageBased, popupHCap);
        }
    }
    Size limits = RefHoverPopupLimits();
    if (limits.dx) {
        popupWCap = limits.dx;
    }
    if (limits.dy) {
        popupHCap = limits.dy;
    }
    int border = DpiScale(kRefHoverBorder);
    float availH = (float)(popupHCap - (2 * border));
    float availW = (float)(popupWCap - (2 * border));
    if (useLinkZoom) {
        float wantW = availW / baseZoom;
        float wantH = availH / baseZoom;
        float maxW = mediabox.dx - region.x;
        float maxH = mediabox.dy - region.y;
        wantW = std::min(wantW, maxW);
        wantH = std::min(wantH, maxH);
        wantW = std::max(wantW, 1.f);
        wantH = std::max(wantH, 1.f);
        region.dx = wantW;
        region.dy = wantH;
    } else {
        if (contentDy > 0.f && contentDy * baseZoom > availH) {
            baseZoom = availH / contentDy;
        }
        if (contentDx > 0.f && contentDx * baseZoom > availW) {
            baseZoom = availW / contentDx;
        }
    }
    baseZoom = std::max(baseZoom, kRefHoverMinUserZoom);
    s->displayed.baseZoom = baseZoom;

    RefHoverState::RenderRequest req;
    req.pageNo = destPage;
    req.zoom = s->displayed.baseZoom * s->displayed.userZoom;
    req.region = region;
    if (hasContinuation) {
        req.continuationRegion = continuation;
        req.continuationPageNo = continuationPageNo;
    }
    req.showPopup = true;
    req.screenPt = s->pending.screenPt;
    req.destPageRaw = s->pending.destPage;
    req.destXRaw = s->pending.destX;
    req.destYRaw = s->pending.destY;
    req.srcPageRaw = s->pending.srcPage;
    req.srcRectRaw = s->pending.srcRect;
    RefHoverRequestRender(s, engine, req);
}
