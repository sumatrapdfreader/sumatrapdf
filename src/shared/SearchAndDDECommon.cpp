/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Timer.h"
#include "base/UITask.h"
#if OS_WIN
#include "base/Win.h"
#include "base/ScopedWin.h"
#else
#include "base/Launch.h"
#endif
#include "gui/UIModels.h"
#include "Settings.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "AppSettings.h"
#include "ChmModel.h"
#include "MarkdownModel.h"
#include "DisplayModel.h"
#include "PdfSync.h"
#include "ProgressUpdateUI.h"
#include "TextSelection.h"
#include "TextSearch.h"
#include "Notifications.h"
#include "SumatraPDF.h"
#include "MainWindow.h"
#include "Toolbar.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "Commands.h"
#include "AppTools.h"
#include "PdfTools.h"
#include "ExplorerQuickLook.h"
#include "Selection.h"
#include "SelectTextKeyboard.h"
#include "FindBar.h"
#include "FindWindow.h"
#include "Favorites.h"
#include "Translations.h"
#include "Version.h"
#include "SumatraConfig.h"
#include "SearchAndDDE.h"
#include "SearchAndDDECommon.h"

StrVec& FindHistory(MainWindow* win) {
    static StrVec shared;
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    return tab && gSettings->findHistoryPerTab ? tab->findHistory : shared;
}

static void RememberFindQuery(MainWindow* win, Str q);

TempStr FindHistoryResultTemp(int* exitCodeOut) {
    str::Builder out;
    const auto& history = FindHistory(len(gWindows) ? gWindows[0] : nullptr);
    for (int i = 0; i < len(history); i++) {
        if (i > 0) {
            out.AppendChar('\n');
        }
        out.Append(history[i]);
    }
    if (exitCodeOut) {
        *exitCodeOut = 0;
    }
    return ToStrTemp(out);
}

// the controller if the current document is rendered in a webview that
// supports our in-page find (chm / markdown with a WebView2 backend: native
// find bar + highlighting driven from JS injected into the webview)
DocController* BrowserFindCtrl(MainWindow* win) {
    DocController* ctrl = win->ctrl;
    if (ctrl && ctrl->CanFindInPage()) {
        return ctrl;
    }
    return nullptr;
}

// A find session's first real search records the view it starts from: as the
// session-only "/" favorite (#5862) and as a nav point, so Back returns there
// even after find-as-you-type moved through intermediate matches (#6230).
// The session ends when the find UI is closed or reopened from the document.
void MarkSearchStart(MainWindow* win) {
    if (win->searchStartMarked) {
        return;
    }
    win->searchStartMarked = true;
    SetSearchStartFavorite(win);
    if (DisplayModel* dm = win->AsFixed()) {
        dm->AddNavPoint();
    }
}

// index into win->findMatches of the in-page match pageCur (1-based) on
// pageNo, or -1. findMatches is in (page, in-page index) order
int BrowserFindGlobalMatchIdx(MainWindow* win, int pageNo, int pageCur) {
    if (pageCur <= 0) {
        return -1;
    }
    int n = len(win->findMatches);
    for (int i = 0; i < n; i++) {
        const FindMatch& fm = win->findMatches[i];
        if (fm.startPage == pageNo && fm.startGlyph == pageCur - 1) {
            return i;
        }
    }
    return -1;
}

// in-page find result posted by a chm / markdown webview: update the find bar status
void BrowserFindResultReceived(MainWindow* win, int gen, int current, int total) {
    if (gen != win->browserFindGen || !IsFindUIVisible(win)) {
        // result of a superseded search or the find UI was closed
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (!md) {
        return;
    }
    win->browserFindPageCurrent = current;
    BrowserFindUpdateStatus(win, md, current, total);
}

// Match SetText()'s normalization: strip one leading space (word-start) so a
// trailing/whole-word space still compares as the same term.
Str FindTermWithoutWordStartSpace(Str text) {
    if (text && len(text) > 0 && text.s[0] == ' ') {
        return Str(text.s + 1, text.len - 1);
    }
    return text;
}

// jump to the idxInPage-th match on pageNo: directly if that page is showing,
// otherwise navigate there and re-run the in-page find once it has loaded
void BrowserFindGotoMatch(MainWindow* win, DocController* md, int pageNo, int idxInPage) {
    if (pageNo == md->CurrentPageNo()) {
        md->FindGoto(idxInPage);
        return;
    }
    md->GoToPageWithFind(pageNo, win->browserFindTerm, win->findMatchCase, win->findMatchWholeWord, idxInPage,
                         win->browserFindGen);
}

// advance to the next/previous match, across page boundaries (wraps around)
static void BrowserFindNextPrev(MainWindow* win, DocController* md, bool forward) {
    // typing still pending: run the search first instead of advancing
    // through the previous term's matches
    if (FindFlushPendingSearch(win)) {
        return;
    }
    if (FindTermDiffersFromLast(win)) {
        BrowserFindStartSearch(win, md);
        return;
    }
    int n = len(win->findMatches);
    if (win->browserFindTotal < 0 || n == 0) {
        BrowserFindStartSearch(win, md);
        return;
    }
    int j = win->browserFindCurrent;
    if (j < 0) {
        j = forward ? 0 : n - 1;
    } else {
        j = forward ? (j + 1) % n : (j + n - 1) % n;
    }
    win->browserFindCurrent = j;
    const FindMatch& fm = win->findMatches[j];
    BrowserFindGotoMatch(win, md, fm.startPage, fm.startGlyph);
}

// don't show the Search UI for document types that don't
// support extracting text and/or navigating to a specific
// text selection; default to showing it, since most users
// will never use a format that does not support search
bool NeedsFindUI(MainWindow* win) {
    if (!win->IsDocLoaded()) {
        return true;
    }
    if (BrowserFindCtrl(win)) {
        return true;
    }
    if (!win->AsFixed()) {
        return false;
    }
    auto* tab = win->CurrentTab();
    return win->AsFixed()->GetEngine()->CanSelectPageText() ||
           (tab && tab->searchScannedPages && CanRecognizePages(tab));
}

// run the actual incremental search; assumes there is non-empty find text
void StartIncrementalFind(MainWindow* win) {
    DocController* md = BrowserFindCtrl(win);
    if (md) {
        BrowserFindStartSearch(win, md); // sets search-start mark
        return;
    }
    // find-as-you-type is an intentional search start even when Edit_GetModify
    // is false (e.g. Ctrl+F copied selection via HwndSetText after SetLastResult)
    MarkSearchStart(win);
    // the full-document count (n/m + results list) is kicked from FindEndTask,
    // after this find thread exits, so the two never touch the engine's text
    // extraction concurrently (mupdf isn't safe for that)
    FindTextOnThread(win, TextSearch::Direction::Forward, false);
}

// find-as-you-type: called when the find bar's edit text changes. Instead of
// searching on every keystroke, (re)arm a debounce timer; the search starts a
// short while after the user stops typing (issue #4626).
// Parse a find-UI page range: empty, "10", "10-25", "10-", "-25", or a
// comma-separated list such as "3,4-6,18-". Whitespace around tokens is
// allowed. Invalid input returns false (caller treats that as all pages).
bool ParseFindPageRange(Str s, int nPages, Vec<bool>& allowedOut) {
    VecReset(allowedOut);
    if (len(s) == 0 || nPages < 1) {
        return true;
    }
    const char* p = s.s;
    const char* end = s.s + s.len;
    auto skipWs = [&]() {
        while (p < end && str::IsWs(*p)) {
            p++;
        }
    };
    auto parseNum = [&](int& out) -> bool {
        if (p >= end || *p < '0' || *p > '9') {
            return false;
        }
        int n = 0;
        while (p < end && *p >= '0' && *p <= '9') {
            n = (n * 10) + (*p - '0');
            p++;
        }
        out = n;
        return true;
    };
    auto parseDash = [&]() -> bool {
        if (p >= end) {
            return false;
        }
        if (*p == '-') {
            p++;
            return true;
        }
        // UTF-8 en-dash U+2013 (e2 80 93)
        if ((u8)*p == 0xe2 && p + 2 < end && (u8)p[1] == 0x80 && (u8)p[2] == 0x93) {
            p += 3;
            return true;
        }
        return false;
    };

    VecResize(allowedOut, nPages);
    for (int i = 0; i < nPages; i++) {
        allowedOut[i] = false;
    }
    bool any = false;
    while (p < end) {
        skipWs();
        if (p >= end) {
            break;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        int first = 0;
        int last = 0;
        bool haveFirst = parseNum(first);
        skipWs();
        bool haveDash = parseDash();
        skipWs();
        bool haveLast = parseNum(last);
        skipWs();
        if (p < end && *p != ',') {
            VecReset(allowedOut);
            return false;
        }
        if (!haveFirst && !haveDash && !haveLast) {
            VecReset(allowedOut);
            return false;
        }
        if (haveFirst && !haveDash && !haveLast) {
            last = first;
        } else if (!haveFirst && haveDash && haveLast) {
            first = 1;
        } else if (haveFirst && haveDash && !haveLast) {
            last = nPages;
        } else if (!haveFirst && haveDash && !haveLast) {
            VecReset(allowedOut);
            return false;
        }
        if (first > last) {
            int tmp = first;
            first = last;
            last = tmp;
        }
        if (last < 1 || first > nPages) {
            if (p < end && *p == ',') {
                p++;
            }
            continue;
        }
        if (first < 1) {
            first = 1;
        }
        if (last > nPages) {
            last = nPages;
        }
        for (int page = first; page <= last; page++) {
            allowedOut[page - 1] = true;
        }
        any = true;
        if (p < end && *p == ',') {
            p++;
        }
    }
    if (!any) {
        VecReset(allowedOut);
    }
    return true;
}

void FindNext(MainWindow* win) {
    if (!win->IsDocLoaded() || !NeedsFindUI(win)) {
        return;
    }
    if (!HasFindText(win)) {
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (md) {
        BrowserFindNextPrev(win, md, true);
        return;
    }
    FindTextOnThread(win, TextSearch::Direction::Forward, true);
}

void FindPrev(MainWindow* win) {
    if (!win->IsDocLoaded() || !NeedsFindUI(win)) {
        return;
    }
    if (!HasFindText(win)) {
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (md) {
        BrowserFindNextPrev(win, md, false);
        return;
    }
    FindTextOnThread(win, TextSearch::Direction::Backward, true);
}

u64 MatchKey(int page, int offset) {
    return ((u64)(u32)page << 32) | (u32)offset;
}

// The scan starts at the page that was current when it began and wraps around,
// so it produces matches out of document order (e.g. 89, 104, 47). Both the
// results list and the "n / m" counter present matches in document order, so
// re-sort by (page, glyph) as matches are installed. MatchKey packs page into
// the high half, so sorting the u64 keys sorts by (page, glyph) too.
int CmpFindMatchByPos(const FindMatch* a, const FindMatch* b) {
    if (a->startPage != b->startPage) {
        return a->startPage - b->startPage;
    }
    return a->startGlyph - b->startGlyph;
}

static int CmpMatchKey(const u64* a, const u64* b) {
    if (*a == *b) {
        return 0;
    }
    return (*a < *b) ? -1 : 1;
}

// 1-based index of `key` within the positions cache, or 0 if not found.
// positions are in document order, but a linear lookup is cheap enough here
// (n <= kMaxFindCount)
static int MatchIndexInCache(MainWindow* win, u64 key) {
    Vec<u64>& pos = win->findCountPositions;
    int n = len(pos);
    for (int i = 0; i < n; i++) {
        if (pos[i] == key) {
            return i + 1;
        }
    }
    return 0;
}

// free the cached per-match snippets (win->findMatches)
void ClearFindMatches(MainWindow* win) {
    int n = len(win->findMatches);
    for (int i = 0; i < n; i++) {
        str::Free(win->findMatches[i].snippet);
        str::Free(win->findMatches[i].wildcardHit);
    }
    VecReset(win->findMatches);
    win->findCountHasSnippets = false;
    InvalidateFindMatchPaintCache();
    // for markdown, findMatches came from the webview's all-pages sweep; reset
    // the state tied to it (but not browserFindGen, which is monotonic so stale
    // async results keep getting dropped)
    win->browserFindPageCurrent = 0;
    win->browserFindCurrent = -1;
    win->browserFindTotal = -1;
}

// build a one-line "...context match context..." snippet (UTF-8) around a match
static TempStr BuildSnippet(EngineBase* engine, FindMatch& m, bool wildcards) {
    int textLen = 0;
    Str pageText = engine->GetTextForPage(m.startPage, &textLen);
    if (len(pageText) == 0) {
        return {};
    }
    int mStart = limitValue(m.startGlyph, 0, textLen);
    int mEnd = (m.endPage == m.startPage) ? m.endGlyph : textLen;
    mEnd = limitValue(mEnd, mStart, textLen);
    if (wildcards) {
        TempStr hit = str::DupTemp(Utf8SliceByCodepoints(pageText, mStart, mEnd - mStart));
        hit.len -= str::NormalizeWSInPlace(hit);
        m.wildcardHit = str::Dup(hit);
    }
    const int kCtx = 40;
    int from = std::max(0, mStart - kCtx);
    int to = std::min(textLen, mEnd + kCtx);
    TempStr sub = str::DupTemp(Utf8SliceByCodepoints(pageText, from, to - from));
    sub.len -= str::NormalizeWSInPlace(sub);
    return fmt("%s%s%s", Str(from > 0 ? "..." : ""), sub, Str(to < textLen ? "..." : ""));
}

void FreeMatchSnippets(Vec<FindMatch>* matches) {
    if (!matches) {
        return;
    }
    for (int i = 0; i < len(*matches); i++) {
        str::Free((*matches)[i].snippet);
        str::Free((*matches)[i].wildcardHit);
    }
}

// Page the running scan is on, so the in-progress status can show it. Only one
// scan runs at a time (older ones are canceled by epoch), so a single global is
// enough; reset when a scan starts.
int gFindCountCurPage = 0;

// status while a scan is in flight: matches so far and the page being scanned,
// e.g. "12 34". ShowMatchCount replaces it with "n / m" when the scan ends.
void SetFindCountProgressStatus(MainWindow* win, int nFound, int pageNo) {
    if (pageNo > 0) {
        gFindCountCurPage = pageNo;
    }
    pageNo = gFindCountCurPage;
    TempStr pageStr = {};
    if (pageNo > 0 && win->ctrl) {
        pageStr = win->ctrl->GetPageLabelTemp(pageNo);
    }
    if (nFound > 0) {
        FindBarSetStatus(win, fmt("%d %s", nFound, pageStr));
    } else {
        FindBarSetStatus(win, pageStr);
    }
}

// clones matches[from..to) incl. copies of the snippet strings
static Vec<FindMatch>* CloneMatchesRange(Vec<FindMatch>* matches, int from, int to) {
    auto* res = new Vec<FindMatch>();
    for (int i = from; i < to; i++) {
        FindMatch fm = (*matches)[i];
        fm.snippet = str::Dup(fm.snippet);
        fm.wildcardHit = str::Dup(fm.wildcardHit);
        VecAppend(*res, fm);
    }
    return res;
}

// Rebuild the match-count / snippet list for the current term without starting
// a new interactive Find Next (opening Find after -search must not skip a hit).
void EnsureFindSnippets(MainWindow* win) {
    if (!win || win->findThread) {
        return;
    }
    TempStr text = CurrentFindTermTemp(win);
    if (len(text) == 0) {
        return;
    }
    UpdateMatchCount(win, text);
}

static void OpenPendingFileMatch(WindowTab* tab) {
    auto* win = tab->win;
    if (!IsMainWindowValidAndNotClosing(win) || !IsCurrentTab(win, tab) || !win->IsDocLoaded()) {
        return;
    }
    auto hit = tab->pendingFileMatch;
    tab->pendingFileMatch = {};
    if (hit.page && win->ctrl->ValidPageNo(hit.page)) {
        GoToFindMatch(win, hit.page, hit.start, hit.page, hit.end);
    }
}

// A tab switch suspends Find. An explicit close (Esc) also clears the
// active match in TextSearch, which is what F3 uses to resume a search.
void ResetTabFind(MainWindow* win) {
    win->searchStartMarked = false;
    win->browserFindGen++;
    str::FreePtr(&win->browserFindTerm);
    str::FreePtr(&win->findPageRangeText);
    win->findMatchCase = false;
    win->findMatchWholeWord = false;
    win->findWildcards = false;
    SetTabFindInputs(win, {}, {});
    FindEditSetModified(win, false);
    // Both controls are hidden and reused across tabs. FindBarSetStatus
    // only forwards to the docked or floating window while it is visible.
    FindBarSetStatus(win, {}, 0);
    FindWindowSetStatus(win, {}, 0);
}

void SaveTabFind(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    bool pending = FindDebouncePending(win) || win->findThread;
    // Stop both workers before transferring their results. Queued updates
    // are rejected by the thread and epoch checks.
    AbortFinding(win, true);
    bool visible = IsFindUIVisible(win);
    TempStr pages = FindPagesEditTextTemp(win);
    if (tab && !tab->savedFind && win->ctrl && tab->ctrl == win->ctrl &&
        (visible || HasFindText(win) || win->findMatchCase || win->findMatchWholeWord || win->findWildcards ||
         len(pages) > 0)) {
        auto* state = new TabFindState();
        tab->savedFind = state;
        state->visible = visible;
        state->pending = pending;
        state->text = str::Dup(FindEditTextTemp(win));
        state->pages = str::Dup(pages);
        state->matchCase = win->findMatchCase;
        state->wholeWord = win->findMatchWholeWord;
        state->wildcards = win->findWildcards;
        state->startMarked = win->searchStartMarked;
        state->modified = FindEditIsModified(win);
        if (auto* dm = win->AsFixed(); visible && !pending && dm && dm->textSearch && len(dm->textSearch->result)) {
            state->activeMatch = MatchKey(dm->textSearch->startPage, dm->textSearch->startGlyph);
        }
        if (visible && !pending && HasFindCountFor(win, state->text) && str::Eq(state->pages, win->findPageRangeText)) {
            state->engine = win->findCountEngine;
            state->revision = tab->GetEngine()->TextCacheRevision();
            state->capped = win->findCountCapped;
            state->snippets = win->findCountHasSnippets;
            VecTransferAppend(state->positions, win->findCountPositions);
            VecTransferAppend(state->matches, win->findMatches);
        } else if (visible && BrowserFindCtrl(win) && str::Eq(state->text, win->browserFindTerm)) {
            state->browserPage = win->ctrl->CurrentPageNo();
            state->browserHit = win->browserFindPageCurrent;
        }
    }
    HideFindBar(win, true);
    ResetTabFind(win);
}

// A moved tab gets a new controller. Resume from the matching row in the
// destination document, without scrolling or overriding a newer selection.
static bool RestoreFindMatch(MainWindow* win, u64 key, const Vec<FindMatch>& matches) {
    auto* dm = win->AsFixed();
    if (!key || !dm || win->findThread || !dm->textSearch || len(dm->textSearch->result)) {
        return false;
    }
    for (const FindMatch& hit : matches) {
        if (MatchKey(hit.startPage, hit.startGlyph) != key) {
            continue;
        }
        TextSearch* ts = dm->textSearch;
        ts->SetMatchCase(win->findMatchCase);
        ts->SetMatchWholeWord(win->findMatchWholeWord);
        ts->SetWildcards(win->findWildcards);
        ts->SetText(win->findCountText);
        ts->StartAt(hit.startPage, hit.startGlyph);
        ts->SelectUpTo(hit.endPage, hit.endGlyph);
        ts->ResumeAfterSelection();
        return true;
    }
    return false;
}

static void RestoreTabFind(MainWindow* win, WindowTab* tab) {
    FindBarSyncHistory(win);
    FindWindowSyncHistory(win);
    if (!tab->savedFind) {
        return;
    }
    AutoDelete state(std::exchange(tab->savedFind, nullptr));
    win->findMatchCase = state->matchCase;
    win->findMatchWholeWord = state->wholeWord;
    win->findWildcards = state->wildcards;
    win->searchStartMarked = state->startMarked;
    if (state->visible && NeedsFindUI(win)) {
        ShowFindBar(win, false);
    }
    SetTabFindInputs(win, state->text, state->pages);
    FindEditSetModified(win, state->modified);
    if (!IsFindUIVisible(win)) {
        return;
    }
    FindBarSetStatus(win, {});
    if (len(state->text) == 0) {
        return;
    }
    if (state->pending) {
        // The text may have changed just before the user switched tabs.
        // Finish that search on this document, including its first hit.
        FindEditSetModified(win, true);
        StartIncrementalFind(win);
        return;
    }
    if (DisplayModel* dm = win->AsFixed()) {
        ApplyFindPageRange(win);
        // A reload or a change of find UI can invalidate the saved positions
        // or require snippets that weren't built in the compact bar.
        if (state->engine && state->engine == dm->GetEngine() &&
            state->revision == dm->GetEngine()->TextCacheRevision() && str::Eq(state->pages, win->findPageRangeText) &&
            (!IsFindWindowVisible(win) || state->snippets)) {
            win->findCountValid = true;
            win->findCountEngine = state->engine;
            win->findCountCapped = state->capped;
            win->findCountHasSnippets = state->snippets;
            win->findCountMatchCase = state->matchCase;
            win->findCountMatchWholeWord = state->wholeWord;
            win->findCountWildcards = state->wildcards;
            str::ReplaceWithCopy(&win->findCountText, state->text);
            str::ReplaceWithCopy(&win->findCountRangeText, state->pages);
            VecTransferAppend(win->findCountPositions, state->positions);
            VecTransferAppend(win->findMatches, state->matches);
            RestoreFindMatch(win, state->activeMatch, win->findMatches);
            ShowMatchCount(win);
            FindWindowRefreshResults(win, false);
            ScheduleRepaint(win, 0);
        } else {
            StartFindCount(win, state->text, state->matchCase, state->wholeWord, state->activeMatch);
        }
    } else if (DocController* md = BrowserFindCtrl(win)) {
        str::ReplaceWithCopy(&win->browserFindTerm, state->text);
        int gen = ++win->browserFindGen;
        md->FindStart(state->text, state->matchCase, state->wholeWord, gen);
        if (state->browserHit > 0 && state->browserPage == md->CurrentPageNo()) {
            md->FindGoto(state->browserHit - 1);
        }
        md->FindAllPages(state->text, state->matchCase, state->wholeWord, gen);
    }
}

// Consume a pending search once its target tab is current and loaded.
void StartPendingSearch(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded()) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    if (tab) {
        RestoreTabFind(win, tab);
    }
    if (tab && tab->pendingFileMatch.page) {
        // A lazy load still has to restore the saved scroll position after
        // installing the controller. Navigate once that restore has finished.
        if (tab->tabState) {
            PostForTab(tab, OpenPendingFileMatch, "OpenPendingFileMatch");
        } else {
            OpenPendingFileMatch(tab);
        }
        return;
    }
    if (!tab || len(tab->pendingFindText) == 0) {
        return;
    }
    TempStr text = str::DupTemp(tab->pendingFindText);
    str::FreePtr(&tab->pendingFindText);
    StartSearchFromCommandLine(win, text);
}

static bool FindMatchTouchesVisiblePages(const FindMatch& fm, int firstPage, int lastPage) {
    return fm.endPage >= firstPage && fm.startPage <= lastPage;
}

static void GetVisiblePageRange(DisplayModel* dm, int& firstOut, int& lastOut) {
    firstOut = dm->FirstVisiblePageNo();
    lastOut = firstOut;
    if (!dm->ValidPageNo(firstOut)) {
        firstOut = lastOut = 0;
        return;
    }
    int pageCount = dm->PageCount();
    for (int pageNo = pageCount; pageNo >= firstOut; pageNo--) {
        if (dm->PageVisible(pageNo)) {
            lastOut = pageNo;
            break;
        }
    }
}

static void AppendMatchPageRects(EngineBase* engine, const FindMatch& fm, Vec<FindMatchPaintPageRect>& out) {
    if (!engine) {
        return;
    }
    int pageCount = engine->PageCount();
    if (fm.startPage < 1 || fm.endPage < 1 || fm.startPage > pageCount || fm.endPage > pageCount) {
        return;
    }
    TextSelection ts(engine);
    ts.StartAt(fm.startPage, fm.startGlyph);
    ts.SelectUpTo(fm.endPage, fm.endGlyph);
    for (const TextSel& part : ts.result) {
        VecAppend(out, FindMatchPaintPageRect{part.pageNo, part.rect});
    }
}

void AppendPageRectsToScreen(DisplayModel* dm, const Rect& clipRc, const FindMatchPaintPageRect* pageRects, int nRects,
                             Vec<Rect>& out) {
    for (int i = 0; i < nRects; i++) {
        const FindMatchPaintPageRect& pr = pageRects[i];
        if (!dm->ValidPageNo(pr.pageNo) || !dm->PageVisible(pr.pageNo)) {
            continue;
        }
        Rect rc = dm->CvtToScreen(pr.pageNo, ToRectF(pr.rect));
        rc = rc.Intersect(clipRc);
        if (!rc.IsEmpty()) {
            VecAppend(out, rc);
        }
    }
}

void AppendTextSelScreenRects(DisplayModel* dm, const Rect& clipRc, Vec<TextSel>* sel, Vec<Rect>& out) {
    if (!sel || len(*sel) == 0) {
        return;
    }
    for (const TextSel& part : *sel) {
        int pageNo = part.pageNo;
        if (!dm->PageVisible(pageNo)) {
            continue;
        }
        Rect rc = dm->CvtToScreen(pageNo, ToRectF(part.rect));
        rc = rc.Intersect(clipRc);
        if (!rc.IsEmpty()) {
            VecAppend(out, rc);
        }
    }
}

// Show the result of a PDF forward-search synchronization (initiated by a DDE command)
// Build a page-space box to flash after an internal jump. FitR dests already
// have a rectangle. /XYZ is a point: a short strip at dest Y from dest X to
// the right of the page, like the LaTeX forward-search mark. Page-level
// /Fit with no coordinates returns empty (nothing useful to highlight).
static bool LinkDestHighlightRect(DisplayModel* dm, int pageNo, RectF dest, Rect* out) {
    EngineBase* engine = dm->GetEngine();
    if (!engine || !out) {
        return false;
    }
    RectF box = engine->PageMediabox(pageNo);
    if (box.IsEmpty()) {
        return false;
    }
    bool hasX = dest.x != kDestUseDefault;
    bool hasY = dest.y != kDestUseDefault;
    bool hasWH = dest.dx != kDestUseDefault && dest.dy != kDestUseDefault && dest.dx > 1.f && dest.dy > 1.f;
    if (hasWH) {
        Rect r = dest.Round();
        if (r.IsEmpty()) {
            return false;
        }
        *out = r;
        return true;
    }
    if (!hasX && !hasY) {
        return false;
    }
    float x = hasX ? dest.x : box.x;
    float y = hasY ? dest.y : box.y;
    float lineH = 20.f;
    float y0 = y - 2.f;
    if (y0 < box.y) {
        y0 = box.y;
    }
    float w = (box.x + box.dx) - x;
    if (w < 8.f) {
        x = box.x;
        w = box.dx;
    }
    Rect r = RectF{x, y0, w, lineH}.Round();
    if (r.IsEmpty()) {
        return false;
    }
    *out = r;
    return true;
}

TempStr LinkDestHighlightResultTemp(int* exitCodeOut) {
    auto finish = [&](int code, TempStr s) -> TempStr {
        if (exitCodeOut) {
            *exitCodeOut = code;
        }
        return s;
    };
    MainWindow* win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    if (!win) {
        return finish(2, str::DupTemp(StrL("NOTREADY no-window")));
    }
    int n = len(win->fwdSearchMark.rects);
    // the first mark, in page coordinates
    TempStr rc = TempStr{};
    if (n > 0) {
        Rect r = win->fwdSearchMark.rects[0];
        rc = fmt(" rect=%d,%d,%d,%d", r.x, r.y, r.dx, r.dy);
    }
    return finish(0, fmt("OK show=%d page=%d nrects=%d enabled=%d%s", win->fwdSearchMark.show ? 1 : 0,
                         win->fwdSearchMark.page, n, gSettings && gSettings->highlightLinkDestination ? 1 : 0, rc));
}

// Parse a DDE quoted string starting at off (content after the opening ").
// Stops at an unescaped "; treats "" as a literal quote. Sets *endOff past
// the closing quote. Returns false on missing closing quote.
static bool ParseDdeQuoted(Str cmd, int off, TempStr* out, int* endOff) {
    str::Builder b;
    int i = off;
    while (i < cmd.len) {
        char c = cmd.s[i];
        if (c == '"') {
            if (i + 1 < cmd.len && cmd.s[i + 1] == '"') {
                b.AppendChar('"');
                i += 2;
                continue;
            }
            *endOff = i + 1;
            *out = ToStrTemp(b);
            return true;
        }
        b.AppendChar(c);
        i++;
    }
    return false;
}

static Str HandleSearchCmd(HWND hwnd, Str cmd, bool* ack) {
    // Manual parse so search terms may contain " via "" escapes; str::Parse
    // stops at the first " and cannot express that.
    Str kPrefix = StrL("[Search(\"");
    if (!str::TrimPrefix(cmd, kPrefix)) {
        return {};
    }
    int endFile = 0;
    TempStr pdfFile;
    if (!ParseDdeQuoted(cmd, 0, &pdfFile, &endFile)) {
        return {};
    }
    // expect "," after the closing quote of the path
    if (endFile >= cmd.len || cmd.s[endFile] != ',' || endFile + 1 >= cmd.len || cmd.s[endFile + 1] != '"') {
        return {};
    }
    int endTerm = 0;
    TempStr term;
    if (!ParseDdeQuoted(cmd, endFile + 2, &term, &endTerm)) {
        return {};
    }
    // expect ")]" after the closing quote of the term
    while (endTerm < cmd.len && cmd.s[endTerm] == ' ') {
        endTerm++;
    }
    if (endTerm + 1 >= cmd.len || cmd.s[endTerm] != ')' || cmd.s[endTerm + 1] != ']') {
        return {};
    }
    Str next = Str(cmd.s + endTerm + 2, cmd.len - endTerm - 2);
    if (len(term) == 0) {
        return next;
    }
    // a heap copy: in ng, selecting or reloading the document renders, which
    // resets the temp arena
    term = str::Dup(term);
    AutoFree freeTerm(term.s);
    MainWindow* win = FindDdeTargetWindow(hwnd, pdfFile, true);
    if (!win) {
        return next;
    }
    if (!win->IsDocLoaded()) {
        ReloadDocument(win, false);
        if (!win->IsDocLoaded()) {
            return next;
        }
    }
    bool wasModified = true;
    bool showProgress = true;
    FindTextOnThread(win, TextSearch::Direction::Forward, term, wasModified, showProgress);
    win->Focus();
    *ack = true;
    return next;
}

static Str HandleGotoPageWordCmd(HWND hwnd, Str cmd, bool* ack) {
    TempStr pdfFile;
    TempStr term;
    int page = 0;
    Str next = str::Parse(cmd, R"([GotoPageWord("%s",%d,"%s")])", &pdfFile, &page, &term);
    if (str::IsNull(next)) {
        return {};
    }
    // a heap copy: in ng, selecting or reloading the document renders, which
    // resets the temp arena
    term = str::Dup(term);
    AutoFree freeTerm(term.s);
    MainWindow* win = FindDdeTargetWindow(hwnd, pdfFile, true);
    if (!win) {
        return next;
    }
    if (!win->IsDocLoaded()) {
        ReloadDocument(win, false);
        if (!win->IsDocLoaded()) {
            return next;
        }
    }
    *ack = true;
    DisplayModel* dm = win->AsFixed();
    if (!dm || !win->ctrl->ValidPageNo(page)) {
        return next;
    }
    // stop any running async search, then go to the page
    AbortFinding(win, true);
    win->ctrl->GoToPage(page, true);
    if (len(term) > 0) {
        dm->textSearch->SetDirection(TextSearch::Direction::Forward);
        Vec<TextSel>* sel = dm->textSearch->FindFirstOnPage(page, term);
        if (sel && len(*sel) > 0) {
            ShowSearchResult(win, sel, false);
        } else {
            // term not on this page: stay on the page, select nothing
            ClearSearchResult(win);
        }
    }
    win->Focus();
    return next;
}

static Str HandleGotoCmd(HWND hwnd, Str cmd, bool* ack) {
    TempStr pdfFile, destName;
    Str next = str::Parse(cmd, R"([GotoNamedDest("%s",%? "%s")])", &pdfFile, &destName);
    if (str::IsNull(next)) {
        return {};
    }
    // a heap copy: in ng, selecting or reloading the document renders, which
    // resets the temp arena
    destName = str::Dup(destName);
    AutoFree freeDestName(destName.s);

    MainWindow* win = FindDdeTargetWindow(hwnd, pdfFile, true);
    if (!win) {
        return next;
    }
    if (!win->IsDocLoaded()) {
        ReloadDocument(win, false);
        if (!win->IsDocLoaded()) {
            return next;
        }
    }

    win->linkHandler->GotoNamedDest(destName);
    win->Focus();
    *ack = true;
    return next;
}

static Str HandlePageCmd(HWND hwnd, Str cmd, bool* ack) {
    TempStr pdfFile;
    uint page = 0;
    Str next = str::Parse(cmd, "[GotoPage(\"%S\",%u)]", &pdfFile, &page);
    if (str::IsNull(next)) {
        return {};
    }

    MainWindow* win = FindDdeTargetWindow(hwnd, pdfFile, true);
    if (!win) {
        return next;
    }
    if (!win->IsDocLoaded()) {
        ReloadDocument(win, false);
        if (!win->IsDocLoaded()) {
            return next;
        }
    }

    if (!win->ctrl->ValidPageNo((int)page)) {
        return next;
    }

    win->ctrl->GoToPage((int)page, true);
    *ack = true;
    win->Focus();
    return next;
}

static Str HandleSetViewCmd(HWND hwnd, Str cmd, bool* ack) {
    TempStr filePath, viewMode;
    float zoom = kInvalidZoom;
    Point scroll(-1, -1);
    Str next = str::Parse(cmd, R"([SetView("%s",%? "%s",%f)])", &filePath, &viewMode, &zoom);
    if (str::IsNull(next)) {
        next =
            str::Parse(cmd, R"([SetView("%s",%? "%s",%f,%d,%d)])", &filePath, &viewMode, &zoom, &scroll.x, &scroll.y);
    }
    if (str::IsNull(next)) {
        return {};
    }

    // ReloadDocument can reset the temp arena; copy viewMode to stable storage
    Str viewModeOwned = str::Dup(viewMode);
    AutoFree freeViewMode(viewModeOwned.s);

    MainWindow* win = FindDdeTargetWindow(hwnd, filePath, true);
    if (!win) {
        return next;
    }
    if (!win->IsDocLoaded()) {
        ReloadDocument(win, false);
        if (!win->IsDocLoaded()) {
            return next;
        }
    }

#if defined(SUMATRA_NG)
    DisplayMode oldMode = win->ctrl->GetDisplayMode();
    float oldZoom = win->ctrl->GetZoomVirtual();
    u64 windowId = win->lifetimeId;
    WindowTab* tab = win->CurrentTab();
#endif
    DisplayMode mode = DisplayModeFromString(viewModeOwned, DisplayMode::Automatic);
    if (mode != DisplayMode::Automatic) {
        // facing means two pages, not the columns remembered for the file
        SwitchPageLayout(win, mode, 0, false);
    }

    // a zoom of 0 means "keep the current zoom". Re-applying a fit zoom (-1/-2/-3)
    // on every call re-fits the page and resets the scroll position, which made
    // scrolling via the scroll arguments jump to the next page (issue #5068). Use
    // zoom 0 to scroll without changing the zoom.
    if (zoom != kInvalidZoom && zoom != 0) {
        SmartZoom(win, zoom, nullptr, false);
    }

#if defined(SUMATRA_NG)
    RefreshEbookLayoutForDde(win, oldMode, oldZoom);
    if (!IsMainWindowValidAndNotClosing(win) || win->lifetimeId != windowId || win->CurrentTab() != tab) {
        return next;
    }
#endif
    if ((scroll.x != -1 || scroll.y != -1) && win->AsFixed()) {
        DisplayModel* dm = win->AsFixed();
        ScrollState ss = dm->GetScrollState();
        ss.x = scroll.x;
        ss.y = scroll.y;
        dm->SetScrollState(ss);
    }
    *ack = true;
    return next;
}

static Str HandleFullScreenCmd(HWND hwnd, Str cmd, bool* ack) {
    TempStr filePath;
    bool presentation = true;
    Str next = str::Parse(cmd, R"([Presentation("%s")])", &filePath);
    if (str::IsNull(next)) {
        presentation = false;
        next = str::Parse(cmd, R"([FullScreen("%s")])", &filePath);
    }
    if (str::IsNull(next)) {
        return {};
    }

    MainWindow* win = FindDdeTargetWindow(hwnd, filePath, true);
    if (!win || !win->IsDocLoaded()) {
        return next;
    }
    SwitchToFullScreen(win, presentation);
    *ack = true;
    return next;
}

static Str HandleNewWindowCmd(Str cmd, bool* ack) {
    Str kNewWindowCmd = StrL("[NewWindow]");
    if (!str::TrimPrefix(cmd, kNewWindowCmd)) {
        return {};
    }
    logf("HandleNewWindowCmd\n");
    CreateAndShowMainWindow(nullptr);
    *ack = true;
    return cmd;
}

// returns the full path of every open document, one per line (issue #5060)
static Str HandleGetOpenFilesCmd(Str cmd, bool* ack, str::Builder& res) {
    Str next = str::Parse(cmd, "[GetOpenFiles()]");
    if (str::IsNull(next)) {
        next = str::Parse(cmd, "[GetOpenFiles]");
    }
    if (str::IsNull(next)) {
        return {};
    }
    *ack = true;
    for (MainWindow* win : gWindows) {
        for (WindowTab* tab : win->Tabs()) {
            if (len(tab->filePath) > 0) {
                res.Append(fmt("%s\n", tab->filePath));
            }
        }
    }
    return next;
}

// start a new find in the browser-hosted (chm / markdown) webview for the find
// bar's text: highlight the current page and sweep all pages for the match
// list. Results arrive asynchronously via BrowserFindResultReceived() /
// BrowserFindAllResultReceived()
void BrowserFindStartSearch(MainWindow* win, DocController* md) {
    TempStr term = FindEditTextTemp(win);
    if (len(term) == 0) {
        return;
    }
    RememberFindQuery(win, term);
    MarkSearchStart(win);
    str::ReplaceWithCopy(&win->browserFindTerm, term);
    ClearFindMatches(win); // also resets browserFindPageCurrent / browserFindCurrent / browserFindTotal
    win->browserFindGen++;
    md->FindStart(term, win->findMatchCase, win->findMatchWholeWord, win->browserFindGen);
    md->FindAllPages(term, win->findMatchCase, win->findMatchWholeWord, win->browserFindGen);
}

// True when the find box holds a different term than the current results /
// last search, so Enter / Find Next should start a new search instead of
// stepping a stale list (issue #893).
bool FindTermDiffersFromLast(MainWindow* win) {
    if (!win) {
        return false;
    }
    TempStr term = FindEditTextTemp(win);
    Str searchText = FindTermWithoutWordStartSpace(term);
    if (len(searchText) == 0) {
        return false;
    }
    if (win->findCountText && len(win->findCountText) > 0) {
        return !str::Eq(searchText, FindTermWithoutWordStartSpace(win->findCountText));
    }
    // the find thread replaces (and frees) lastText while it runs
    if (DisplayModel* dm = win->findThread ? nullptr : win->AsFixed()) {
        if (dm->textSearch && dm->textSearch->lastText) {
            return !str::Eq(searchText, dm->textSearch->lastText);
        }
    }
    if (win->browserFindTerm) {
        return !str::Eq(searchText, FindTermWithoutWordStartSpace(win->browserFindTerm));
    }
    return true;
}

// Ctrl+F with a term left in the box: highlight its matches on the pages in
// view without moving to one; Enter is what restarts the search
void HighlightRestoredFindTerm(MainWindow* win) {
    if (!HasFindText(win)) {
        return;
    }
    // typing (or a copied selection) is about to start its own search
    if (FindDebouncePending(win) || len(win->findMatches) > 0) {
        return;
    }
    EnsureFindSnippets(win);
}

bool HasFindText(MainWindow* win) {
    return FindEditTextLen(win) > 0;
}

void FindSelection(MainWindow* win, TextSearch::Direction direction) {
    if (!win->IsDocLoaded() || !NeedsFindUI(win) || !win->AsFixed()) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!win->CurrentTab()->selectionOnPage || 0 == len(dm->textSelection->result)) {
        return;
    }

    TempStr selection = dm->textSelection->ExtractTextTemp(StrL(" "));
    selection.len -= str::NormalizeWSInPlace(selection);
    if (len(selection) == 0) {
        return;
    }

    FindEditSetText(win, selection);
    FindEditSetModified(win, false);
    AbortFinding(win, false); // cancel "find as you type"
    dm->textSearch->SetLastResult(dm->textSelection);

    // wasModified stays false so FindNext continues from the selection; this
    // selection begins a new find session.
    win->searchStartMarked = false;
    MarkSearchStart(win);
    FindTextOnThread(win, direction, true);
}

// Term currently being searched: the find edit if it has text, else the last
// completed count / TextSearch.
TempStr CurrentFindTermTemp(MainWindow* win) {
    if (!win) {
        return {};
    }
    TempStr s = FindEditTextTemp(win);
    if (len(s) > 0) {
        return s;
    }
    if (win->findCountText && len(win->findCountText) > 0) {
        return str::DupTemp(win->findCountText);
    }
    // the find thread replaces (and frees) lastText while it runs
    if (DisplayModel* dm = win->findThread ? nullptr : win->AsFixed()) {
        if (dm->textSearch && dm->textSearch->lastText) {
            return str::DupTemp(dm->textSearch->lastText);
        }
    }
    return {};
}

// navigate to a match chosen from the floating results list and select it, so
// Find Next/Prev and the n/m counter continue from there
// navigate to and select a match chosen from the floating results list
void GoToFindMatch(MainWindow* win, int startPage, int startGlyph, int endPage, int endGlyph) {
    if (!win->IsDocLoaded()) {
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (md) {
        // for markdown, startGlyph is the in-page match index (see
        // BrowserFindAllResultReceived)
        win->browserFindCurrent = BrowserFindGlobalMatchIdx(win, startPage, startGlyph + 1);
        BrowserFindGotoMatch(win, md, startPage, startGlyph);
        return;
    }
    if (!win->AsFixed()) {
        return;
    }
    // Join an in-flight interactive find first: it drives dm->textSearch, which
    // we're about to mutate. Deliberately not AbortFinding(): the counting scan
    // has its own TextSearch and reads page text through the engine's locked
    // text cache, so picking a match doesn't have to stop the rest of the
    // document from being searched - that only happens when the find window is
    // closed. Skip the join when idle so stepping through the floating results
    // list stays responsive.
    if (win->findThread || FindDebouncePending(win)) {
        CancelPendingFind(win);
        JoinFindThread(win, true);
    }
    DisplayModel* dm = win->AsFixed();
    TextSearch* ts = dm->textSearch;
    ts->Reset();
    ts->StartAt(startPage, startGlyph);
    ts->SelectUpTo(endPage, endGlyph);
    if (len(ts->result) == 0) {
        return;
    }
    // navigate to the match while ts->result is still populated. SetLastResult()
    // below calls SetText(), which clears ts->result whenever the matched text
    // differs from the last search text (e.g. a case-insensitive find where
    // "the" matched "The"), so ShowSearchResult() must run first
    ShowSearchResult(win, &ts->result, true);
    // hand the selection to TextSearch as its "last result" so Find Next/Prev
    // continue from here; SetLastResult owns the findPage/findIndex/pageText
    // bookkeeping (so we don't poke internals or leave pageText null). The match's
    // glyph range (start/end) survives this, so the bookkeeping stays correct.
    ts->SetLastResult(ts);
    // ...and put the result back if SetText() dropped it. PaintAllFindMatches
    // only treats a match as the current one (selection color) when ts->result
    // is populated, so without this the match we just navigated to paints as a
    // plain match - and with the find UI closed it isn't highlighted at all.
    // Only bites when the document text differs from what was typed, which is
    // why it looked intermittent (issue #5889)
    if (len(ts->result) == 0) {
        ts->StartAt(startPage, startGlyph);
        ts->SelectUpTo(endPage, endGlyph);
    }
    ShowMatchCount(win);
}

bool AbortFinding(MainWindow* win, bool hideMessage) {
    CancelPendingFind(win);
    AbortCount(win);
    return JoinFindThread(win, hideMessage);
}

// A command-line search can target a session-restored tab that is not loaded
// yet (a lazy tab). Keep the newest request on that tab and start it once
// the controller is attached.
void StartSearchFromCommandLine(MainWindow* win, Str text) {
    if (!win || len(text) == 0) {
        return;
    }
    if (!win->IsDocLoaded()) {
        WindowTab* tab = win->CurrentTab();
        if (tab && tab->type == WindowTab::Type::Document) {
            tab->pendingFileMatch = {};
            str::ReplaceWithCopy(&tab->pendingFindText, text);
        }
        return;
    }
    // Command-line search should leave the same find UI visible as Ctrl+F,
    // with the search term ready for another search or navigation (#6067).
    ShowFindBar(win);
    win->searchStartMarked = false;
    FindEditSetText(win, text);
    if (DocController* browser = BrowserFindCtrl(win)) {
        BrowserFindStartSearch(win, browser);
        return;
    }
    FindTextOnThread(win, TextSearch::Direction::Forward, text, true, true);
}

FindMatchPaintCache gFindMatchPaintCache;

static void FreeFindMatchPaintCacheEntries() {
    VecReset(gFindMatchPaintCache.entries);
    VecReset(gFindMatchPaintCache.positions);
}

void InvalidateFindMatchPaintCache() {
    FreeFindMatchPaintCacheEntries();
    gFindMatchPaintCache.win = nullptr;
    gFindMatchPaintCache.dm = nullptr;
    gFindMatchPaintCache.firstPage = 0;
    gFindMatchPaintCache.lastPage = 0;
    gFindMatchPaintCache.countEpoch = 0;
}

static void RebuildFindMatchPaintCache(MainWindow* win, DisplayModel* dm, int firstPage, int lastPage) {
    FreeFindMatchPaintCacheEntries();
    gFindMatchPaintCache.win = win;
    gFindMatchPaintCache.dm = dm;
    gFindMatchPaintCache.firstPage = firstPage;
    gFindMatchPaintCache.lastPage = lastPage;
    gFindMatchPaintCache.countEpoch = win->findCountEpoch;

    EngineBase* engine = dm->GetEngine();
    if (!engine) {
        return;
    }
    Vec<FindMatchPaintPageRect>& positions = gFindMatchPaintCache.positions;
    for (int i = 0; i < len(win->findMatches); i++) {
        const FindMatch& fm = win->findMatches[i];
        if (!FindMatchTouchesVisiblePages(fm, firstPage, lastPage)) {
            continue;
        }
        int firstPos = len(positions);
        AppendMatchPageRects(engine, fm, positions);
        int n = positions.len - firstPos;
        if (n == 0) {
            continue;
        }
        FindMatchPaintRects entry;
        entry.key = MatchKey(fm.startPage, fm.startGlyph);
        entry.firstPos = firstPos;
        entry.len = n;
        VecAppend(gFindMatchPaintCache.entries, entry);
    }
}

#if OS_WIN
LRESULT OnDDExecute(HWND hwnd, WPARAM wp, LPARAM lp) {
    HWND hwndClient = (HWND)wp;
    HGLOBAL hCommand = (HGLOBAL)lp;
    bool isUnicode = IsWindowUnicode(hwndClient);

    TempStr cmd = HGLOBALToStrTemp(hCommand, isUnicode);
    bool didHandle = HandleExecuteCmds(hwnd, cmd);
    DDEACK ack{};
    ack.fAck = didHandle ? 1 : 0;
    LPARAM lpres = PackDDElParam(WM_DDE_ACK, *(WORD*)&ack, (UINT_PTR)hCommand);
    PostMessageW(hwndClient, WM_DDE_ACK, (WPARAM)hwnd, lpres);
    return 0;
}

#endif // OS_WIN

// Blink a ring around the match: a highlight on a busy page (a PCB drawing)
// is easy to miss, a blinking one isn't (#6536)
// on, off per blink; FlashFindMatch is the number of blinks (0: none)
static int FindFlashSteps() {
    constexpr int kMaxBlinks = 10;
    return 2 * limitValue(gSettings->flashFindMatch, 0, kMaxBlinks);
}

static void StartFindFlash(MainWindow* win, Vec<TextSel>* result) {
    auto& ff = win->findFlash;
    ff.show = false;
    VecReset(ff.rects);
    if (FindFlashSteps() == 0) {
        return;
    }
    // a match spanning pages rings only its first part
    ff.page = (*result)[0].pageNo;
    for (int i = 0; i < len(*result); i++) {
        TextSel& ts = (*result)[i];
        if (ts.pageNo == ff.page) {
            VecAppend(ff.rects, ts.rect);
        }
    }
    ff.step = 0;
    ff.show = true;
    ArmFindFlashTimer(win, kFindFlashIntervalMs);
}

// advance the blink; false when it's over and the timer should stop
bool FindFlashStep(MainWindow* win) {
    auto& ff = win->findFlash;
    ff.step++;
    if (ff.step >= FindFlashSteps() || len(ff.rects) == 0) {
        ff.show = false;
        return false;
    }
    ff.show = (ff.step % 2) == 0;
    return true;
}

// goToPage: scroll to the match's page even when it's already shown (a new
// search). Moving between matches never adds a nav point: the search's start
// view is already in the history (MarkSearchStart), so Back returns there
void ShowSearchResult(MainWindow* win, Vec<TextSel>* result, bool goToPage) {
    ReportIf(0 == len(*result));
    if (0 == len(*result)) {
        return;
    }

    DisplayModel* dm = win->AsFixed();
    float zoom = dm->GetZoomVirtual();
    if (goToPage || !dm->PageShown((*result)[0].pageNo) || zoom == kZoomFitPage || zoom == kZoomFitContent) {
        win->ctrl->GoToPage((*result)[0].pageNo, false);
    }

    // Find never changes the text selection: all matches (including the active
    // one) are highlighted independently by PaintAllFindMatches, so the user's
    // selection highlight is separate and survives searching (issue #5737).
    dm->ShowResultRectToScreen(result);
    InvalidateFindMatchPaintCache();
    StartFindFlash(win, result);
    // a find's own match (not the DDE GotoPageWord one) carries its glyph range
    if (result == &dm->textSearch->result) {
        SelectTextWithKeyboardOnFindResult(win, dm->textSearch);
    }
    ScheduleRepaint(win, 0);
}

void ClearSearchResult(MainWindow* win) {
    // clear only the find-match highlights, never the user's text selection:
    // find and selection highlights are tracked independently (issue #5737)
    ClearFindMatches(win);          // also invalidates the find-match paint cache
    VecReset(win->findFlash.rects); // also stops the blink
    ScheduleRepaint(win, 0);
}

// update the n/m counter after a search settles on a match: instant from cache
// when the term/match-case/document are unchanged, otherwise rebuild it
// a finished count exists for text with the current options. Its match rows
// may be gone (HideFindBar drops them) or lack snippets (the compact bar
// doesn't build them); the n/m total itself is still good
bool HasFindCountFor(MainWindow* win, Str text) {
    DisplayModel* dm = win->AsFixed();
    void* engine = dm ? (void*)dm->GetEngine() : nullptr;
    return win->findCountValid && win->findCountText && str::Eq(win->findCountText, text) &&
           win->findCountMatchCase == win->findMatchCase && win->findCountMatchWholeWord == win->findMatchWholeWord &&
           win->findCountWildcards == win->findWildcards && win->findCountEngine == engine &&
           str::Eq(win->findCountRangeText, win->findPageRangeText);
}

void UpdateMatchCount(MainWindow* win, Str text) {
    bool wantSnippets = IsFindWindowVisible(win);
    bool wantMatchList = true;
    ApplyFindPageRange(win);
    bool cacheHit = HasFindCountFor(win, text) &&
                    (!wantMatchList || (wantSnippets ? win->findCountHasSnippets : len(win->findMatches) > 0));
    if (cacheHit) {
        // Matches are unchanged, but Find Next/Prev may have moved the active
        // document match while focus was outside the floating Find window.
        ShowMatchCount(win);
        FindWindowRefreshResults(win, false);
    } else {
        StartFindCount(win, text, win->findMatchCase, win->findMatchWholeWord);
    }
}

// payload: "<gen> <total> <records>", records separated by \x1e (record sep),
// each "<page>\x1f<idx>\x1f<snippet>" (\x1f: unit sep). Built by searchAll()
// in kFindInPageJs (BrowserDocView.cpp)
// all-pages find result posted by a chm / markdown webview: rebuild win->findMatches
void BrowserFindAllResultReceived(MainWindow* win, Str payload) {
    int gen = 0;
    int total = 0;
    Str rest = str::Parse(payload, "%d %d ", &gen, &total);
    if (str::IsNull(rest) || gen != win->browserFindGen || !IsFindUIVisible(win)) {
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (!md) {
        return;
    }
    int pageCur = win->browserFindPageCurrent; // survives the ClearFindMatches below
    ClearFindMatches(win);
    win->browserFindPageCurrent = pageCur;
    while (rest.len > 0) {
        int recLen = rest.len;
        for (int i = 0; i < rest.len; i++) {
            if (rest.s[i] == '\x1e') {
                recLen = i;
                break;
            }
        }
        Str rec = Str(rest.s, recLen);
        rest = (recLen < rest.len) ? Str(rest.s + recLen + 1, rest.len - recLen - 1) : Str();
        int page = 0;
        int idx = 0;
        Str snippet = str::Parse(rec, "%d\x1f%d\x1f", &page, &idx);
        if (str::IsNull(snippet)) {
            continue;
        }
        FindMatch fm;
        fm.startPage = page;
        fm.startGlyph = idx;
        fm.endPage = page;
        fm.endGlyph = idx;
        fm.snippet = str::Dup(snippet);
        VecAppend(win->findMatches, fm);
    }
    win->browserFindTotal = total;
    win->findCountHasSnippets = true;
    BrowserFindUpdateStatus(win, md, win->browserFindPageCurrent, total); // also refreshes the results list
    // Enable/disable Find Next/Prev once we know whether any matches exist.
    ToolbarUpdateStateForWindow(win, false);
}

// update the find bar with "n / m" from the (valid) cache and the current match
void ShowMatchCount(MainWindow* win) {
    if (!win->findCountValid) {
        return; // count not ready yet; leave whatever status is showing
    }
    int total = len(win->findCountPositions);
    int n = 0;
    DisplayModel* dm = win->AsFixed();
    if (dm && dm->textSearch) {
        u64 key = MatchKey(dm->textSearch->startPage, dm->textSearch->startGlyph);
        n = MatchIndexInCache(win, key);
    }
    TempStr s = fmt("%d / %d%s", n, total, Str(win->findCountCapped ? "+" : ""));
    FindBarSetStatus(win, s, total);
    logf("ShowMatchCount: %s (page %d)\n", s, dm && dm->textSearch ? dm->textSearch->startPage : 0);
}

static Str HandleSyncCmd(Str cmd, bool* ack) {
    TempStr pdfFile, srcFile;
    BOOL line = 0, col = 0, newWindow = 0, setFocus = 0;
    Str next = str::Parse(cmd, R"([ForwardSearch("%s",%? "%s",%u,%u)])", &pdfFile, &srcFile, &line, &col);
    if (str::IsNull(next)) {
        next = str::Parse(cmd, R"([ForwardSearch("%s",%? "%s",%u,%u,%u,%u)])", &pdfFile, &srcFile, &line, &col,
                          &newWindow, &setFocus);
    }
    // allow to omit the pdffile path, so that editors don't have to know about
    // multi-file projects (requires that the PDF has already been opened)
    if (str::IsNull(next)) {
        pdfFile = {};
        next = str::Parse(cmd, "[ForwardSearch(\"%s\",%u,%u)]", &srcFile, &line, &col);
        if (str::IsNull(next)) {
            next = str::Parse(cmd, "[ForwardSearch(\"%s\",%u,%u,%u,%u)]", &srcFile, &line, &col, &newWindow, &setFocus);
        }
    }

    if (str::IsNull(next)) {
        return {};
    }
    // heap copies: in ng, opening a window renders, which resets the temp arena
    pdfFile = str::Dup(pdfFile);
    srcFile = str::Dup(srcFile);
    AutoFree freePdfFile(pdfFile.s);
    AutoFree freeSrcFile(srcFile.s);

    MainWindow* win = nullptr;
    if (pdfFile) {
        // check if the PDF is already opened
        win = FindMainWindowByFile(pdfFile, !newWindow);
        // if not then open it
        if (newWindow || !win) {
            win = LoadDocument(!newWindow ? win : nullptr, pdfFile);
        } else if (!win->IsDocLoaded()) {
            ReloadDocument(win, false);
        }
    } else {
        // check if any opened PDF has sync information for the source file
        win = FindMainWindowBySyncFile(srcFile, true);
        if (win && newWindow) {
            win = LoadDocument(nullptr, win->CurrentTab()->filePath);
        }
    }

    if (!win || !win->CurrentTab() || win->CurrentTab()->GetEngineType() != kindEngineMupdf) {
        return next;
    }

    DisplayModel* dm = win->AsFixed();
    if (!dm->pdfSync) {
        return next;
    }

    int page = 0;
    Vec<Rect> rects;
    int ret = dm->pdfSync->SourceToDoc(srcFile, line, col, &page, rects);
    ShowForwardSearchResult(win, srcFile, line, col, ret, page, rects);
    if (setFocus) {
        win->Focus();
    }

    *ack = true;
    return next;
}

// last 10 find queries, newest first. Session-only (issue #893).
constexpr int kFindHistoryMax = 10;

static void RememberFindQuery(MainWindow* win, Str q) {
    auto& history = FindHistory(win);
    if (len(q) == 0) {
        return;
    }
    TempStr trimmed = str::DupTemp(q);
    str::TrimWSInPlace(trimmed, str::TrimOpt::Both);
    if (len(trimmed) == 0) {
        return;
    }
    int existing = history.Find(trimmed);
    if (existing == 0) {
        return; // already the most recent
    }
    if (existing > 0) {
        history.RemoveAt(existing);
    }
    history.InsertAt(0, trimmed);
    while (len(history) > kFindHistoryMax) {
        history.RemoveAt(len(history) - 1);
    }
    for (MainWindow* w : gWindows) {
        if (w == win || !gSettings->findHistoryPerTab) {
            FindBarSyncHistory(w);
            FindWindowSyncHistory(w);
        }
    }
}

void FindToggleMatchCase(MainWindow* win) {
    if (!win->IsDocLoaded() || !NeedsFindUI(win)) {
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (!md && !win->AsFixed()) {
        return;
    }
    win->findMatchCase = !win->findMatchCase;
    FindBarSetMatchCaseChecked(win, win->findMatchCase);
    FindEditSetModified(win, true);
    // re-run the search with the new match-case setting
    if (HasFindText(win)) {
        if (md) {
            BrowserFindStartSearch(win, md);
        } else {
            FindTextOnThread(win, TextSearch::Direction::Forward, true);
        }
    }
}

void FindToggleMatchWholeWord(MainWindow* win) {
    if (!win->IsDocLoaded() || !NeedsFindUI(win)) {
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (!md && !win->AsFixed()) {
        return;
    }
    win->findMatchWholeWord = !win->findMatchWholeWord;
    FindBarSetMatchWholeWordChecked(win, win->findMatchWholeWord);
    FindEditSetModified(win, true);
    // re-run the search with the new whole-word setting
    if (HasFindText(win)) {
        if (md) {
            BrowserFindStartSearch(win, md);
        } else {
            FindTextOnThread(win, TextSearch::Direction::Forward, true);
        }
    }
}

void FindToggleWildcards(MainWindow* win) {
    if (!win->AsFixed() || !NeedsFindUI(win)) {
        return;
    }
    win->findWildcards = !win->findWildcards;
    FindBarSetWildcardsChecked(win, win->findWildcards);
    FindEditSetModified(win, true);
    if (HasFindText(win)) {
        FindTextOnThread(win, TextSearch::Direction::Forward, true);
    }
}

static Kind kNotifFindProgress = "findProgress";

struct FindThreadData {
    MainWindow* win = nullptr;
    TextSearch::Direction direction = TextSearch::Direction::Forward;
    bool wasModified = false;
    bool showProgress = false;
    int firstPage = 0;
    Str text;
    // owned here, closed by the destructor; MainWindow keeps a copy to wait on
    ThreadHandle thread = nullptr;
    // FindThread across slices (no threads, see kUiSliceMs)
    bool started = false;
    bool loopedAround = false;
    DisplayModel* dm = nullptr; // the document the find started on

    FindThreadData(MainWindow* win, TextSearch::Direction direction, Str text, bool wasModified) {
        this->win = win;
        this->direction = direction;
        this->text = str::Dup(text);
        this->wasModified = wasModified;
    }
    ~FindThreadData() {
        str::Free(text);
        SafeCloseThreadHandle(&thread);
    }

    void ShowUI(bool showProgressIn) {
        // no "Searching n of m..." notification anymore: the find UI's own n/m
        // counter (and the floating window's results list) is the feedback. We
        // still remember showProgress to decide whether the incremental find may
        // bail early (see UpdateFindStatus).
        this->showProgress = showProgressIn;
        FindSetToolbarBusy(win, true);
    }

    void HideUI(bool success, bool loopedAround) const {
        FindSetToolbarBusy(win, false);

        if (!success && !loopedAround) {
            // i.e. canceled
            FindBarSetStatus(win, StrL(""));
        } else if (!success && loopedAround) {
            // keep it compact and consistent with the "n / m" counter
            FindBarSetStatus(win, StrL("0 / 0"), 0);
        }
        // else: a match was found; the "n / m" counter (set by UpdateMatchCount
        // after this) is the only feedback - no beep on wrap-around
    }

    bool WasCanceled() {
        bool winValid = IsMainWindowValidAndNotClosing(win);
        auto res = !winValid || AtomicBoolGet(&win->findCancelled);
        if (res) {
            logf("FindThreadData: WasCanceled() returns true, isMainWindowValid: %d, win->findCancelled: %d\n",
                 (int)winValid, (int)AtomicBoolGet(&win->findCancelled));
        }
        return res;
    }

    void UpdateProgress(int current, int total) {
        auto* data = new UpdateFindStatusData;
        data->win = this->win;
        data->current = current;
        data->total = total;
        data->showProgress = this->showProgress;
        data->firstPage = &this->firstPage;
        auto fn = MkFunc0<UpdateFindStatusData>(UpdateFindStatus, data);
        uitask::Post(fn, nullptr);
    }
};

struct FindEndTaskData {
    MainWindow* win = nullptr;
    FindThreadData* ftd = nullptr;
    Vec<TextSel>* textSel = nullptr;
    bool wasModifiedCanceled = false;
    bool loopedAround = false;
    FindEndTaskData() = default;
    ~FindEndTaskData() {
        delete ftd;
        ftd = nullptr;
    }
};

// cap on how many per-match snippets we build for the floating results list
// (matches beyond this still count toward "n / m", just aren't listed)
constexpr int kMaxFindResults = 5000;

// Drop find-match / match-count state that only applies to the previous document
// (tab switch, close-current, reload). Keeps find box text (#5308). If the find
// UI is still open, starts a new count so all-match highlights rebuild.
void RefreshFindAfterTextChange(MainWindow* win) {
    AbortFinding(win, false);
    if (auto* dm = win->AsFixed()) {
        dm->textSearch->Reset();
    }
    InvalidateFindForDocumentChange(win);
}

void SearchScannedPages(MainWindow* win) {
    auto* tab = win ? win->CurrentTab() : nullptr;
    if (!CanRecognizePages(tab)) {
        return;
    }
    tab->searchScannedPages = !tab->searchScannedPages;
    if (tab->GetEngine()->isImageCollection) {
        ToolbarUpdateStateForWindow(win, true);
    }
    if (NeedsFindUI(win)) {
        ShowFindBar(win);
    } else {
        HideFindBar(win);
    }
    RefreshFindAfterTextChange(win);
    Str message = tab->searchScannedPages ? Tr("Find will recognize text on scanned pages.")
                                          : Tr("Find will search selectable text.");
    ShowTemporaryNotification(win, message, kNotif5SecsTimeOut);
}

void InvalidateFindForDocumentChange(MainWindow* win) {
    if (!win) {
        return;
    }
    // Page/glyph coords and the match-count cache are for the previous engine.
    // Keep the find box text so the user can re-search after close/reload (#5308).
    ClearFindMatches(win);
    win->findCountValid = false;
    win->findCountCapped = false;
    win->findCountEngine = nullptr;
    VecReset(win->findCountPositions);
    str::FreePtr(&win->findCountText);
    // a count queued for the previous document
    str::FreePtr(&win->findCountPendingText);
    FindWindowDocChanged(win);

    if (!IsFindUIVisible(win)) {
        return;
    }
    TempStr s = FindEditTextTemp(win);
    if (len(s) == 0) {
        FindBarSetStatus(win, StrL(""));
        return;
    }
    if (win->AsFixed()) {
        StartFindCount(win, s, win->findMatchCase, win->findMatchWholeWord);
        return;
    }
    DocController* md = BrowserFindCtrl(win);
    if (md) {
        BrowserFindStartSearch(win, md);
    }
}

struct CountThreadData {
    MainWindow* win = nullptr;
    u64 activeMatch = 0;
    EngineBase* engine = nullptr; // AddRef'd by the caller, released by the thread
    Str text;
    bool matchCase = false;
    bool matchWholeWord = false;
    bool wildcards = false;
    bool wantMatchList = false; // build findMatches (for all-match painting or the results list)
    bool wantSnippets = false;  // build per-match snippet strings for the results list
    int startPage = 1;          // scan from here (the current page), wrapping around
    Str rangeSpec;              // Pages box text (issue #5694)
    int epoch = 0;
    // owned here, closed by the destructor; MainWindow keeps a copy to wait on
    ThreadHandle thread = nullptr;
    // worker-thread only: drive the "<found>... <page>" progress status
    int nFoundSoFar = 0;
    TimeStamp lastProgressAt{};
    bool hasProgressAt = false;
    // the scan, kept here so it can run in slices (no threads, see kUiSliceMs)
    enum class Next {
        Start,
        Resume,   // the search paused between pages
        FindNext, // the slice ran out after a match
    };
    Next next = Next::Start;
    TextSearch* ts = nullptr;
    SearchOcr* pageOcr = nullptr;
    Str ocrError;
    bool addedOcrText = false;
    bool changedExistingText = false;
    Vec<u64>* positions = nullptr;
    Vec<FindMatch>* matches = nullptr;
    int nSent = 0;        // positions already reported via a partial batch
    int nSentMatches = 0; // matches already streamed to the results list
    TimeStamp lastSendAt{};
    bool capped = false; // scan stopped at kMaxFindCount matches
    int wrapStart = 0;
    bool wrapped = false;

    CountThreadData(MainWindow* winIn, EngineBase* engineIn, Str textIn, bool matchCaseIn, bool matchWholeWordIn,
                    bool wantMatchListIn, bool wantSnippetsIn, int startPageIn, Str rangeSpecIn, int epochIn) {
        this->win = winIn;
        this->engine = engineIn;
        this->text = str::Dup(textIn);
        this->matchCase = matchCaseIn;
        this->matchWholeWord = matchWholeWordIn;
        this->wildcards = winIn->findWildcards;
        this->wantMatchList = wantMatchListIn;
        this->wantSnippets = wantSnippetsIn;
        this->startPage = startPageIn;
        this->rangeSpec = str::Dup(rangeSpecIn);
        this->epoch = epochIn;
    }
    ~CountThreadData() {
        str::Free(text);
        str::Free(rangeSpec);
        str::Free(ocrError);
        DeleteSearchOcr(pageOcr);
        SafeCloseThreadHandle(&thread);
        delete ts;
        delete positions;
        FreeMatchSnippets(matches);
        delete matches;
    }
};

struct CountEndTaskData {
    MainWindow* win = nullptr;
    CountThreadData* ctd = nullptr;
    Vec<u64>* positions = nullptr;
    bool capped = false;               // scan stopped at kMaxFindCount matches
    Vec<FindMatch>* matches = nullptr; // nullptr unless snippets were requested
    ~CountEndTaskData() {
        delete ctd;
        delete positions;
        FreeMatchSnippets(matches); // frees any snippets not transferred to win
        delete matches;
    }
};

static void CountEndTask(CountEndTaskData* d) {
    AutoDelete delData(d);
    MainWindow* win = d->win;
    CountThreadData* ctd = d->ctd;
    if (!IsMainWindowValid(win)) {
        return;
    }
    if (win->findCountThread != ctd->thread) {
        return; // superseded (or already joined by AbortCount)
    }
    // the handle goes away with ctd: a closing window's AbortCount would wait on it
    win->findCountThread = nullptr;
    if (win->isBeingClosed) {
        return;
    }
    if (win->findCountEpoch == ctd->epoch) {
        if (auto* dm = win->AsFixed(); dm && ctd->addedOcrText) {
            dm->textSearch->Reset();
            if (ctd->changedExistingText && len(dm->textSelection->result)) {
                DeleteOldSelectionInfo(win, true);
            }
            if (dm->GetEngine()->isImageCollection) {
                ToolbarUpdateStateForWindow(win, true);
            }
        }
        // not canceled: install the freshly built cache (steal text from ctd)
        str::FreePtr(&win->findCountText);
        win->findCountText = ctd->text;
        ctd->text = {};
        win->findCountMatchCase = ctd->matchCase;
        win->findCountMatchWholeWord = ctd->matchWholeWord;
        win->findCountWildcards = ctd->wildcards;
        str::ReplaceWithCopy(&win->findCountRangeText, ctd->rangeSpec);
        win->findCountEngine = ctd->engine;
        win->findCountPositions = *d->positions;
        VecSort(win->findCountPositions, CmpMatchKey);
        win->findCountCapped = d->capped;
        win->findCountValid = true;
        if (d->matches) {
            // install the snippet list (steal ownership of the snippet strings)
            if (!RestoreFindMatch(win, ctd->activeMatch, *d->matches)) {
                FindWindowSaveSelectedMatch(win);
            }
            ClearFindMatches(win);
            win->findMatches = *d->matches;
            for (int i = 0; i < len(*d->matches); i++) {
                (*d->matches)[i] = {}; // transferred to win->findMatches
            }
            VecSort(win->findMatches, CmpFindMatchByPos);
            win->findCountHasSnippets = ctd->wantSnippets;
        }
        InvalidateFindMatchPaintCache();
        FindResultsInstalled(win, d->matches && ctd->wantSnippets);
        ShowMatchCount(win);
        FindCountShown(win);
        if (len(ctd->ocrError)) {
            ShowWarningNotification(win, ctd->ocrError, kNotif5SecsTimeOut);
        }
    }
    // a newer term arrived while we were scanning: run it now (no worker running)
    if (win->findCountPendingText) {
        Str pending = win->findCountPendingText;
        win->findCountPendingText = {};
        StartFindCount(win, pending, win->findCountPendingMatchCase, win->findCountPendingMatchWholeWord);
        str::Free(pending);
    }
}

struct CountProgressTaskData {
    MainWindow* win = nullptr;
    int epoch = 0;
    int nFound = 0;
    int pageNo = 0;
};

static void CountProgressTask(CountProgressTaskData* d) {
    AutoDelete delData(d);
    MainWindow* win = d->win;
    if (!IsMainWindowValidAndNotClosing(win) || win->findCountEpoch != d->epoch) {
        return;
    }
    SetFindCountProgressStatus(win, d->nFound, d->pageNo);
    FindStatusChanged(win);
}

// don't post a status update more often than this while scanning
constexpr double kFindProgressMs = 100;

static void CountProgress(CountThreadData* d, ProgressUpdateData* data) {
    if (data->wasCancelled) {
        *data->wasCancelled = (d->win->findCountEpoch != d->epoch);
    }
    // TextSearch reports once per page, which is often enough to show where the
    // scan is even when a long stretch of pages has no match at all
    if (data->current <= 0) {
        return;
    }
    if (d->hasProgressAt && TimeSinceInMs(d->lastProgressAt) < kFindProgressMs) {
        return;
    }
    d->lastProgressAt = TimeGet();
    d->hasProgressAt = true;
    auto* pd = new CountProgressTaskData;
    pd->win = d->win;
    pd->epoch = d->epoch;
    pd->nFound = d->nFoundSoFar;
    pd->pageNo = data->current;
    uitask::Post(MkFunc0<CountProgressTaskData>(CountProgressTask, pd), "TaskFindCountProgress");
}

constexpr int kFindResultsBatch = 100;

constexpr double kFindResultsBatchMs = 500;

struct CountPartialTaskData {
    MainWindow* win = nullptr;
    int epoch = 0;
    bool firstBatch = false;
    bool addedOcrText = false;
    int nFoundSoFar = 0;               // running match count (keeps growing past kMaxFindResults)
    Vec<FindMatch>* matches = nullptr; // owns the snippets until transferred
    ~CountPartialTaskData() {
        FreeMatchSnippets(matches);
        delete matches;
    }
};

static void CountPartialTask(CountPartialTaskData* d) {
    AutoDelete delData(d);
    MainWindow* win = d->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (win->findCountEpoch != d->epoch) {
        return; // canceled or superseded; drop stale partial results
    }
    if (d->addedOcrText && win->AsFixed()) {
        win->AsFixed()->textSearch->Reset();
    }
    // running count while the scan is in flight; ShowMatchCount switches this
    // to "n / m" when the scan finishes. Pass 0 for the page: keep whatever the
    // progress callback last reported instead of clearing it.
    SetFindCountProgressStatus(win, d->nFoundSoFar, 0);
    if (len(*d->matches) > 0) {
        // the sort below can move rows above the selection (once the scan wraps
        // around, every new batch belongs at the front), so keep the selection
        // pinned to its match rather than to its row number
        FindWindowSaveSelectedMatch(win);
        if (d->firstBatch) {
            ClearFindMatches(win);
        }
        for (int i = 0; i < len(*d->matches); i++) {
            VecAppend(win->findMatches, (*d->matches)[i]);
            (*d->matches)[i] = {}; // transferred to win->findMatches
        }
        VecSort(win->findMatches, CmpFindMatchByPos);
        win->findCountHasSnippets = true;
        InvalidateFindMatchPaintCache();
        FindWindowRefreshResults(win, false /* allowNavigation */);
        ScheduleRepaint(win, 0);
    }
    FindStatusChanged(win);
}

// One run of the scan. True when it's done: no more matches, canceled, or at
// kMaxFindCount. False when the slice ran out of time (see kUiSliceMs); the
// next call carries on.
static void CountOcrPage(CountThreadData* d, int pageNo) {
    if (AtomicIntGet(&d->win->findCountEpoch) == d->epoch) {
        d->addedOcrText |= SearchOcrPage(d->pageOcr, pageNo, d->changedExistingText);
    }
}

static bool CountScan(CountThreadData* d) {
    using Next = CountThreadData::Next;
    MainWindow* win = d->win;
    EngineBase* engine = d->engine;
    Vec<TextSel>* m = nullptr;
    if (d->next == Next::Start) {
        d->positions = new Vec<u64>();
        d->matches = d->wantMatchList ? new Vec<FindMatch>() : nullptr;
        d->ts = new TextSearch(engine);
        d->ts->SetMatchCase(d->matchCase);
        d->ts->SetMatchWholeWord(d->matchWholeWord);
        d->ts->SetWildcards(d->wildcards);
        Vec<bool> allowed;
        if (!ParseFindPageRange(d->rangeSpec, engine->PageCount(), allowed)) {
            VecReset(allowed);
        }
        d->ts->SetAllowedPages(allowed);
        d->ts->SetDirection(TextSearch::Direction::Forward);
        d->ts->progressCb = MkFunc1<CountThreadData, ProgressUpdateData*>(CountProgress, d);
        if (d->pageOcr) {
            d->ts->preparePage = MkFunc1(CountOcrPage, d);
        }
    }
    TextSearch& ts = *d->ts;
    Vec<u64>* positions = d->positions;
    Vec<FindMatch>* matches = d->matches;
    ts.StartSlice(kHasThreads ? 0 : kUiSliceMs);
    if (d->next == Next::Start) {
        // scan from the current page so results near the reading position come
        // first; wrap around to cover the rest of the (restricted) range
        d->wrapStart = ts.RestrictFirst();
        m = ts.FindFirst(d->startPage, d->text);
    } else if (d->next == Next::Resume) {
        m = ts.Resume();
    } else {
        m = ts.FindNext();
    }
    for (;;) {
        if (ts.paused) {
            d->next = Next::Resume;
            return false;
        }
        if (!m && !d->wrapped && d->startPage > d->wrapStart) {
            // Nothing (more) at or after startPage. Without this the scan
            // reports zero matches when only earlier pages have them -- no
            // "n / m", no highlights, empty results list until the view moves
            // to a page that has one (issue #5874)
            d->wrapped = true;
            m = ts.FindFirst(d->wrapStart, d->text);
            continue;
        }
        if (d->wrapped && m && ts.startPage >= d->startPage) {
            m = nullptr; // came full circle
        }
        // check the epoch before each match so a cancel (AbortCount, which
        // joins us on the UI thread) bails before the expensive snippet build
        // / next scan
        if (!m || win->findCountEpoch != d->epoch) {
            return true;
        }
        if (len(*positions) >= kMaxFindCount) {
            d->capped = true;
            return true;
        }
        VecAppend(*positions, MatchKey(ts.startPage, ts.startGlyph));
        d->nFoundSoFar = len(*positions); // read by CountProgress
        if (matches && len(*matches) < kMaxFindResults) {
            FindMatch fm;
            fm.startPage = ts.startPage;
            fm.startGlyph = ts.startGlyph;
            fm.endPage = ts.endPage;
            fm.endGlyph = ts.endGlyph;
            if (d->wantSnippets) {
                str::ReplaceWithCopy(&fm.snippet, BuildSnippet(engine, fm, d->wildcards));
            }
            VecAppend(*matches, fm);
        }
        // stream partial results so a slow scan (common word, big doc)
        // shows results and a running count early; the final full list is
        // installed by CountEndTask. CountPartialTask re-checks the epoch
        // on the UI thread, so a stale batch can't clobber a newer search.
        // batching is driven by the (uncapped) position count so the
        // running count keeps updating after kMaxFindResults is reached.
        if (d->wantSnippets) {
            int n = len(*positions);
            bool send;
            if (d->nSent == 0) {
                send = n >= (d->pageOcr ? 1 : kFindResultsFirstBatch);
            } else {
                int batch = d->pageOcr ? 1 : kFindResultsBatch;
                send = (n - d->nSent >= batch) && (TimeSinceInMs(d->lastSendAt) >= kFindResultsBatchMs);
            }
            if (send) {
                auto* pd = new CountPartialTaskData;
                pd->win = win;
                pd->epoch = d->epoch;
                pd->firstBatch = (d->nSentMatches == 0);
                pd->addedOcrText = d->addedOcrText;
                pd->nFoundSoFar = n;
                int nMatches = matches ? len(*matches) : 0;
                pd->matches = CloneMatchesRange(matches, d->nSentMatches, nMatches);
                d->nSent = n;
                d->nSentMatches = nMatches;
                d->lastSendAt = TimeGet();
                uitask::Post(MkFunc0<CountPartialTaskData>(CountPartialTask, pd), "TaskFindCountPartial");
            }
        }
        // matches on a page already searched don't pause the search itself
        if (ts.SliceUsedUp()) {
            d->next = Next::FindNext;
            return false;
        }
        m = ts.FindNext();
    }
}

static void CountScanRelease(CountThreadData* d) {
    d->ocrError = str::Dup(SearchOcrError(d->pageOcr));
    DeleteSearchOcr(d->pageOcr);
    d->pageOcr = nullptr;
    delete d->ts;
    d->ts = nullptr;
    // d->engine stays: CountEndTask remembers which engine was counted
    EngineBase* engine = d->engine;
    SafeEngineRelease(&engine);
}

// Without threads (see kUiSliceMs) this runs in slices, each posting the next
void CountThread(CountThreadData* d) {
    MainWindow* win = d->win;
    if (!kHasThreads && !IsMainWindowValid(win)) {
        // the window closed since the last slice
        CountScanRelease(d);
        delete d;
        return;
    }
    // canceled since the last slice: AbortCount() can't wait for slices
    bool canceled = !kHasThreads && win->findCountEpoch != d->epoch;
    if (!canceled && !CountScan(d)) {
        uitask::Post(MkFunc0<CountThreadData>(CountThread, d), "FindCountThread");
        return;
    }
    CountScanRelease(d);

    // wait for StartFindCount to record the thread handle (mirrors FindThread)
    while (!win->findCountThread) {
        SleepInMs(1);
    }

    auto* data = new CountEndTaskData;
    data->win = win;
    data->ctd = d;
    data->positions = d->positions ? d->positions : new Vec<u64>();
    data->capped = d->capped;
    data->matches = d->matches;
    d->positions = nullptr;
    d->matches = nullptr;
    auto fn = MkFunc0<CountEndTaskData>(CountEndTask, data);
    uitask::Post(fn, "TaskFindCount");
    if (kHasThreads) {
        // a slice runs on the UI thread, whose temp memory isn't ours to free
        DestroyTempArena();
    }
}

// cancel any running/pending count and wait for the worker to exit. The find
// thread and the count thread must never use the engine's text extraction at
// the same time (mupdf isn't safe for concurrent page access), so a find must
// not start while a count is running. The wait is bounded: the worker checks
// the epoch after every match, so it exits within one page's work.
void AbortCount(MainWindow* win) {
    AtomicIntInc(&win->findCountEpoch);
    str::FreePtr(&win->findCountPendingText);
    if (win->findCountThread) {
        WaitThread(win->findCountThread, -1);
        win->findCountThread = nullptr;
    }
}

// (re)build the match-position cache on a background thread. Coalesces: if a
// scan is already running, remember only the latest request and let the running
// worker start it when it finishes, so rapid typing never piles up scans and
// the UI thread never blocks waiting on a scan.
void StartFindCount(MainWindow* win, Str text, bool matchCase, bool matchWholeWord, u64 activeMatch) {
    DisplayModel* dm = win->AsFixed();
    if (!dm) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    if (!engine) {
        return;
    }
    // CountThread runs on a worker thread and can't touch DisplayModel; do the
    // layout and the resync (and pageAllowed's sizing below, via
    // ApplyFindPageRange -> dm->PageCount()) it needs here, before it starts
    EnsureFullLayout(dm);
    win->findCountValid = false;
    // seed the progress status with the page the scan starts from, so it shows a
    // page right away instead of going blank until the first progress tick;
    // replaced with "n / m" when the scan finishes
    gFindCountCurPage = 0;
    SetFindCountProgressStatus(win, 0, win->ctrl ? win->ctrl->CurrentPageNo() : 0);

    if (win->findCountThread) {
        // a scan is in flight: cancel it and queue this request; the running
        // worker's CountEndTask will start it once it exits
        AtomicIntInc(&win->findCountEpoch);
        str::FreePtr(&win->findCountPendingText);
        win->findCountPendingText = str::Dup(text);
        win->findCountPendingMatchCase = matchCase;
        win->findCountPendingMatchWholeWord = matchWholeWord;
        return;
    }

    engine->AddRef(); // released in CountThread
    ApplyFindPageRange(win);
    // always build the match list so PaintAllFindMatches can highlight every hit;
    // snippets only when the floating results list is showing
    bool wantSnippets = IsFindWindowVisible(win);
    bool wantMatchList = true;
    int epoch = AtomicIntInc(&win->findCountEpoch);
    int startPage = win->ctrl ? win->ctrl->CurrentPageNo() : 1;
    auto* d = new CountThreadData(win, engine, text, matchCase, matchWholeWord, wantMatchList, wantSnippets, startPage,
                                  win->findPageRangeText, epoch);
    d->activeMatch = activeMatch;
    if (auto* tab = win->CurrentTab(); tab && tab->searchScannedPages && CanRecognizePages(tab)) {
        d->pageOcr = NewSearchOcr(engine, dm->GetRotation());
    }
    win->findCountThread = nullptr;
    auto fn = MkFunc0<CountThreadData>(CountThread, d);
#if OS_WASM
    // no threads: CountThread runs in slices, from the next turn of the loop
    win->findCountThread = NewSlicedJobHandle();
    uitask::Post(fn, "FindCountThread");
#else
    win->findCountThread = StartThread(fn, StrL("FindCountThread"));
    if (!win->findCountThread) {
        SafeEngineRelease(&engine);
        delete d;
        return;
    }
#endif
    d->thread = win->findCountThread;
}

// progressCb on the document's TextSearch points at ftd. Drop it before ftd is
// deleted: a later search on the UI thread (DDE GotoPageWord) calls it.
static void DropFindProgressCb(MainWindow* win, FindThreadData* ftd) {
    if (!IsMainWindowValid(win)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSearch) {
        return;
    }
    ProgressUpdateCb& cb = dm->textSearch->progressCb;
    if ((cb.userData & ~ProgressUpdateCb::kDropsArgBit) != (uintptr_t)ftd) {
        return;
    }
    cb = {};
}

void FindEndTask(FindEndTaskData* d) {
    auto* win = d->win;
    auto* ftd = d->ftd;
    auto* textSel = d->textSel;
    auto wasModifiedCanceled = d->wasModifiedCanceled;
    auto loopedAround = d->loopedAround;

    AutoDelete delData(d);
    DropFindProgressCb(win, ftd);
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    if (win->findThread != ftd->thread) {
        // Race condition: FindTextOnThread/AbortFinding was
        // called after the previous find thread ended but
        // before this FindEndTask could be executed
        return;
    }
    if (!win->IsDocLoaded()) {
        // the UI has already been disabled and hidden
    } else if (textSel) {
        ShowSearchResult(win, textSel, wasModifiedCanceled);
        ftd->HideUI(true, loopedAround);
        UpdateMatchCount(win, ftd->text);
    } else {
        // nothing found, or find-as-you-type self-canceled before reaching a
        // far match. Still kick the full-document count: it does its own
        // complete scan, so the n/m counter and the results list reflect every
        // match even when the incremental find gave up. (Runs only now that the
        // find thread has exited, so the two never scan the engine at once.)
        ClearSearchResult(win);
        ftd->HideUI(false, !wasModifiedCanceled);
        UpdateMatchCount(win, ftd->text);
    }
    win->findThread = nullptr;
}

static void PostFindEnd(FindThreadData* ftd, Vec<TextSel>* rect, bool canceled) {
    auto* data = new FindEndTaskData;
    data->win = ftd->win;
    data->ftd = ftd;
    data->textSel = nullptr;
    data->loopedAround = false;

    // a cancel that arrives after the match was found (find-as-you-type giving
    // up) must not drop it: dm->textSearch already holds it, so the view has to
    // go there. A real abort is dropped by FindEndTask (findThread changed).
    if (rect) {
        data->textSel = rect;
        data->wasModifiedCanceled = ftd->wasModified;
        data->loopedAround = ftd->loopedAround;
    } else {
        data->wasModifiedCanceled = canceled;
    }
    auto fn = MkFunc0<FindEndTaskData>(FindEndTask, data);
    uitask::Post(fn, "TaskFindEnd");
}

// Without threads (see kUiSliceMs) this runs in slices: a slice that runs out
// of time posts the next one, which carries on with dm->textSearch where it
// paused
void FindThread(FindThreadData* ftd) {
    MainWindow* win = ftd->win;
    if (!kHasThreads && (!IsMainWindowValid(win) || win->findThread != ftd->thread)) {
        // aborted or replaced since it was posted: JoinFindThread() can't wait
        // for slices, and the document may be gone
        DropFindProgressCb(win, ftd);
        delete ftd;
        return;
    }
    // like a thread, a later slice stays with the document it started on, even
    // when another tab is current now
    DisplayModel* dm = ftd->started ? ftd->dm : win->AsFixed();
    if (!kHasThreads && !dm) {
        // a tab without a fixed-layout document became current before the
        // first slice
        PostFindEnd(ftd, nullptr, true);
        return;
    }
    ReportIf(!dm);
    auto* textSearch = dm->textSearch;
    DocController* ctrl = dm;

    auto* engine = dm->GetEngine();
    engine->AddRef();
    AutoCall releaseEngine(SafeEngineRelease<EngineBase>, &engine);

    Vec<TextSel>* rect;
    // only this find's calls run in slices: the UI thread also searches
    // dm->textSearch directly, and expects an answer
    textSearch->StartSlice(kHasThreads ? 0 : kUiSliceMs);
    if (ftd->started) {
        rect = textSearch->Resume();
    } else {
        ftd->started = true;
        ftd->dm = dm;
        textSearch->progressCb = MkFunc1<FindThreadData, ProgressUpdateData*>(ForwardProgress<FindThreadData>, ftd);
        textSearch->SetDirection(ftd->direction);
        int currPageNo = textSearch->GetCurrentPageNo();
        if (ftd->wasModified || !ctrl->ValidPageNo(currPageNo) || !(bool)dm->GetPageInfo(currPageNo)->visibleRatio) {
            rect = textSearch->FindFirst(ctrl->CurrentPageNo(), ftd->text);
        } else {
            rect = textSearch->FindNext();
        }
    }

    if (!textSearch->paused && !ftd->loopedAround && !AtomicBoolGet(&win->findCancelled) && !rect) {
        // With no further findings, start over (unless this was a new search from the beginning)
        int startPage = (TextSearch::Direction::Forward == ftd->direction) ? textSearch->RestrictFirst()
                                                                           : textSearch->RestrictLast();
        if (!ftd->wasModified || ctrl->CurrentPageNo() != startPage) {
            ftd->loopedAround = true;
            rect = textSearch->FindFirst(startPage, ftd->text);
        }
    }
    textSearch->sliceMs = 0;
    if (textSearch->paused) {
        uitask::Post(MkFunc0(FindThread, ftd), "FindThread");
        return;
    }

    // FindEndTask matches win->findThread against ftd->thread. Both are set
    // by FindTextOnThread on the UI thread before the posted task can run
    PostFindEnd(ftd, rect, AtomicBoolGet(&win->findCancelled));
    if (kHasThreads) {
        // a slice runs on the UI thread, whose temp memory isn't ours to free
        DestroyTempArena();
    }
}

// join the interactive find worker, which drives dm->textSearch. Leaves a
// counting scan running: that one has its own TextSearch, so only callers that
// mean to stop searching the document need AbortFinding()
bool JoinFindThread(MainWindow* win, bool hideMessage) {
    bool res = false;
    if (win->findThread) {
        res = true;
        logf("JoinFindThread: setting win->findCancelled to true\n");
        AtomicBoolSet(&win->findCancelled, true);
        WaitThread(win->findThread, -1);
        win->findThread = nullptr;
    }
    AtomicBoolSet(&win->findCancelled, false);

    if (hideMessage) {
        bool didRemove = RemoveNotificationsForGroup(win, kNotifFindProgress);
        if (didRemove) {
            res = true;
        }
    }
    return res;
}

// wasModified
//   if true, starting a search for new term
//   if false, searching for the next occurrence of previous term
// Callers may pass wasModified=false incorrectly (e.g. tab switch, DDE). If the
// term differs from TextSearch::lastText we force wasModified=true. Callers can
// still pass true for the same text (restart after match-case toggle, etc.).
void FindTextOnThread(MainWindow* win, TextSearch::Direction direction, Str text, bool wasModified, bool showProgress) {
    if (!win) {
        return;
    }
    AbortFinding(win, false);
    if (len(text) == 0) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm || !dm->textSearch) {
        return;
    }
    // FindThread runs on a worker thread and can't touch DisplayModel; do
    // the layout and the resync it needs here, before it starts
    EnsureFullLayout(dm);
    RememberFindQuery(win, text);
    if (ApplyFindPageRange(win)) {
        wasModified = true;
    }
    // Synchronize all options after joining the previous worker. The floating
    // window may have no compact edit to hold its modified flag.
    auto* ts = dm->textSearch;
    if (ts->wildcards != win->findWildcards || ts->matchCase != win->findMatchCase ||
        ts->matchWholeWord != win->findMatchWholeWord) {
        ts->SetWildcards(win->findWildcards);
        ts->SetMatchCase(win->findMatchCase);
        ts->SetMatchWholeWord(win->findMatchWholeWord);
        wasModified = true;
    }
    // Match SetText()'s normalization: strip one leading space (word-start)
    // so trailing/whole-word spaces still compare correctly.
    Str searchText = text;
    if (searchText && searchText.s[0] == ' ') {
        searchText = Str(searchText.s + 1, searchText.len - 1);
    }
    if (!str::Eq(searchText, dm->textSearch->lastText)) {
        wasModified = true;
    }
    // closing the find UI dropped the search position: start over from the
    // current page instead of continuing from nowhere
    if (len(dm->textSearch->pageText) == 0) {
        wasModified = true;
    }
    // a new/changed term starts a search if the find UI didn't (e.g. F3 after
    // a tab switch); Find Next/Prev for the same term doesn't
    if (wasModified) {
        MarkSearchStart(win);
    }
    FindThreadData* ftd = new FindThreadData(win, direction, text, wasModified);
    ftd->ShowUI(showProgress);
    win->findThread = nullptr;
    auto fn = MkFunc0(FindThread, ftd);
#if OS_WASM
    // no threads: FindThread runs in slices, from the next turn of the loop
    win->findThread = NewSlicedJobHandle();
    uitask::Post(fn, "FindThread");
#else
    win->findThread = StartThread(fn, StrL("FindThread"));
#endif
    ftd->thread = win->findThread; // safe because only accesssed on ui thread
}

// Replace in 'pattern' the macros %f %l %c by 'path', 'line' and 'col'
static TempStr BuildOpenFileCmdTemp(Str pattern, Str path, int line, int col) {
    str::Builder cmdline;
    cmdline.Reserve(256);

    logf("BuildOpenFileCmdTemp: path: '%s', pattern: '%s'\n", path, pattern);
    Str s = pattern;
    while (s) {
        int percIdx = str::IndexOfChar(s, '%');
        if (percIdx < 0) {
            cmdline.Append(s);
            break;
        }
        cmdline.Append(Str(s.s, percIdx));
        if (percIdx + 1 >= s.len) {
            cmdline.Append(Str(s.s + percIdx, s.len - percIdx));
            break;
        }
        char spec = s.s[percIdx + 1];
        if (spec == 'f') {
            // Defense in depth against argument injection via a crafted synctex
            // source name (GHSA-jf4v-rw66-j4w2). Every built-in editor template
            // wraps %f in quotes, so a '"' in the path would close that quote and
            // turn the rest into separate argv tokens for the editor. Double each
            // '"' so it stays one token. The primary fix rejects such names in
            // SyncTex::DocToSource; this covers other callers and user templates.
            if (str::ContainsChar(path, '"')) {
                cmdline.Append(str::ReplaceTemp(path, StrL("\""), StrL("\"\"")));
            } else {
                cmdline.Append(path);
            }
        } else if (spec == 'l') {
            cmdline.Append(fmt("%d", line));
        } else if (spec == 'c') {
            cmdline.Append(fmt("%d", col));
        } else if (spec == '%') {
            cmdline.AppendChar('%');
        } else {
            cmdline.Append(Str(s.s + percIdx, 2));
        }
        s = Str(s.s + percIdx + 2, s.len - percIdx - 2);
    }

    return ToStrTemp(cmdline);
}

// returns true if inverse search was performed
// ng: orig runs the editor with LaunchProcessInDir(cmdLine, appDir). Off
// Windows there is no CreateProcess wrapper for a whole command line, so the
// first token is the program and the rest its arguments.
static bool LaunchInverseSearchCmd(Str cmdLine) {
#if OS_WIN
    // resolve relative paths with relation to SumatraPDF.exe's directory
    TempStr appDir = GetSelfExeDirTemp();
    AutoCloseHandle process(LaunchProcessInDir(cmdLine, appDir));
    return process != nullptr;
#else
    Str rest = cmdLine;
    TempStr exe;
    if (rest.len > 0 && rest.s[0] == '"') {
        int endIdx = str::IndexOfChar(Str(rest.s + 1, rest.len - 1), '"');
        if (endIdx < 0) {
            return false;
        }
        exe = str::DupTemp(Str(rest.s + 1, endIdx));
        rest = Str(rest.s + endIdx + 2, rest.len - endIdx - 2);
    } else {
        int spaceIdx = str::IndexOfChar(rest, ' ');
        if (spaceIdx < 0) {
            exe = str::DupTemp(rest);
            rest = {};
        } else {
            exe = str::DupTemp(Str(rest.s, spaceIdx));
            rest = Str(rest.s + spaceIdx + 1, rest.len - spaceIdx - 1);
        }
    }
    str::TrimChar(rest, ' ');
    return LaunchProgram(exe, rest);
#endif
}

bool OnInverseSearch(MainWindow* win, int x, int y) {
    if (OS_WASM || !CanAccessDisk() || gPluginMode) {
        return false;
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab || tab->GetEngineType() != kindEngineMupdf) {
        return false;
    }
    DisplayModel* dm = tab->AsFixed();

    // Clear the last forward-search result
    VecReset(win->fwdSearchMark.rects);
    win->RedrawCanvas();

    // On double-clicking error message will be shown to the user
    // if the PDF does not have a synchronization file
    if (!dm->pdfSync) {
        Str path = tab->filePath;
        int err = Synchronizer::Create(path, dm->GetEngine(), &dm->pdfSync);
        if (err == PDFSYNCERR_SYNCFILE_NOTFOUND) {
            // We used to warn that "No synchronization file found" at this
            // point if gSettings->enableTeXEnhancements is set; we no longer
            // so do because a double-click has several other meanings
            // (selecting a word or an image, navigating quickly using links)
            // and showing an unrelated warning in all those cases seems wrong
            return false;
        }
        if (err != PDFSYNCERR_SUCCESS) {
            NotificationCreateArgs args;
            args.win = win;
            args.msg = Tr("Synchronization file cannot be opened");
            ShowNotification(args);
            return true;
        }
    }

    int pageNo = dm->GetPageNoByPoint(Point(x, y));
    if (!tab->ctrl->ValidPageNo(pageNo)) {
        return false;
    }

    Point pt = ToPoint(dm->CvtFromScreen(Point(x, y), pageNo));
    Str srcfilepath;
    int line = 0;
    int col = 0;
    int err = dm->pdfSync->DocToSource(pageNo, pt, srcfilepath, &line, &col);
    if (err != PDFSYNCERR_SUCCESS) {
        NotificationCreateArgs args;
        args.win = win;
        args.msg = Tr("No synchronization info at this position");
        ShowNotification(args);
        return true;
    }

    Str inverseSearch = gSettings->inverseSearchCmdLine;
    if (len(inverseSearch) == 0) {
        Vec<TextEditor*> editors;
        DetectTextEditors(editors);
        if (len(editors) > 0) {
            inverseSearch = str::DupTemp(editors[0]->openFileCmd);
        }
    }

    Str cmdLine;
    if (inverseSearch) {
        cmdLine = BuildOpenFileCmdTemp(inverseSearch, srcfilepath, line, col);
    }
    str::Free(srcfilepath);

    NotificationCreateArgs args;
    args.win = win;
    args.plainText = true;
    args.msg = Tr("Cannot start the inverse search command. Check its command line in Settings.");
    if (len(cmdLine) > 0) {
        if (!LaunchInverseSearchCmd(cmdLine)) {
            ShowNotification(args);
        }
    } else if (gSettings->enableTeXEnhancements) {
        ShowNotification(args);
    }

    return true;
}

// Flash the same mark used for LaTeX forward search at an internal-link dest
// (issues #1085, #5945). Always fades; ForwardSearch.HighlightPermanent stays
// a SyncTeX-only option. Held longer than SyncTeX (kHideLinkDestMarkDelayInMs)
// so the mark is still visible after the page jump.
void ShowLinkDestHighlight(MainWindow* win, int pageNo, RectF dest, bool always) {
    if (!win || !win->AsFixed()) {
        return;
    }
    VecReset(win->fwdSearchMark.rects);
    win->fwdSearchMark.show = false;
    if (!gSettings || (!gSettings->highlightLinkDestination && !always)) {
        return;
    }
    DisplayModel* dm = win->AsFixed();
    if (!dm->ValidPageNo(pageNo)) {
        return;
    }
    Rect hl;
    if (!LinkDestHighlightRect(dm, pageNo, dest, &hl)) {
        return;
    }
    VecAppend(win->fwdSearchMark.rects, hl);
    win->fwdSearchMark.page = pageNo;
    win->fwdSearchMark.show = true;
    win->fwdSearchMark.hideStep = 0;
    HideFwdSearchMarkAfter(win, kHideLinkDestMarkDelayInMs);
    ScheduleRepaint(win, 0);
}

// Prefer the MainWindow that owns hwnd when it already has pdfFile open
// (any tab); otherwise fall back to the global FindMainWindowByFile.
MainWindow* FindDdeTargetWindow(HWND hwnd, Str pdfFile, bool focusTab) {
    MainWindow* prefer = WindowFromHwnd(hwnd);
    if (prefer) {
        WindowTab* tab = FindTabByFilePath(pdfFile, prefer);
        if (tab) {
            if (focusTab) {
                SelectTabInWindow(tab);
            }
            return prefer;
        }
    }
    return FindMainWindowByFile(pdfFile, focusTab);
}

static Str HandleGetFileStateCmd(Str cmd, bool* ack, str::Builder& res) {
    TempStr filePath;
    Str next = str::Parse(cmd, "[GetFileState(\"%s\")]", &filePath);
    if (str::IsNull(next)) {
        next = str::Parse(cmd, "[GetFileState()]");
    }
    if (str::IsNull(next)) {
        next = str::Parse(cmd, "[GetFileState]");
    }
    if (str::IsNull(next)) {
        return {};
    }

    // we recognized the command, so from here on we always produce a response
    *ack = true;

    MainWindow* win = nullptr;
    if (len(filePath) > 0) {
        win = FindMainWindowByFile(filePath, true);
    } else {
        // no path given: report the currently active document
        win = LastActiveWindow();
    }
    if (!win) {
        res.Append(StrL("error: no opened file"));
        return next;
    }
    if (!win->IsDocLoaded()) {
        ReloadDocument(win, false);
        if (!win->IsDocLoaded()) {
            res.Append(StrL("error: file not loaded"));
            return next;
        }
    }

    DocController* ctrl = win->ctrl;
    Str docPath = ctrl->GetFilePath();
    // zoom uses the same convention as SetView: a percentage, or -1 = fit page,
    // -2 = fit width, -3 = fit content, -6 = fit height
    float zoom = ctrl->GetZoomVirtual();
    Str view = DisplayModeToString(ctrl->GetDisplayMode());
    res.Append(fmt("path: %s\n", docPath));
    res.Append(fmt("page: %d\n", ctrl->CurrentPageNo()));
    res.Append(fmt("pageCount: %d\n", ctrl->PageCount()));
    res.Append(fmt("zoom: %g\n", zoom));
    res.Append(fmt("view: %s\n", view));
    res.Append(fmt("sumver: %s\n", currentVersion));
    return next;
}

// commands that launch an external program
static bool IsRunProgramCmd(int cmdId) {
    return cmdId == CmdExec || cmdId == CmdSelectionHandler || cmdId == CmdViewWithExternalViewer;
}

static Str HandleCmdCommand(HWND hwnd, Str cmd, bool* ack) {
    TempStr cmdContent;
    Str next = str::Parse(cmd, "[%s]", &cmdContent);
    if (str::IsNull(next)) {
        return {};
    }
    // cmdContent is the full content between [ and ]
    // it might be just "CmdClose" or "CmdCreateAnnotHighlight #00ff00 openEdit"
    // extract the command name (first space-delimited token)
    Str content = cmdContent;
    int spaceIdx = str::IndexOfChar(content, ' ');
    TempStr name;
    if (spaceIdx >= 0) {
        name = str::DupTemp(Str(content.s, spaceIdx));
    } else {
        name = str::DupTemp(content);
    }

    int cmdId = GetCommandIdByName(name);
    if (cmdId < 0) {
        return {};
    }
    // any process in the session can send DDE; don't let it run programs (GHSA-5wm7-225j-9qcj)
    if (IsRunProgramCmd(cmdId)) {
        logf("HandleCmdCommand: refusing '%s' from DDE\n", name);
        return next;
    }
    MainWindow* win = WindowFromHwnd(hwnd);
    if (!win) {
        logf("HandleCmdCommand: not executing DDE because MainWindow for hwnd 0x%p not found\n", hwnd);
        return {};
    }

    // if there are arguments after the command name, create a custom command with those args
    int idToSend = cmdId;
    if (spaceIdx >= 0) {
        CustomCommand* customCmd = CreateCommandFromDefinition(cmdContent);
        if (customCmd) {
            idToSend = customCmd->id;
        }
    }

    logf("HandleCmdCommand: sending %d (%s) command\n", idToSend, cmdContent);
    ExecuteCmd(win, idToSend);
    *ack = true;
    return next;
}

#if OS_WIN

// returns the document position currently under the mouse cursor, in PDF points
// -- the same unit as the "pt" cursor-position notification and .smx files
// (issue #1411). page is 0 if the cursor isn't over a page.
static Str HandleGetMousePosCmd(Str cmd, bool* ack, str::Builder& res) {
    Str next = str::Parse(cmd, "[GetMousePos()]");
    if (str::IsNull(next)) {
        next = str::Parse(cmd, "[GetMousePos]");
    }
    if (str::IsNull(next)) {
        return {};
    }
    *ack = true;
    Point pos;
    DisplayModel* dm = DdeMousePosModel(&pos);
    if (!dm) {
        res.Append(StrL("error: no document\n"));
        return next;
    }
    int pageNo = dm->GetPageNoByPoint(pos);
    bool validPage = dm->ValidPageNo(pageNo);
    PointF pt = dm->CvtFromScreen(pos);
    // match FormatCursorPositionTemp's "pt" computation exactly
    EngineBase* engine = dm->GetEngine();
    float dpi = engine->fileDPI;
    float x = pt.x < 0 ? 0 : pt.x;
    float y = pt.y < 0 ? 0 : pt.y;
    double xPt = (double)x / dpi * 72.0;
    double yPt = (double)y / dpi * 72.0;
    res.Append(fmt("page: %d\n", validPage ? pageNo : 0));
    res.Append(fmt("x: %.2f\n", xPt));
    res.Append(fmt("y: %.2f\n", yPt)); // MuPDF convention: origin top-left, y down
    if (validPage) {
        // also provide PDF/Adobe coordinates: origin bottom-left, y up (#1411)
        double pageHeightPt = (double)engine->PageMediabox(pageNo).dy / dpi * 72.0;
        res.Append(fmt("ypdf: %.2f\n", pageHeightPt - yPt));
    }
    return next;
}

// a length or position on a page in PDF points, as GetMousePos gives them
static double DdePoints(EngineBase* engine, float v) {
    return (double)v / engine->fileDPI * 72.0;
}

// the selection of the active document: its file, a rect per line of
// text (or the selected area) and, last, the text, which can span lines
static Str HandleGetSelectionCmd(Str cmd, bool* ack, str::Builder& res) {
    Str next = str::Parse(cmd, "[GetSelection()]");
    if (str::IsNull(next)) {
        next = str::Parse(cmd, "[GetSelection]");
    }
    if (str::IsNull(next)) {
        return {};
    }
    *ack = true;
    MainWindow* win = LastActiveWindow();
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    Vec<SelectionOnPage>* sel = tab ? tab->selectionOnPage : nullptr;
    if (!dm || !win->showSelection || !sel || len(*sel) == 0) {
        res.Append(StrL("error: no selection\n"));
        return next;
    }
    EngineBase* engine = dm->GetEngine();
    res.Append(fmt("path: %s\n", tab->filePath));
    for (SelectionOnPage& s : *sel) {
        RectF r = s.rect;
        res.Append(fmt("rect: %d %.2f %.2f %.2f %.2f\n", s.pageNo, DdePoints(engine, r.x), DdePoints(engine, r.y),
                       DdePoints(engine, r.dx), DdePoints(engine, r.dy)));
    }
    bool isTextOnly = false;
    TempStr text = GetSelectedTextTemp(tab, StrL("\n"), isTextOnly);
    res.Append(fmt("text: %s\n", text));
    return next;
}

// Notifications to DdeNotifyServer go out one at a time, in order, from a
// background thread: DDEExecute waits up to 10 s for the application, which
// must not hold up the UI.
static Mutex gDdeNotifyLock;
static StrVec gDdeNotifyQueue;
static bool gDdeNotifySending = false;

static void DdeNotifySend() {
    for (;;) {
        Str server, topic, cmd;
        {
            ScopedMutex lock(&gDdeNotifyLock);
            if (len(gDdeNotifyQueue) < 3) {
                gDdeNotifySending = false;
                return;
            }
            server = str::DupTemp(gDdeNotifyQueue[0]);
            topic = str::DupTemp(gDdeNotifyQueue[1]);
            cmd = str::DupTemp(gDdeNotifyQueue[2]);
            for (int i = 0; i < 3; i++) {
                gDdeNotifyQueue.RemoveAt(0);
            }
        }
        if (!DDEExecute(ToWStrTemp(server), ToWStrTemp(topic), ToWStrTemp(cmd))) {
            logf("DdeNotifySend: '%s' didn't take '%s'\n", server, cmd);
        }
    }
}

static void DdeNotify(Str cmd) {
    Str server = gSettings->ddeNotifyServer;
    if (len(server) == 0) {
        return;
    }
    Str topic = len(gSettings->ddeNotifyTopic) == 0 ? StrL("control") : gSettings->ddeNotifyTopic;
    ScopedMutex lock(&gDdeNotifyLock);
    gDdeNotifyQueue.Append(server);
    gDdeNotifyQueue.Append(topic);
    gDdeNotifyQueue.Append(cmd);
    if (!gDdeNotifySending) {
        gDdeNotifySending = true;
        RunAsync(MkFunc0Void(DdeNotifySend), StrL("DdeNotify"));
    }
}

// s as a quoted DDE argument: \ and " escaped with \, a line break as \n
static void AppendDdeQuoted(str::Builder& out, Str s) {
    out.AppendChar('"');
    for (int i = 0; i < len(s); i++) {
        char c = s.s[i];
        if (c == '\\' || c == '"') {
            out.AppendChar('\\');
            out.AppendChar(c);
        } else if (c == '\n') {
            out.Append(StrL("\\n"));
        } else if (c != '\r') {
            out.AppendChar(c);
        }
    }
    out.AppendChar('"');
}
#endif

void DdeNotifyTextSelected(MainWindow* win) {
#if OS_WIN
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    if (len(gSettings->ddeNotifyServer) == 0 || !tab || !win->showSelection || !tab->selectionOnPage ||
        len(*tab->selectionOnPage) == 0) {
        return;
    }
    bool isTextOnly = false;
    TempStr text = GetSelectedTextTemp(tab, StrL("\n"), isTextOnly);
    if (len(text) == 0) {
        return;
    }
    str::Builder cmd;
    cmd.Append(StrL("[TextSelected("));
    AppendDdeQuoted(cmd, tab->filePath);
    cmd.Append(fmt(",%d,", (*tab->selectionOnPage)[0].pageNo));
    AppendDdeQuoted(cmd, text);
    cmd.Append(StrL(")]"));
    DdeNotify(ToStrTemp(cmd));
#endif
}

void DdeNotifyPageClicked(MainWindow* win, int pageNo, PointF pt) {
#if OS_WIN
    WindowTab* tab = win ? win->CurrentTab() : nullptr;
    DisplayModel* dm = win ? win->AsFixed() : nullptr;
    if (len(gSettings->ddeNotifyServer) == 0 || !tab || !dm || !dm->ValidPageNo(pageNo)) {
        return;
    }
    EngineBase* engine = dm->GetEngine();
    str::Builder cmd;
    cmd.Append(StrL("[PageClicked("));
    AppendDdeQuoted(cmd, tab->filePath);
    cmd.Append(
        fmt(",%d,%.2f,%.2f)]", pageNo, DdePoints(engine, std::max(pt.x, 0.f)), DdePoints(engine, std::max(pt.y, 0.f))));
    DdeNotify(ToStrTemp(cmd));
#endif
}

#if OS_WIN
static bool HandleRequestCmds(Str cmd, str::Builder& rsp) {
    bool didHandle = false;
    while (cmd) {
        logf("HandleRequestCmds: '%s'\n", cmd);

        Str nextCmd = HandleGetFileStateCmd(cmd, &didHandle, rsp);
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleGetOpenFilesCmd(cmd, &didHandle, rsp);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleGetMousePosCmd(cmd, &didHandle, rsp);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleGetSelectionCmd(cmd, &didHandle, rsp);
        }
        if (str::IsNull(nextCmd)) {
            TempStr tmp;
            nextCmd = str::Parse(cmd, "%s]", &tmp);
        }
        cmd = nextCmd;
    }
    return didHandle;
}

LRESULT OnDDERequest(HWND hwnd, WPARAM wp, LPARAM lp) {
    // window that is sending us the message
    HWND hwndClient = (HWND)wp;

    UINT fmt = LOWORD(lp);
    if (fmt != CF_TEXT && fmt != CF_UNICODETEXT) {
        logf("OnDDERequest: invalid fmt '%d'\n", (int)fmt);
        return 0;
    }
    ATOM a = HIWORD(lp);
    TempStr cmd = AtomToStrTemp(a);
    if (len(cmd) == 0) {
        return 0;
    }

    str::Builder rsp;
    bool didHandle = HandleRequestCmds(cmd, rsp);
    if (!didHandle) {
        rsp.Reset(StrL("error: unknown command"));
    }

    void* data;
    int cbData;
    int cch = 0;
    if (fmt == CF_TEXT) {
        data = (void*)ToStr(rsp).s;
        cbData = len(rsp) + 1;
    } else {
        WCHAR* tmp = CWStrTemp(ToStr(rsp), cch);
        data = (void*)tmp;
        cbData = (cch + 1) * 2;
    }

    // the payload goes at DDEDATA.Value, i.e. offsetof(DDEDATA, Value) -- NOT
    // sizeof(DDEDATA), whose trailing Value[1] + padding would push it too far
    // and the client would read zeros
    int cbDdeData = (int)offsetof(DDEDATA, Value);
    u8* res = (u8*)AllocZero(GetTempArena(), cbDdeData + cbData);
    DDEDATA* ddeData = (DDEDATA*)res;
    ddeData->fResponse = 1; // this data answers a WM_DDE_REQUEST (not an advise)
    ddeData->fRelease = 1;  // tell client to free HGLOBAL
    ddeData->cfFormat = (short)fmt;
    memcpy(res + cbDdeData, data, (size_t)cbData);

    HGLOBAL h = MemToHGLOBAL(res, cbDdeData + cbData, GMEM_MOVEABLE | GMEM_DDESHARE);
    // must use PackDDElParam, not MAKELPARAM: on 64-bit MAKELPARAM would
    // truncate the HGLOBAL to 16 bits and the DDE client would dereference a
    // garbage handle (crash in user32's WM_DDE_DATA handling)
    LPARAM lpres = PackDDElParam(WM_DDE_DATA, (UINT_PTR)h, a);
    if (!PostMessageW(hwndClient, WM_DDE_DATA, (WPARAM)hwnd, lpres)) {
        // the client went away: we still own the data and the packed lParam
        GlobalFree(h);
        FreeDDElParam(WM_DDE_DATA, lpres);
    }
    return 0;
}

LRESULT OnDDEInitiate(HWND hwnd, WPARAM wp, LPARAM lp) {
    ATOM aServer = GlobalAddAtomW(kSumatraDdeServer);
    ATOM aTopic = GlobalAddAtomW(kSumatraDdeTopic);

    if (LOWORD(lp) == aServer && HIWORD(lp) == aTopic) {
        SendMessageW((HWND)wp, WM_DDE_ACK, (WPARAM)hwnd, MAKELPARAM(aServer, aTopic));
    } else {
        GlobalDeleteAtom(aServer);
        GlobalDeleteAtom(aTopic);
    }
    return 0;
}

LRESULT OnDDETerminate(HWND hwnd, WPARAM wp, LPARAM) {
    PostMessageW((HWND)wp, WM_DDE_TERMINATE, (WPARAM)hwnd, 0L);
    return 0;
}

#endif // OS_WIN

void FindTextOnThread(MainWindow* win, TextSearch::Direction direction, bool showProgress) {
    if (!win->findEdit) {
        return;
    }
    TempStr s = FindEditTextTemp(win);
    // if document is rtl, need to reverse the text
    // s = ReverseTextTemp(s);
    bool wasModified = FindEditIsModified(win);
    if (!wasModified) {
        // check if the find text differs from the current tab's cached search text
        DisplayModel* dm = win->AsFixed();
        if (dm && dm->textSearch) {
            // compare with lastText, not findText: SetText strips a trailing
            // space (match word end) from findText but keeps it in lastText, and
            // strips a leading space (match word start) from both. Normalize s
            // the same way (drop one leading space) so trailing/leading/whole-word
            // searches don't always look "modified" and find-next can advance.
            Str searchText = s;
            if (searchText && searchText.s[0] == ' ') {
                searchText = Str(searchText.s + 1, searchText.len - 1);
            }
            if (!str::Eq(searchText, dm->textSearch->lastText)) {
                wasModified = true;
            }
        }
    }
    FindEditSetModified(win, false);
    FindTextOnThread(win, direction, s, wasModified, showProgress);
}

bool HandleExecuteCmds(HWND hwnd, Str cmd) {
    DdeExecuteBegin();
    // a copy: cmd is often a TempStr, and opening a window can render and reset
    // the temp arena while the handlers still parse the rest of it
    Str ownedCmd = str::Dup(cmd);
    AutoFree freeOwnedCmd(ownedCmd.s);
    cmd = ownedCmd;

    bool didHandle = false;
    while (cmd) {
        logf("HandleExecuteCmds: '%s'\n", cmd);

        Str nextCmd = HandleSyncCmd(cmd, &didHandle);
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleOpenCmd(cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleGotoCmd(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandlePageCmd(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleSetViewCmd(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleFullScreenCmd(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleSearchCmd(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleGotoPageWordCmd(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleCmdCommand(hwnd, cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            nextCmd = HandleNewWindowCmd(cmd, &didHandle);
        }
        if (str::IsNull(nextCmd)) {
            // forwards compatibility: ignore unknown commands (maybe from newer version)
            TempStr tmp;
            nextCmd = str::Parse(cmd, "%s]", &tmp);
        }
        cmd = nextCmd;
    }
    return didHandle;
}

void BrowserFindUpdateStatus(MainWindow* win, DocController* md, int pageCur, int pageTotal) {
    if (win->browserFindTotal < 0) {
        // the all-pages sweep hasn't finished: show per-page numbers for now
        TempStr s = fmt("%d / %d", pageCur, pageTotal);
        FindBarSetStatus(win, s, pageTotal);
        return;
    }
    win->browserFindCurrent = BrowserFindGlobalMatchIdx(win, md->CurrentPageNo(), pageCur);
    TempStr s = fmt("%d / %d", win->browserFindCurrent + 1, win->browserFindTotal);
    FindBarSetStatus(win, s, win->browserFindTotal);
    BrowserFindStatusShown(win);
}

bool ApplyFindPageRange(MainWindow* win) {
    TempStr spec = FindPagesEditTextTemp(win);
    bool changed = !str::Eq(spec, win->findPageRangeText);
    str::ReplaceWithCopy(&win->findPageRangeText, spec);
    DisplayModel* dm = win->AsFixed();
    if (dm && dm->textSearch) {
        Vec<bool> allowed;
        int nPages = dm->PageCount();
        if (!ParseFindPageRange(spec, nPages, allowed)) {
            VecReset(allowed);
        }
        dm->textSearch->SetAllowedPages(allowed);
    }
    return changed;
}

bool FindFlushPendingSearch(MainWindow* win) {
    if (!FindDebouncePending(win)) {
        return false;
    }
    CancelPendingFind(win);
    if (HasFindText(win)) {
        StartIncrementalFind(win);
    }
    return true;
}

bool gIsStartup = false;
StrVec gDdeOpenOnStartup;

void PaintCurrentFindMatch(MainWindow* win, DisplayModel* dm, TextSearch* ts, PaintRef ctx) {
    if (!ts || len(ts->result) == 0) {
        return;
    }
    ParsedColor* parsedCol = GetPrefsColor(gSettings->fixedPageUI.selectionColor);
    u8 alpha = GetAlpha(parsedCol->col);
    if (alpha == 0) {
        alpha = kSelectionDefaultAlpha;
    }
    Rect clipRc = FindPaintClipRc(win, dm);
    Vec<Rect> currentRects;
    AppendTextSelScreenRects(dm, clipRc, &ts->result, currentRects);
    if (len(currentRects) > 0) {
        PaintTransparentRectangles(ctx, clipRc, currentRects, parsedCol->col, alpha);
    }
}

void PaintAllFindMatches(MainWindow* win, PaintRef ctx) {
    if (!win->IsDocLoaded() || !win->AsFixed()) {
        return;
    }
    if (FindEditTextLen(win) == 0) {
        return;
    }

    DisplayModel* dm = win->AsFixed();
    // Matches/count cache are tied to the engine they were built for. After a
    // tab close or reload without InvalidateFindForDocumentChange, refuse to
    // map stale page/glyph coords onto a different document.
    void* engine = (void*)dm->GetEngine();
    if (win->findCountEngine && win->findCountEngine != engine) {
        ClearFindMatches(win);
        win->findCountValid = false;
        win->findCountEngine = nullptr;
        VecReset(win->findCountPositions);
        str::FreePtr(&win->findCountText);
        return;
    }
    TextSearch* ts = dm->textSearch;
    // After the find UI is closed, still highlight the active match so F3 /
    // FindNext navigation is visible (issue #5802). The full match list was
    // cleared on hide; only paint the current TextSearch hit.
    if (!IsFindUIVisible(win)) {
        PaintCurrentFindMatch(win, dm, ts, ctx);
        return;
    }
    if (!win->findCountValid && len(win->findMatches) == 0) {
        // count still running: at least highlight the current match
        PaintCurrentFindMatch(win, dm, ts, ctx);
        return;
    }
    if (len(win->findMatches) == 0) {
        return;
    }
    int firstPage = 0;
    int lastPage = 0;
    GetVisiblePageRange(dm, firstPage, lastPage);
    if (!dm->ValidPageNo(firstPage)) {
        return;
    }

    FindMatchPaintCache& cache = gFindMatchPaintCache;
    bool stale = cache.win != win || cache.dm != dm || cache.countEpoch != win->findCountEpoch;
    if (stale || cache.firstPage != firstPage || cache.lastPage != lastPage) {
        RebuildFindMatchPaintCache(win, dm, firstPage, lastPage);
    }

    u64 currentKey = 0;
    if (ts && len(ts->result) > 0) {
        currentKey = MatchKey(ts->startPage, ts->startGlyph);
    }

    ParsedColor* parsedCol = GetPrefsColor(gSettings->fixedPageUI.selectionColor);
    u8 alpha = GetAlpha(parsedCol->col);
    if (alpha == 0) {
        alpha = kSelectionDefaultAlpha;
    }

    Rect clipRc = FindPaintClipRc(win, dm);
    Vec<Rect> otherRects;
    Vec<Rect> currentRects;
    Vec<FindMatchPaintPageRect>& positions = gFindMatchPaintCache.positions;
    for (int i = 0; i < len(gFindMatchPaintCache.entries); i++) {
        const FindMatchPaintRects& entry = gFindMatchPaintCache.entries[i];
        Vec<Rect>& out = (entry.key == currentKey) ? currentRects : otherRects;
        AppendPageRectsToScreen(dm, clipRc, &positions[entry.firstPos], entry.len, out);
    }

    if (len(otherRects) > 0) {
        PaintTransparentRectangles(ctx, clipRc, otherRects, kFindOtherMatchColor, alpha);
    }
    if (len(currentRects) == 0 && ts && len(ts->result) > 0) {
        AppendTextSelScreenRects(dm, clipRc, &ts->result, currentRects);
    }
    if (len(currentRects) > 0) {
        PaintTransparentRectangles(ctx, clipRc, currentRects, parsedCol->col, alpha);
    }
}

// the current match's color, as in the page: FixedPageUI.SelectionColor
Color FindCurrentMatchColor() {
    return GetPrefsColor(gSettings->fixedPageUI.selectionColor)->col;
}

// what the scrollbar markers were computed for; they only change with these
struct FindScrollMarkersCache {
    MainWindow* win = nullptr;
    DisplayModel* dm = nullptr;
    int epoch = -1;
    int nMatches = -1;
    u64 currentKey = 0;
    Size canvas;
    float zoom = 0;
    int rotation = 0;
    DisplayMode mode = DisplayMode::Automatic;
    int page = 0;
    bool byPage = false;
    Vec<float> markers;
    float current = -1;
};

static FindScrollMarkersCache gFindScrollMarkers;

// a match's place along the vertical scrollbar, 0..1; -1 when the bar doesn't
// cover its page. byPage: the bar's range is the pages (ScrollbarInSinglePage).
static float MatchScrollFraction(DisplayModel* dm, int pageNo, int glyph, bool byPage) {
    EngineBase* engine = dm->GetEngine();
    if (!dm->ValidPageNo(pageNo)) {
        return -1;
    }
    // the glyph when its page's text was extracted (by the count), else the page top
    RectF r{};
    int textLen = 0;
    Rect* coords = nullptr;
    if (engine->TryGetTextForPage(pageNo, &textLen, &coords) && coords && glyph >= 0 && glyph < textLen) {
        r = ToRectF(coords[glyph]);
    }
    if (byPage) {
        RectF mb = engine->PageMediabox(pageNo);
        float inPage = mb.dy > 0 ? limitValue((r.y - mb.y) / mb.dy, 0.f, 1.f) : 0.f;
        return ((float)(pageNo - 1) + inPage) / (float)dm->PageCount();
    }
    // the canvas has the pages that are laid out: all of them when continuous,
    // the current one (or row) otherwise
    Size canvas = dm->GetCanvasSize();
    if (!dm->PageShown(pageNo) || canvas.dy <= 0) {
        return -1;
    }
    Rect onScreen = dm->CvtToScreen(pageNo, r);
    int y = onScreen.y + (onScreen.dy / 2) + dm->GetViewPort().y;
    return limitValue((float)y / (float)canvas.dy, 0.f, 1.f);
}

static int CmpFloat(const float* a, const float* b) {
    return (*a < *b) ? -1 : ((*a > *b) ? 1 : 0);
}

// Where the find matches lie along the vertical scrollbar, as fractions of its
// range (0: top, 1: bottom), sorted; *current is the current match, -1 if none.
// Empty while the find UI is hidden. Called on every paint, so it's cached.
void FindScrollMarkers(MainWindow* win, Vec<float>& out, float* current) {
    VecReset(out);
    *current = -1;
    DisplayModel* dm = win->IsDocLoaded() ? win->AsFixed() : nullptr;
    bool stale = dm && win->findCountEngine && win->findCountEngine != (void*)dm->GetEngine();
    if (!dm || stale || !IsFindUIVisible(win) || FindEditTextLen(win) == 0 || len(win->findMatches) == 0) {
        return;
    }
    TextSearch* ts = dm->textSearch;
    bool hasCurrent = ts && len(ts->result) > 0;
    u64 currentKey = hasCurrent ? MatchKey(ts->startPage, ts->startGlyph) : 0;
    bool byPage = dm->UsesPageScrollbar();
    bool continuous = IsContinuous(dm->GetDisplayMode());

    FindScrollMarkersCache& c = gFindScrollMarkers;
    FindScrollMarkersCache key;
    key.win = win;
    key.dm = dm;
    key.epoch = win->findCountEpoch;
    key.nMatches = len(win->findMatches);
    key.currentKey = currentKey;
    key.canvas = dm->GetCanvasSize();
    key.zoom = dm->GetZoomVirtual();
    key.rotation = dm->GetRotation();
    key.mode = dm->GetDisplayMode();
    // a non-continuous canvas is the current page (row): a new page, new markers
    key.page = continuous ? 0 : dm->CurrentPageNo();
    key.byPage = byPage;
    bool same = c.win == key.win && c.dm == key.dm && c.epoch == key.epoch && c.nMatches == key.nMatches &&
                c.currentKey == key.currentKey && c.canvas == key.canvas && c.zoom == key.zoom &&
                c.rotation == key.rotation && c.mode == key.mode && c.page == key.page && c.byPage == key.byPage;
    if (!same) {
        c.win = key.win;
        c.dm = key.dm;
        c.epoch = key.epoch;
        c.nMatches = key.nMatches;
        c.currentKey = key.currentKey;
        c.canvas = key.canvas;
        c.zoom = key.zoom;
        c.rotation = key.rotation;
        c.mode = key.mode;
        c.page = key.page;
        c.byPage = key.byPage;
        VecReset(c.markers);
        for (const FindMatch& fm : win->findMatches) {
            float f = MatchScrollFraction(dm, fm.startPage, fm.startGlyph, byPage);
            if (f >= 0) {
                VecAppend(c.markers, f);
            }
        }
        VecSort(c.markers, CmpFloat);
        c.current = hasCurrent ? MatchScrollFraction(dm, ts->startPage, ts->startGlyph, byPage) : -1;
    }
    out = c.markers;
    *current = c.current;
}

void PaintForwardSearchMark(MainWindow* win, PaintRef ctx) {
    ReportIf(!win->AsFixed());
    DisplayModel* dm = win->AsFixed();
    int pageNo = win->fwdSearchMark.page;
    PageInfo* pageInfo = dm->GetPageInfo(pageNo);
    if (!pageInfo || 0.0 == pageInfo->visibleRatio) {
        return;
    }

    int hiLiWidth = gSettings->forwardSearch.highlightWidth;
    int hiLiOff = gSettings->forwardSearch.highlightOffset;

    // Draw the rectangles highlighting the forward search results
    Vec<Rect> rects;
    for (int i = 0; i < len(win->fwdSearchMark.rects); i++) {
        Rect rect = win->fwdSearchMark.rects[i];
        rect = dm->CvtToScreen(pageNo, ToRectF(rect));
        if (hiLiOff > 0) {
            float zoom = dm->GetZoomReal(pageNo);
            rect.x = std::max(pageInfo->pageOnScreen.x, 0) + (int)((float)hiLiOff * zoom);
            rect.dx = (int)((hiLiWidth > 0 ? hiLiWidth : 15.0) * zoom);
            rect.y -= 4;
            rect.dy += 8;
        }
        VecAppend(rects, rect);
    }

    u8 alpha =
        (u8)(0x5f * 1.0f * (float)(kHideFwdSearchMarkSteps - win->fwdSearchMark.hideStep) / kHideFwdSearchMarkSteps);
    ParsedColor* parsedCol = GetPrefsColor(gSettings->forwardSearch.highlightColor);
    PaintTransparentRectangles(ctx, FindPaintClipRc(win, dm), rects, parsedCol->col, alpha);
}

static void AppendRing(Vec<Rect>& out, Rect r, int thick) {
    VecAppend(out, Rect(r.x, r.y, r.dx, thick));
    VecAppend(out, Rect(r.x, r.y + r.dy - thick, r.dx, thick));
    VecAppend(out, Rect(r.x, r.y + thick, thick, r.dy - 2 * thick));
    VecAppend(out, Rect(r.x + r.dx - thick, r.y + thick, thick, r.dy - 2 * thick));
}

// ring around the match, drawn outside the text so it doesn't hide it. The
// white halo keeps it visible when the page is the ring's color (#6536)
void PaintFindFlash(MainWindow* win, PaintRef ctx) {
    auto& ff = win->findFlash;
    DisplayModel* dm = win->AsFixed();
    if (!ff.show || !dm || len(ff.rects) == 0) {
        return;
    }
    PageInfo* pageInfo = dm->GetPageInfo(ff.page);
    if (!pageInfo || 0.0 == pageInfo->visibleRatio) {
        return;
    }

    Rect r = dm->CvtToScreen(ff.page, ToRectF(ff.rects[0]));
    for (int i = 1; i < len(ff.rects); i++) {
        r = r.Union(dm->CvtToScreen(ff.page, ToRectF(ff.rects[i])));
    }
    constexpr int kGap = 5;
    constexpr int kThick = 3;
    constexpr int kHalo = 2;
    r.Inflate(kGap + kThick, kGap + kThick);

    Rect clipRc = FindPaintClipRc(win, dm);
    Vec<Rect> halo;
    Rect haloRc = r;
    haloRc.Inflate(kHalo, kHalo);
    AppendRing(halo, haloRc, kThick + 2 * kHalo);
    PaintTransparentRectangles(ctx, clipRc, halo, kColWhite, 0xff, 0);

    Vec<Rect> ring;
    AppendRing(ring, r, kThick);
    ParsedColor* parsedCol = GetPrefsColor(gSettings->forwardSearch.highlightColor);
    PaintTransparentRectangles(ctx, clipRc, ring, parsedCol->col, 0xff, 0);
}
