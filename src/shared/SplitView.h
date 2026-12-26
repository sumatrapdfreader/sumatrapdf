/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct DisplayModel;
struct WindowTab;
struct IPageDestination;

constexpr int kSplitGap = 7;

struct SplitRects {
    Rect active;
    Rect other;
    Rect divider;
};

WindowTab* SplitPeer(MainWindow* win);
bool FollowSplitLink(MainWindow* win, IPageDestination* dest);
void PrepareSplitPane(MainWindow* win, DisplayModel* other, Rect bounds);
DisplayModel* SplitOther(MainWindow* win);
bool CanSplitCommand(MainWindow* win, int cmdId, bool pdfOnly = false);
bool SplitChecked(MainWindow* win, int cmdId);
void SplitCommand(MainWindow* win, int cmdId, int compareCommand = 0);
void FinishPendingSplit(WindowTab* tab);
void RefreshSplit(MainWindow* win);
SplitRects LayoutSplit(MainWindow* win, Rect full, int gap);
void ResizeSplit(MainWindow* win, Point pt);
void ScrollSplit(MainWindow* win, int delta, bool zoom, bool horizontal);
