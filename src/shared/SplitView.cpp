/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "DisplayModel.h"
#include "Commands.h"
#include "SumatraPDF.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "SplitView.h"
#include "ComparePdf.h"
#if defined(SUMATRA_NG)
#include "gui/AppShell.h"
#endif

WindowTab* SplitPeer(MainWindow* win) {
    auto* dm = win->AsFixed();
    if (dm && dm->splitPeer && win->CurrentTab()) {
        for (auto* tab : win->Tabs()) {
            if (tab->lifetimeId == dm->splitPeer && tab->AsFixed() &&
                tab->AsFixed()->splitPeer == win->CurrentTab()->lifetimeId) {
                return tab;
            }
        }
    }
    return nullptr;
}

DisplayModel* SplitOther(MainWindow* win) {
    auto* dm = win ? win->AsFixed() : nullptr;
    if (!dm || win->IsFullScreenOrPresentation()) {
        return nullptr;
    }
    if (dm->splitCopy) {
        return dm->splitCopy;
    }
    auto* peer = SplitPeer(win);
    return peer ? peer->AsFixed() : nullptr;
}

static WindowTab* NextSplitTab(MainWindow* win, bool pdfOnly) {
    auto tabs = win->Tabs();
    int n = (int)len(tabs);
    int idx = 0;
    while (idx < n && tabs[idx] != win->CurrentTab()) {
        idx++;
    }
    for (int i = 1; i < n; i++) {
        auto* tab = tabs[(idx + i) % n];
        auto* dm = tab->AsFixed();
        bool pending = !tab->ctrl && !tab->IsNonDocumentTab() && len(tab->filePath) &&
                       tab->loadState != WindowTab::LoadState::Error;
        if (pdfOnly && (pending ? !str::EndsWithI(tab->filePath, StrL(".pdf")) : !IsPdfDoc(tab))) {
            continue;
        }
        if (pending || (dm && dm->CanSplit())) {
            return tab;
        }
    }
    return nullptr;
}

bool CanSplitCommand(MainWindow* win, int cmdId, bool pdfOnly) {
    if (!win || win->IsFullScreenOrPresentation() || !win->AsFixed() || !win->AsFixed()->CanSplit()) {
        return false;
    }
    if (cmdId == CmdSplitWithNextTab) {
        return NextSplitTab(win, pdfOnly) != nullptr;
    }
    return cmdId == CmdToggleSplitView || cmdId == CmdToggleStackedSplit || SplitOther(win);
}

bool SplitChecked(MainWindow* win, int cmdId) {
    return SplitOther(win) && win->AsFixed()->splitStacked == (cmdId == CmdToggleStackedSplit);
}

void RefreshSplit(MainWindow* win) {
#if defined(SUMATRA_NG)
    AppShellInvalidate(win);
#else
    ScheduleUiUpdate(win, kUiForceRelayout | kUiToolbarDirty);
    InvalidateRect(win->hwndCanvas, nullptr, FALSE);
#endif
}

static void PairTabs(WindowTab* source, WindowTab* next) {
    auto* dm = source->AsFixed();
    auto* other = next->AsFixed();
    bool stacked = dm->splitStacked;
    dm->CloseSplit();
    other->CloseSplit();
    dm->splitPeer = next->lifetimeId;
    other->splitPeer = source->lifetimeId;
    other->splitSecond = true;
    dm->splitStacked = other->splitStacked = stacked;
}

// Restored tabs may have only a path, or a loaded engine waiting to be
// attached. Let normal tab selection finish that work before pairing.
static void PairAfterLoad(WindowTab* next) {
    u64 sourceId = std::exchange(next->pendingSplitSource, 0);
    int compareCommand = std::exchange(next->pendingCompareCommand, 0);
    if (compareCommand && !IsPdfDoc(next)) {
        return;
    }
    auto* win = next->win;
    if (!sourceId || !IsCurrentTab(win, next) || !next->AsFixed() || !next->AsFixed()->CanSplit()) {
        return;
    }
    for (auto* tab : win->Tabs()) {
        if (tab->lifetimeId == sourceId && tab->AsFixed() && tab->AsFixed()->CanSplit()) {
            PairTabs(tab, next);
            SelectTabInWindow(tab);
            RefreshSplit(win);
            if (compareCommand) {
                CompareCommand(win, compareCommand);
            }
            return;
        }
    }
}

void FinishPendingSplit(WindowTab* tab) {
    if (tab->pendingSplitSource) {
        PostForTab(tab, PairAfterLoad, "PairAfterLoad");
    }
}

void SplitCommand(MainWindow* win, int cmdId, int compareCommand) {
    if (!CanSplitCommand(win, cmdId, compareCommand != 0)) {
        return;
    }
    auto* dm = win->AsFixed();
    auto* peer = SplitPeer(win);
    if (peer && (cmdId == CmdCloseSplitView || cmdId == CmdSplitWithNextTab || SplitChecked(win, cmdId))) {
        AtomicBoolSet(&peer->AsFixed()->backgroundTab, true);
    }
    if (cmdId == CmdSwitchSplitPane) {
        if (peer) {
            SelectTabInWindow(peer);
        } else {
            dm->SwitchSplit();
        }
    } else if (cmdId == CmdSplitWithNextTab) {
        auto* next = NextSplitTab(win, compareCommand != 0);
        if (!next->AsFixed()) {
            next->pendingCompareCommand = compareCommand;
            next->pendingSplitSource = win->CurrentTab()->lifetimeId;
            SelectTabInWindow(next);
            return;
        }
        PairTabs(win->CurrentTab(), next);
        if (compareCommand) {
            CompareCommand(win, compareCommand);
        }
    } else if (cmdId == CmdCloseSplitView || SplitChecked(win, cmdId)) {
        if (peer) {
            peer->AsFixed()->CloseSplit();
        }
        dm->CloseSplit();
    } else {
        bool stacked = cmdId == CmdToggleStackedSplit;
        if (!SplitOther(win)) {
            dm->CloseSplit();
            dm->OpenSplit(stacked);
        } else {
            dm->splitStacked = stacked;
            if (peer) {
                peer->AsFixed()->splitStacked = stacked;
            }
        }
    }
    RefreshSplit(win);
}

SplitRects LayoutSplit(MainWindow* win, Rect full, int gap) {
    auto* other = SplitOther(win);
    if (!other) {
        return {full, {}, {}};
    }
    auto* dm = win->AsFixed();
    bool stacked = dm->splitStacked;
    int space = std::max(0, (stacked ? full.dy : full.dx) - gap);
    int first = space * dm->splitRatio / 1000;
    Rect a = full, b = full, bar = full;
    if (stacked) {
        a.dy = first;
        b.y += first + gap;
        b.dy = space - first;
        bar.y += first;
        bar.dy = gap;
    } else {
        a.dx = first;
        b.x += first + gap;
        b.dx = space - first;
        bar.x += first;
        bar.dx = gap;
    }
    if (dm->splitSecond) {
        std::swap(a, b);
    }
    return {a, b, bar};
}

void PrepareSplitPane(MainWindow* win, DisplayModel* other, Rect bounds) {
    auto* dm = win->AsFixed();
    AtomicBoolSet(&other->backgroundTab, false);
    // A tab can move to another window or a monitor with a different scale.
    if (other->splitPreview) {
        other->cb = dm->cb;
    }
    other->renderScale = dm->renderScale;
    if (other->uiDpi != dm->uiDpi) {
        other->SetUiDpi(dm->uiDpi);
    }
    if (!bounds.IsEmpty() && other->totalViewPortSize != bounds.Size()) {
        other->SetViewPortSize(bounds.Size());
    }
}

void ResizeSplit(MainWindow* win, Point pt) {
    if (!SplitOther(win)) {
        return;
    }
    auto* dm = win->AsFixed();
    Rect r = win->splitFullRc;
    int pos = dm->splitStacked ? pt.y - r.y : pt.x - r.x;
    int span = dm->splitStacked ? r.dy : r.dx;
    int ratio = limitValue(1000 * pos / std::max(1, span), 100, 900);
    if (dm->splitRatio != ratio) {
        dm->splitRatio = ratio;
        if (auto* peer = SplitPeer(win)) {
            peer->AsFixed()->splitRatio = ratio;
        }
        RefreshSplit(win);
    }
}

bool FollowSplitLink(MainWindow* win, IPageDestination* dest) {
    auto* other = SplitOther(win);
    if (!other || !other->splitPreview || !dest) {
        return false;
    }
    // MuPDF resolves an internal URI on demand. A URL or a file link
    // must still go through the engine's normal launch handling.
    Kind kind = dest->GetKind();
    if (kind != kindDestinationScrollTo && !(kind == kindDestinationMupdf && !len(dest->GetValue()))) {
        return false;
    }
    Location loc = other->ResolveDest(dest);
    if (!loc.IsValid()) {
        return false;
    }
    int pageNo = other->PageNoFromLocation(loc);
    if (!other->ValidPageNo(pageNo)) {
        return false;
    }
    other->ScrollTo(pageNo, dest->GetRect(), dest->GetZoom());
    return true;
}

void ScrollSplit(MainWindow* win, int delta, bool zoom, bool horizontal) {
    auto* other = SplitOther(win);
    if (!other || !delta) {
        return;
    }
    if (zoom) {
        other->SetZoomVirtual(other->GetNextZoomStep(delta < 0 ? kZoomMax : kZoomMin), nullptr);
    } else if (horizontal) {
        other->ScrollXBy(delta);
    } else {
        other->ScrollContentBy(delta, true);
    }
    SyncComparison(other);
}
