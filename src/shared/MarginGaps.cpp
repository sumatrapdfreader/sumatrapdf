/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates), Canvas.cpp.

#include "base/Base.h"
#include "base/Win.h"
#include "gui/UIModels.h"

#include "gui/Dpi.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "Theme.h"
#include "MarginGaps.h"

// The page-space edges of a page that face the bottom (or top) of the screen.
// PageMarginTrimmedEdges / PageMarginExpandedEdges already speak screen edges
// (upside down they are swapped there), so a page upright or upside down has
// them as they are. A page turned on its side is not trimmed at all.
static int PageEdgesFacing(DisplayModel* dm, int pageNo, bool screenBottom) {
    int rot = NormalizeRotation(dm->PageRotation(pageNo));
    if (rot == 90 || rot == 270) {
        return 0;
    }
    return screenBottom ? kPageEdgeBottom : kPageEdgeTop;
}

// The shown page laid out directly under (or over) pageNo, or 0. Read from the
// layout rather than from page numbers, so it holds for every display mode;
// in the one-page-at-a-time modes no other page is shown and there is none.
static int AdjacentPage(DisplayModel* dm, int pageNo, bool below) {
    PageInfo* pi = dm->GetPageInfo(pageNo);
    if (!pi || !pi->isShown) {
        return 0;
    }
    Rect r = pi->pos;
    // a row holds at most two pages, so the neighbor is a page number or two away
    constexpr int kSearch = 3;
    int best = 0;
    int bestDist = INT_MAX;
    int from = std::max(1, pageNo - kSearch);
    int to = std::min(dm->PageCount(), pageNo + kSearch);
    for (int p = from; p <= to; p++) {
        PageInfo* q = (p == pageNo) ? nullptr : dm->GetPageInfo(p);
        if (!q || !q->isShown) {
            continue;
        }
        Rect o = q->pos;
        bool sameColumn = o.x < r.x + r.dx && r.x < o.x + o.dx;
        int dist = below ? o.y - (r.y + r.dy) : r.y - (o.y + o.dy);
        if (sameColumn && dist >= 0 && dist < bestDist) {
            bestDist = dist;
            best = p;
        }
    }
    return best;
}

bool MarginGapOpen(DisplayModel* dm, const MarginGap& g) {
    bool aboveOpen = g.above && (dm->PageMarginExpandedEdges(g.above) & PageEdgesFacing(dm, g.above, true));
    bool belowOpen = g.below && (dm->PageMarginExpandedEdges(g.below) & PageEdgesFacing(dm, g.below, false));
    return aboveOpen || belowOpen;
}

bool MarginGapTrimmed(DisplayModel* dm, const MarginGap& g) {
    bool aboveCut = g.above && (dm->PageMarginTrimmedEdges(g.above) & PageEdgesFacing(dm, g.above, true));
    bool belowCut = g.below && (dm->PageMarginTrimmedEdges(g.below) & PageEdgesFacing(dm, g.below, false));
    return aboveCut || belowCut;
}

static void SetMarginGapOpen(DisplayModel* dm, const MarginGap& g, bool open) {
    if (g.above) {
        dm->SetPageMarginExpanded(g.above, PageEdgesFacing(dm, g.above, true), open);
    }
    if (g.below) {
        dm->SetPageMarginExpanded(g.below, PageEdgesFacing(dm, g.below, false), open);
    }
}

// only the model of a window showing a fixed-page document with a vertical trim
static DisplayModel* GapModel(MainWindow* win) {
    if (!win || !win->IsDocLoaded()) {
        return nullptr;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->HasVerticalTrim()) {
        return nullptr;
    }
    return dm;
}

void CollectMarginGaps(MainWindow* win, Vec<MarginGap>& gaps) {
    DisplayModel* dm = GapModel(win);
    if (!dm) {
        return;
    }
    int dx = DpiScale(64);
    int dy = DpiScale(18);
    int inset = DpiScale(12);
    auto add = [&](int above, int below, const Rect& page, int centerY) {
        MarginGap g;
        g.above = above;
        g.below = below;
        if (!MarginGapTrimmed(dm, g) && !MarginGapOpen(dm, g)) {
            return;
        }
        // held to the right, out of the way of drop caps and initials, which
        // sit at the left of the text block
        g.badge = Rect{page.x + page.dx - dx - inset, centerY - dy / 2, dx, dy};
        VecAppend(gaps, g);
    };
    for (int pageNo = 1; pageNo <= dm->PageCount(); pageNo++) {
        PageInfo* pi = dm->GetPageInfo(pageNo);
        if (!pi || !pi->isShown || pi->visibleRatio <= 0.0f) {
            continue;
        }
        Rect r = pi->pageOnScreen;
        int pageBottom = r.y + r.dy;
        int below = AdjacentPage(dm, pageNo, true);
        if (below) {
            // centred in the gutter, so it reads as belonging to both pages
            add(pageNo, below, r, (pageBottom + dm->GetPageInfo(below)->pageOnScreen.y) / 2);
        } else {
            add(pageNo, 0, r, pageBottom);
        }
        int above = AdjacentPage(dm, pageNo, false);
        if (!above) {
            add(0, pageNo, r, r.y);
        } else if (dm->GetPageInfo(above)->visibleRatio <= 0.0f) {
            // the page above is scrolled away, so the loop does not reach it,
            // but the gap between the two can still be in view
            Rect ra = dm->GetPageInfo(above)->pageOnScreen;
            add(above, pageNo, r, (ra.y + ra.dy + r.y) / 2);
        }
    }
}

bool MarginGapsOnLeftDown(MainWindow* win, int x, int y) {
    DisplayModel* dm = GapModel(win);
    if (!dm) {
        return false;
    }
    Vec<MarginGap> gaps;
    CollectMarginGaps(win, gaps);
    Point pt{x, y};
    for (const MarginGap& g : gaps) {
        if (!g.badge.Contains(pt)) {
            continue;
        }
        // frees the pages' tiles and relayouts keeping the scroll position
        SetMarginGapOpen(dm, g, !MarginGapOpen(dm, g));
        win->RedrawAll(true);
        return true;
    }
    return false;
}

bool MarginGapAtPoint(MainWindow* win, Point pt) {
    if (!GapModel(win)) {
        return false;
    }
    Vec<MarginGap> gaps;
    CollectMarginGaps(win, gaps);
    for (const MarginGap& g : gaps) {
        if (g.badge.Contains(pt)) {
            return true;
        }
    }
    return false;
}

void MarginGapGetStyle(const Rect& badge, bool open, MarginGapStyle* st) {
    u8 r, g, b;
    UnpackColor(ThemeControlBackgroundColor(), r, g, b);
    st->radius = badge.dy / 2;
    // mostly opaque so the page does not show through the pill
    st->fill = MkRgba(r, g, b, 225);
    UnpackColor(ThemeWindowDarkerTextColor(), r, g, b);
    st->chevron = MkRgb(r, g, b);
    st->border = MkRgba(r, g, b, 90);
    st->thickness = (float)std::max(1, DpiScale(2));
    // chevron: down = there is more page to show, up = collapse it again
    int cx = badge.x + badge.dx / 2;
    int cy = badge.y + badge.dy / 2;
    int arm = DpiScale(5);
    int h = DpiScale(3);
    int tip = open ? -h : h;
    st->pts[0] = Point{cx - arm, cy - tip};
    st->pts[1] = Point{cx, cy + tip};
    st->pts[2] = Point{cx + arm, cy - tip};
}
