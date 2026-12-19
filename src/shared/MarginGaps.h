/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Ported from the SumatraPDF+ fork by tinypocket
// (github.com/tinypocket/sumatrapdf, branch sumatraplus-ui-updates).
// The chevron in the gap between two pages whose facing edges were trimmed:
// a click gives those edges back for those two pages only, another click trims
// them again. Shared by both apps; each draws the badge itself.

struct MainWindow;
struct DisplayModel;

// The trimmed edges that meet between one page and the next are one gap on
// screen: the footer of the page above and the header of the page below.
struct MarginGap {
    int above = 0; // page whose bottom edge is at this gap, 0 for none
    int below = 0; // page whose top edge is at this gap, 0 for none
    // only the badge takes clicks: a wider hit area would steal clicks from
    // page content near the trimmed edge
    Rect badge;
};

// the gaps in view that have something to say: a trim to give back, or one
// already given back that can be taken away again. Canvas client coordinates.
// Empty unless the window shows a fixed-page document with a vertical trim.
void CollectMarginGaps(MainWindow* win, Vec<MarginGap>& gaps);
bool MarginGapOpen(DisplayModel* dm, const MarginGap& g);
bool MarginGapTrimmed(DisplayModel* dm, const MarginGap& g);
// toggles the gap under (x, y); true if there was one (the click is consumed)
bool MarginGapsOnLeftDown(MainWindow* win, int x, int y);
// is (pt) on a gap's badge: for the hand cursor
bool MarginGapAtPoint(MainWindow* win, Point pt);

// how both apps draw a gap's badge: a pill (radius, fill, border) with a chevron
// of two segments pts[0]-pts[1]-pts[2], down = edge trimmed, up = given back
struct MarginGapStyle {
    int radius = 0;
    Color fill = 0;
    Color border = 0;
    Color chevron = 0;
    float thickness = 2.0f;
    Point pts[3];
};
void MarginGapGetStyle(const Rect& badge, bool open, MarginGapStyle* st);
