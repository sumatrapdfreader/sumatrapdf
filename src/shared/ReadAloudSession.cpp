/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/GuessFileType.h"
#if OS_WIN && !defined(SUMATRA_NG)
#include "base/Win.h"
#endif

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "SumatraConfig.h"
#include "Settings.h"
#include "AppSettings.h"
#include "Commands.h"
#include "Translations.h"
#include "DisplayMode.h"
#include "DocController.h"
#include "EngineBase.h"
#include "EngineAll.h"
#include "DisplayModel.h"
#include "TextSelection.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "MainWindow.h"
#include "Notifications.h"
#include "Toolbar.h"
#include "Selection.h"
#include "SumatraPDF.h"
#include "ReadAloud.h"

#include "SumatraLog.h"

// The read-aloud session, shared by orig and ng: what to read, cutting it into
// chunks for the speech backend, following the spoken word. The playback bar,
// the menus and painting stay in each app's ReadAloud.cpp.

int gReadAloudPaintLogState = 0;

#if OS_WIN
struct EpubNarrationSession {
    Arena* arena = ArenaNew();
    WindowTab* tab = nullptr;
    Vec<EpubNarrationClip> clips;
    Vec<EpubNarrationRect> highlight;
    int clip = -1;
    int shownClip = -1;
    int layoutGen = -1;
    Location page;
    double position = 0;
    Point cursor;
    bool fromCursor = false;
    bool played = false;

    ~EpubNarrationSession() { ArenaDelete(arena); }
};

static EpubNarrationSession* gNarration = nullptr;
#endif

static bool HasNarration(WindowTab* tab) {
#if OS_WIN
    return gNarration && gNarration->tab == tab;
#else
    (void)tab;
    return false;
#endif
}

bool ReadAloudIsPlaying() {
    WindowTab* tab = GetReadAloudSourceTab();
    return (tab && HasNarration(tab)) || TtsIsSpeaking();
}

void ReadAloudSetNarrationRate(float speed) {
#if OS_WIN
    NarrationAudioSetRate(speed);
    if (gNarration) {
        ReadAloudPlaybackBarTick(gNarration->tab->win);
    }
#else
    (void)speed;
#endif
}

bool ReadAloudNarrationRects(MainWindow* win, Vec<Rect>& out) {
#if OS_WIN
    WindowTab* tab = GetReadAloudSourceTab();
    if (!win || !tab || !HasNarration(tab) || win->CurrentTab() != tab) {
        return false;
    }
    DisplayModel* dm = tab->AsFixed();
    Rect canvas(0, 0, win->canvasRc.dx, win->canvasRc.dy);
    for (const auto& entry : gNarration->highlight) {
        int page = dm->FindPageNoByLoc(entry.loc);
        if (page <= 0 || !dm->PageVisible(page)) {
            continue;
        }
        Rect rect = dm->CvtToScreen(page, entry.rect);
        int height = DpiScale(2);
        rect.y += rect.dy - height;
        rect.dy = height;
        rect = rect.Intersect(canvas);
        if (!rect.IsEmpty()) {
            VecAppend(out, rect);
        }
    }
    return true;
#else
    (void)win;
    (void)out;
    return false;
#endif
}

void ReadAloudPaintLogOnce(int code, [[maybe_unused]] Str fmt) {
    if (gReadAloudPaintLogState == code) {
        return;
    }
    gReadAloudPaintLogState = code;
    dbgtts("%s\n", fmt);
}

bool ReadAloudGetProgressPage(WindowTab* tab, int* pageOut, int* pageCountOut) {
    if (!tab || !pageOut || !pageCountOut) {
        return false;
    }

    *pageOut = 0;
    *pageCountOut = 0;

    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return false;
    }
    *pageCountOut = dm->PageCount();
#if OS_WIN
    if (HasNarration(tab)) {
        *pageOut = dm->FindPageNoByLoc(gNarration->page);
        return *pageOut > 0;
    }
#endif

    ReadAloudHighlightMap* map = tab->readAloudHighlight;
    if (!map || !map->locs || map->len <= 0) {
        return false;
    }

    int absPos = -1;
    WindowTab* sourceTab = GetReadAloudSourceTab();
    if (sourceTab == tab && TtsIsSpeaking()) {
        int spokenPos = TtsGetSpokenPosUtf8();
        if (spokenPos >= 0) {
            absPos = tab->readAloudHighlightBase + tab->readAloudChunkStart + spokenPos;
        }
    } else if (tab->readAloudResumePos >= 0) {
        absPos = tab->readAloudResumePos;
    } else if (tab->readAloudChunkEnd > 0) {
        absPos = tab->readAloudHighlightBase + tab->readAloudChunkStart;
    }

    if (absPos < 0 || absPos >= map->len) {
        return false;
    }

    int pageNo = dm->FindPageNoByLoc(map->locs[absPos].pageLoc);
    if (pageNo <= 0) {
        return false;
    }

    *pageOut = pageNo;
    return true;
}

bool ReadAloudGetCurrentWordAbsRange(WindowTab* tab, int* startAbsOut, int* endAbsOut) {
    if (!tab || !startAbsOut || !endAbsOut) {
        return false;
    }

    *startAbsOut = 0;
    *endAbsOut = 0;

    ReadAloudHighlightMap* map = tab->readAloudHighlight;
    if (!map || !map->locs || map->len <= 0 || len(tab->readAloudText) == 0) {
        return false;
    }

    int spokenPos = TtsGetSpokenPosUtf8();
    if (spokenPos < 0) {
        return false;
    }

    int chunkLen = tab->readAloudChunkEnd > tab->readAloudChunkStart
                       ? tab->readAloudChunkEnd - tab->readAloudChunkStart
                       : tab->readAloudText.len - tab->readAloudChunkStart;
    Str chunkText = Str(tab->readAloudText.s + tab->readAloudChunkStart, chunkLen);
    int wordStartAbs = tab->readAloudHighlightBase + tab->readAloudChunkStart + spokenPos;
    int wordEndAbs =
        tab->readAloudHighlightBase + tab->readAloudChunkStart + ReadAloudWordEndUtf8(chunkText, spokenPos);
    if (wordStartAbs < 0 || wordStartAbs >= map->len) {
        return false;
    }
    wordEndAbs = std::min(wordEndAbs, map->len);
    if (wordEndAbs <= wordStartAbs) {
        return false;
    }

    *startAbsOut = wordStartAbs;
    *endAbsOut = wordEndAbs;
    return true;
}

bool ReadAloudGetSentenceAbsRange(WindowTab* tab, int wordStartAbs, int wordEndAbs, int* startAbsOut, int* endAbsOut) {
    if (!tab || !startAbsOut || !endAbsOut) {
        return false;
    }

    *startAbsOut = 0;
    *endAbsOut = 0;

    ReadAloudHighlightMap* map = tab->readAloudHighlight;
    if (!map || !map->locs || map->len <= 0 || len(tab->readAloudText) == 0) {
        return false;
    }

    int rel = wordStartAbs - tab->readAloudHighlightBase;
    int sentRelStart = 0;
    int sentRelEnd = 0;
    if (!ReadAloudSentenceRange(tab->readAloudText, rel, &sentRelStart, &sentRelEnd)) {
        return false;
    }

    int chunkStartAbs = tab->readAloudHighlightBase + tab->readAloudChunkStart;
    int chunkLen = tab->readAloudChunkEnd > tab->readAloudChunkStart
                       ? tab->readAloudChunkEnd - tab->readAloudChunkStart
                       : tab->readAloudText.len - tab->readAloudChunkStart;
    int chunkEndAbs = chunkStartAbs + chunkLen;

    int startAbs = tab->readAloudHighlightBase + sentRelStart;
    int endAbs = tab->readAloudHighlightBase + sentRelEnd;
    startAbs = std::max(startAbs, chunkStartAbs);
    endAbs = std::min(endAbs, chunkEndAbs);
    startAbs = std::max(startAbs, 0);
    endAbs = std::min(endAbs, map->len);
    if (endAbs <= startAbs) {
        return false;
    }

    ReadAloudClampVisual(map, wordStartAbs, wordEndAbs, &startAbs, &endAbs);
    if (endAbs <= startAbs) {
        return false;
    }

    *startAbsOut = startAbs;
    *endAbsOut = endAbs;
    return true;
}

bool ReadAloudGetCurrentWordScreenRect(MainWindow* win, Rect* rectOut) {
    if (!rectOut || !win) {
        return false;
    }

    *rectOut = Rect();

    WindowTab* tab = GetReadAloudSourceTab();
    if (!tab || tab->win != win) {
        return false;
    }

    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return false;
    }

    int wordStartAbs = 0;
    int wordEndAbs = 0;
    if (!ReadAloudGetCurrentWordAbsRange(tab, &wordStartAbs, &wordEndAbs)) {
        return false;
    }

    ReadAloudHighlightMap* map = tab->readAloudHighlight;
    Rect unionRect;
    bool hasRect = false;
    for (int i = wordStartAbs; i < wordEndAbs; i++) {
        ReadAloudByteLoc& loc = map->locs[i];
        if (!ReadAloudByteLocHasRect(loc)) {
            continue;
        }
        // not laid out, e.g. its chapter is a placeholder after an EPUB restyle
        int pageNo = dm->FindPageNoByLoc(loc.pageLoc);
        if (pageNo < 1) {
            continue;
        }
        Rect sr = dm->CvtToScreen(pageNo, ToRectF(ReadAloudByteLocToRect(loc)));
        if (!hasRect) {
            unionRect = sr;
            hasRect = true;
        } else {
            unionRect = unionRect.Union(sr);
        }
    }

    if (!hasRect) {
        return false;
    }

    *rectOut = unionRect;
    return true;
}

static bool ReadAloudIsWordRectVisibleInViewport(MainWindow* win, const Rect& wordRect) {
    if (!win) {
        return false;
    }
    // wordRect is canvas-relative; ng's canvasRc has a non-zero origin
    Rect canvas(0, 0, win->canvasRc.dx, win->canvasRc.dy);
    return !wordRect.Intersect(canvas).IsEmpty();
}

bool ReadAloudIsWordRectFullyVisibleInViewport(MainWindow* win, const Rect& wordRect, int margin) {
    if (!win) {
        return false;
    }
    Rect canvas = win->canvasRc;
    if (wordRect.x < margin || wordRect.y < margin) {
        return false;
    }
    if (wordRect.x + wordRect.dx > canvas.dx - margin) {
        return false;
    }
    if (wordRect.y + wordRect.dy > canvas.dy - margin) {
        return false;
    }
    return true;
}

void ReadAloudOnUserViewChanged(MainWindow* win) {
    if (!win || win->readAloudScrollFromCode || !ReadAloudIsPlaying()) {
        return;
    }

    WindowTab* tab = GetReadAloudSourceTab();
    if (!tab || tab->win != win || !tab->readAloudAutoScroll) {
        return;
    }

    if (HasNarration(tab)) {
        Vec<Rect> rects;
        ReadAloudNarrationRects(win, rects);
        tab->readAloudAutoScroll = len(rects) > 0;
        return;
    }
    Rect wordRect;
    if (!ReadAloudGetCurrentWordScreenRect(win, &wordRect) || !ReadAloudIsWordRectVisibleInViewport(win, wordRect)) {
        tab->readAloudAutoScroll = false;
        dbgtts("auto-scroll disabled (user scrolled away from highlight)\n");
    }
}

static Str ReadAloudScopeLabel(WindowTab* tab) {
    if (!tab) {
        return {};
    }
    if (HasNarration(tab)) {
        return Tr("Recorded narration");
    }
    switch (tab->readAloudScope) {
        case WindowTab::ReadAloudScopeSelection:
            return Tr("Selection");
        case WindowTab::ReadAloudScopeViewport:
            return Tr("Top of view");
        case WindowTab::ReadAloudScopeCursor:
            return Tr("From cursor");
        case WindowTab::ReadAloudScopeSmart:
        default:
            return Tr("Smart start");
    }
}

TempStr ReadAloudPlaybackBarTextTemp(WindowTab* tab) {
    if (!tab) {
        return {};
    }

    Str docName = tab->GetTabTitle();
    if (len(docName) == 0) {
        docName = Tr("document");
    }

    int pageNo = 0;
    int pageCount = 0;
    bool hasPage = ReadAloudGetProgressPage(tab, &pageNo, &pageCount);
    Str scope = ReadAloudScopeLabel(tab);

    bool isPaused = CanContinueReadAloud(tab) && !ReadAloudIsPlaying();
    if (hasPage && pageCount > 0) {
        const char* pattern = isPaused ? Tr("Paused \xC2\xB7 %s \xC2\xB7 page %d of %d \xC2\xB7 %s").s
                                       : Tr("Reading \xC2\xB7 %s \xC2\xB7 page %d of %d \xC2\xB7 %s").s;
        return fmt(pattern, docName, pageNo, pageCount, scope);
    }
    const char* pattern = isPaused ? Tr("Paused \xC2\xB7 %s \xC2\xB7 %s").s : Tr("Reading \xC2\xB7 %s \xC2\xB7 %s").s;
    return fmt(pattern, docName, scope);
}

WindowTab* gReadAloudSourceTab = nullptr;

static WindowTab* gReadAloudSessionTab = nullptr;

static void ClearNarration(WindowTab* tab) {
#if OS_WIN
    if (HasNarration(tab)) {
        auto* session = gNarration;
        gNarration = nullptr;
        NarrationAudioClose();
        delete session;
    }
#else
    (void)tab;
#endif
}

void ReadAloudSaveVoicePref(Str voiceId) {
    if (!gSettings) {
        return;
    }
    str::ReplaceWithCopy(&gSettings->readAloudVoiceId, voiceId);
    ScheduleSaveSettings();
}

// WinRT speech synthesis is too slow for whole-document requests; speak in chunks.
static constexpr int kReadAloudMaxChunkLen = 1024;

// Prefer a sentence end in the window so TTS does not drop intonation mid-clause
// (issue #6110). Skip "e.g. the" (lowercase after the period). Else last space.
static int ReadAloudFindChunkEnd(Str text, int start, int maxLen) {
    int textLen = text.len;
    if (start >= textLen) {
        return textLen;
    }

    int limit = start + maxLen;
    if (limit >= textLen) {
        return textLen;
    }

    int bestSent = start;
    int bestSpace = start;
    int i = start;
    while (i < limit) {
        int c = Utf8CodepointNext(text, i);
        if (c == ' ' || c == '\t') {
            bestSpace = i;
            continue;
        }
        if (!IsReadAloudSentPunct(c)) {
            continue;
        }

        int after = ReadAloudAfterSentEnd(text, i);
        if (after == 0) {
            continue;
        }
        if (after > start && after <= limit) {
            bestSent = after;
        }
    }

    if (bestSent > start) {
        return bestSent;
    }
    if (bestSpace > start) {
        return bestSpace;
    }
    return Utf8CodepointStartByte(text, limit);
}

static void ReadAloudQueueNext(WindowTab* tab) {
    if (!tab || tab->readAloudQueuedEnd > 0 || len(tab->readAloudText) == 0) {
        return;
    }
    if (tab->readAloudChunkEnd >= tab->readAloudText.len) {
        return;
    }

    int start = tab->readAloudChunkEnd;
    int end = ReadAloudFindChunkEnd(tab->readAloudText, start, kReadAloudMaxChunkLen);
    if (start >= end) {
        return;
    }

    TempStr chunk = str::DupTemp(Str(tab->readAloudText.s + start, end - start));
    if (!TtsQueueUtf8(chunk) || !IsWindowTabValid(tab)) {
        return;
    }
    tab->readAloudQueuedEnd = end;
    dbgtts("queue-next %d..%d of %d\n", start, end, tab->readAloudText.len);
}

static void ReadAloudOnQueuedStarted(WindowTab* tab) {
    if (!tab) {
        return;
    }
    if (tab->readAloudQueuedEnd <= tab->readAloudChunkEnd) {
        tab->readAloudQueuedEnd = 0;
        return;
    }
    tab->readAloudChunkStart = tab->readAloudChunkEnd;
    tab->readAloudChunkEnd = tab->readAloudQueuedEnd;
    tab->readAloudQueuedEnd = 0;
    dbgtts("queued-now %d..%d of %d\n", tab->readAloudChunkStart, tab->readAloudChunkEnd, tab->readAloudText.len);
}

// a voice engine thread crashed and was ended: stop reading, forget that voice
static void ReadAloudOnEngineCrash() {
    if (!TtsTakeEngineCrash()) {
        return;
    }
    WindowTab* tab = GetReadAloudSourceTab();
    if (!HasNarration(gReadAloudSessionTab)) {
        ReadAloudPlaybackStop();
    }
    ReadAloudSaveVoicePref({});
#if defined(SUMATRA_NG)
    ReadAloudFreeVoiceCache();
#endif
    TtsSetVoiceById(StrL(""));
    if (tab && tab->win && !HasNarration(tab)) {
        ReadAloudShowNotif(tab, Tr("Read aloud voice crashed and was turned off"));
    }
}

// Promote a prefetched chunk and start the next prefetch.
void ReadAloudAfterTtsEvents() {
    ReadAloudOnEngineCrash();
    WindowTab* tab = GetReadAloudSourceTab();
    if (!tab) {
        return;
    }
    if (TtsDidStartQueued()) {
        ReadAloudOnQueuedStarted(tab);
    }
    if (TtsIsSpeaking()) {
        ReadAloudQueueNext(tab);
    }
}

bool ReadAloudHasMoreChunks(WindowTab* tab) {
    if (!tab || len(tab->readAloudText) == 0) {
        return false;
    }
    return tab->readAloudChunkEnd < tab->readAloudText.len;
}

// Drops the tab's session: text, position, highlight map, and it stops being
// the session tab. The one place that knows every per-tab read-aloud field,
// so finishing and resetting can't drift apart.
static void ClearTabReadAloudSession(WindowTab* tab) {
    ClearNarration(tab);
    str::Free(tab->readAloudText);
    tab->readAloudText = {};
    tab->readAloudResumePos = -1;
    tab->readAloudChunkStart = 0;
    tab->readAloudChunkEnd = 0;
    tab->readAloudQueuedEnd = 0;
    if (tab->readAloudHighlight) {
        ReadAloudHighlightFree(tab->readAloudHighlight);
        delete tab->readAloudHighlight;
        tab->readAloudHighlight = nullptr;
    }
    tab->readAloudHighlightBase = 0;
    tab->readAloudAutoScroll = false;
    tab->readAloudScope = 0;
    if (gReadAloudSessionTab == tab) {
        gReadAloudSessionTab = nullptr;
    }
}

void ReadAloudFinishSession(WindowTab* tab, MainWindow* win) {
    if (!tab) {
        return;
    }

    dbgtts("finish-session\n");
    if (tab->win) {
        ReadAloudHighlightTimerStop(tab->win);
        tab->win->RedrawCanvas();
        ReadAloudPlaybackBarHide(tab->win);
    }
    ClearTabReadAloudSession(tab);
    ReadAloudClearSourceTab();
    if (win) {
        ToolbarUpdateStateForWindow(win, true);
    }
}

SpeakChunkResult ReadAloudSpeakChunk(WindowTab* tab, Str errMsg) {
    if (!tab || len(tab->readAloudText) == 0) {
        return SpeakChunkResult::Failed;
    }

    int start = tab->readAloudChunkEnd;
    int textLen = tab->readAloudText.len;
    int end = ReadAloudFindChunkEnd(tab->readAloudText, start, kReadAloudMaxChunkLen);
    if (start >= end) {
        return SpeakChunkResult::Failed;
    }

    int chunkLen = end - start;
    TempStr chunk = str::DupTemp(Str(tab->readAloudText.s + start, (int)((size_t)chunkLen)));
    // the backend call pumps messages (COM's modal loop), so the user can close
    // the tab's window inside it; ~WindowTab already reset the session then
    bool ok = TtsSpeakUtf8(chunk);
    if (!IsWindowTabValid(tab)) {
        logf("tts: SpeakChunk: tab closed during speak\n");
        if (ok) {
            TtsStop();
        }
        return SpeakChunkResult::TabGone;
    }
    if (!ok) {
        logf("tts: SpeakChunk: TtsSpeakUtf8 failed\n");
        dbgtts("chunk speak failed %d..%d of %d\n", start, end, textLen);
        ReadAloudShowNotif(tab, errMsg);
        return SpeakChunkResult::Failed;
    }
    dbgtts("chunk %d..%d of %d mapBase=%d\n", start, end, textLen, tab->readAloudHighlightBase);

    tab->readAloudChunkStart = start;
    tab->readAloudChunkEnd = end;
    tab->readAloudQueuedEnd = 0;
    ReadAloudQueueNext(tab);
    if (!IsWindowTabValid(tab)) {
        logf("tts: SpeakChunk: tab closed during queue\n");
        TtsStop();
        return SpeakChunkResult::TabGone;
    }
    ToolbarUpdateStateForWindow(tab->win, true);
    tab->win->RedrawCanvas();
    return SpeakChunkResult::Ok;
}

// Read-aloud lifetime and commands
static void ReadAloudSetSourceTab(WindowTab* tab) {
    // reading moves to another tab: stop the old one as pause does, so it keeps
    // its position and its window's highlight timer stops
    if (gReadAloudSourceTab && gReadAloudSourceTab != tab) {
        ReadAloudStopRememberPos();
    }
    gReadAloudSourceTab = tab;
}

void ReadAloudClearSourceTab() {
    gReadAloudSourceTab = nullptr;
}

static void StopReadAloudIfSourceTab(WindowTab* tab) {
    if (!tab || gReadAloudSourceTab != tab) {
        return;
    }

    if (HasNarration(tab)) {
        ReadAloudStopRememberPos();
        return;
    }
    if (TtsIsSpeaking()) {
        TtsStop();
    }

    if (tab->win) {
        ReadAloudHighlightTimerStop(tab->win);
        tab->win->RedrawCanvas();
    }
    ReadAloudClearSourceTab();
}

// last-resort guard: whatever a close path forgets, a tab that is being
// destroyed can't be left pointed at by the read-aloud state
void ReadAloudForgetTab(WindowTab* tab) {
    if (!tab) {
        return;
    }
    if (gReadAloudSourceTab == tab) {
        TtsStop();
        gReadAloudSourceTab = nullptr;
    }
    ClearNarration(tab);
    if (gReadAloudSessionTab == tab) {
        gReadAloudSessionTab = nullptr;
    }
    for (MainWindow* win : gWindows) {
        ReadAloudPlaybackBarForgetTab(win, tab);
    }
}

void StopReadAloudIfSourceWindow(MainWindow* win) {
    if (!win || !gReadAloudSourceTab || gReadAloudSourceTab->win != win) {
        return;
    }
    // as for a tab: also stop the highlight timer, which a kept last window
    // would go on running
    StopReadAloudIfSourceTab(gReadAloudSourceTab);
}

// reset "Continue reading" state, called when its document goes away
void ResetReadAloudStateForTab(WindowTab* tab) {
    if (!tab) {
        return;
    }
    StopReadAloudIfSourceTab(tab);
    if (tab->win) {
        ReadAloudHighlightTimerStop(tab->win);
    }
    ClearTabReadAloudSession(tab);
    if (tab->win) {
        ReadAloudPlaybackBarHide(tab->win);
    }
}

// stop reading and remember where we stopped so that "Continue reading"
// can pick up from there
void ReadAloudStopRememberPos() {
#if OS_WIN
    WindowTab* narrationTab = gReadAloudSourceTab;
    if (narrationTab && HasNarration(narrationTab)) {
        NarrationAudioPause();
        ReadAloudClearSourceTab();
        ReadAloudHighlightTimerStop(narrationTab->win);
        ReadAloudPlaybackBarUpdateSession(narrationTab);
        narrationTab->win->RedrawCanvas();
        return;
    }
#endif
    // drain pending word-boundary events for an accurate position
    TtsProcessEvents();
    WindowTab* tab = gReadAloudSourceTab;
    if (tab && TtsIsSpeaking()) {
        int pos = TtsGetSpokenPosUtf8();
        int absPos = tab->readAloudHighlightBase + tab->readAloudChunkStart + (pos >= 0 ? pos : 0);
        int maxPos = tab->readAloudHighlightBase + tab->readAloudText.len;
        if (absPos >= 0 && absPos < maxPos) {
            tab->readAloudResumePos = absPos;
        }
    }
    TtsStop();
    ReadAloudClearSourceTab();
    if (tab && tab->win) {
        ReadAloudHighlightTimerStop(tab->win);
        tab->win->RedrawCanvas();
        ReadAloudPlaybackBarUpdateSession(tab);
    }
}

void ReadAloudPlaybackPauseOrResume() {
    WindowTab* tab = gReadAloudSessionTab;
    if (!tab) {
        tab = GetReadAloudSourceTab();
    }
    dbgtts("pause-or-resume speaking=%d session=%d source=%d canContinue=%d\n", (int)TtsIsSpeaking(), tab ? 1 : 0,
           GetReadAloudSourceTab() ? 1 : 0, tab ? (int)CanContinueReadAloud(tab) : 0);
    if (!tab || !tab->win) {
        return;
    }

    if (ReadAloudIsPlaying() && GetReadAloudSourceTab() == tab) {
        dbgtts("pause now\n");
        ReadAloudStopRememberPos();
        ToolbarUpdateStateForWindow(tab->win, true);
    } else if (CanContinueReadAloud(tab)) {
        dbgtts("resume now\n");
        ReadAloudContinueInTab(tab);
    }
}

// preset playback speeds offered in the Speed menu and cycled by the speed
// button on the playback bar
constexpr float kReadAloudSpeeds[] = {0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f, 2.25f, 2.5f, 2.75f, 3.0f, 3.25f, 3.5f};

// e.g. "1x", "0.75x", "1.5x"
TempStr ReadAloudSpeedLabelTemp(float speed) {
    int hundredths = (int)lroundf(speed * 100.0f);
    int whole = hundredths / 100;
    int frac = hundredths % 100;
    if (frac == 0) {
        return fmt("%dx", whole);
    }
    if (frac % 10 == 0) {
        return fmt("%d.%dx", whole, frac / 10);
    }
    return fmt("%d.%02dx", whole, frac);
}

int ReadAloudSpeedCount() {
    return dimofi(kReadAloudSpeeds);
}

int ReadAloudClosestSpeedIdx() {
    float curr = TtsGetSpeed();
    int idx = 0;
    float bestDist = -1;
    for (int i = 0; i < dimofi(kReadAloudSpeeds); i++) {
        float dist = kReadAloudSpeeds[i] - curr;
        if (dist < 0) {
            dist = -dist;
        }
        if (bestDist < 0 || dist < bestDist) {
            bestDist = dist;
            idx = i;
        }
    }
    return idx;
}

// idx into the speed list
void ReadAloudSetSpeedIdx(int idx) {
    ReadAloudSetSpeed(ReadAloudSpeedAt(idx));
}

void ReadAloudPlaybackStop() {
    dbgtts("stop-click\n");
    // always halt TTS, even if the session tab is already gone (issue #6053)
    TtsStop();
    WindowTab* tab = gReadAloudSessionTab;
    if (!tab) {
        tab = GetReadAloudSourceTab();
    }
    if (!tab) {
        ReadAloudClearSourceTab();
        for (MainWindow* w : gWindows) {
            ReadAloudPlaybackBarHide(w);
        }
        return;
    }
    ReadAloudFinishSession(tab, tab->win);
}

// remembers cleaned text on the tab and starts speaking it in TTS-sized chunks
static void ReadAloudStartText(WindowTab* tab, Str cleaned, ReadAloudHighlightMap* newMap, int highlightBase,
                               Str errMsg) {
    if (len(cleaned) == 0) {
        logf("tts: StartText: empty cleaned text\n");
        if (newMap) {
            ReadAloudHighlightFree(newMap);
        }
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    int cleanedLen = cleaned.len;
    int mapLen = newMap ? newMap->len : -1;
    dbgtts("StartText: cleanedLen=%d mapLen=%d highlightBase=%d\n", cleanedLen, mapLen, highlightBase);

    // stop the current utterance before the new map is installed, so the
    // highlight cannot move while the old audio is still playing (issue #6692)
    TtsStop();
    if (!IsWindowTabValid(tab)) {
        if (newMap) {
            ReadAloudHighlightFree(newMap);
        }
        return;
    }

#if OS_WIN
    if (gNarration) {
        int scope = tab->readAloudScope;
        ReadAloudFinishSession(gNarration->tab, nullptr);
        tab->readAloudScope = scope;
    }
#endif

    if (newMap) {
        if (!tab->readAloudHighlight) {
            tab->readAloudHighlight = new ReadAloudHighlightMap{};
        }
        ReadAloudHighlightFree(tab->readAloudHighlight);
        if (newMap->len > 0 && newMap->locs) {
            *tab->readAloudHighlight = *newMap;
            newMap->locs = nullptr;
            newMap->len = 0;
            newMap->cap = 0;
        } else {
            dbgtts("StartText: highlight map empty (len=%d locs=%p)\n", newMap->len, newMap->locs);
            ReadAloudHighlightFree(newMap);
        }
    } else if (highlightBase == 0 && tab->readAloudHighlight) {
        ReadAloudHighlightFree(tab->readAloudHighlight);
        delete tab->readAloudHighlight;
        tab->readAloudHighlight = nullptr;
    }

    str::ReplaceWithCopy(&tab->readAloudText, cleaned);
    tab->readAloudHighlightBase = highlightBase;
    tab->readAloudChunkStart = 0;
    tab->readAloudChunkEnd = 0;
    tab->readAloudQueuedEnd = 0;
    tab->readAloudResumePos = -1;
    tab->readAloudAutoScroll = true;
    gReadAloudSessionTab = tab;
    ReadAloudSetSourceTab(tab);
    ReadAloudHighlightTimerStart(tab->win);

    SpeakChunkResult res = ReadAloudSpeakChunk(tab, errMsg);
    if (res == SpeakChunkResult::TabGone) {
        return;
    }
    if (res == SpeakChunkResult::Failed) {
        ReadAloudFinishSession(tab, tab->win);
        return;
    }
    ReadAloudPlaybackBarUpdateSession(tab);
}

#if OS_WIN
static bool OpenNarrationClip(EpubNarrationSession& session, int index, Str failedAudio = {}) {
    Str oldAudio = session.clip >= 0 ? session.clips[session.clip].audio : Str{};
    for (int i = index; i < len(session.clips); i++) {
        const auto& clip = session.clips[i];
        if (str::Eq(clip.audio, failedAudio)) {
            continue;
        }
        if (!str::Eq(clip.audio, oldAudio)) {
            Str data = EngineMupdfNarrationAudio(session.tab->GetEngine(), clip.audio);
            bool opened = NarrationAudioOpen(data);
            str::Free(data);
            if (!opened) {
                failedAudio = clip.audio;
                oldAudio = {};
                continue;
            }
        }
        session.clip = i;
        NarrationAudioSeek(clip.begin);
        NarrationAudioResume();
        return true;
    }
    return false;
}

// page > 0: start at that page and y. nullptr: the top of the viewport.
struct NarrationOrigin {
    int page = 0;
    float y = 0;
    bool fromCursor = false;
    Point cursor{};
};

static bool StartNarration(WindowTab* tab, const NarrationOrigin* origin) {
    if (!gSettings->readAloudUseEpubNarration || !EngineMupdfIsEpub(tab->GetEngine())) {
        return false;
    }
    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return false;
    }
    auto* session = new EpubNarrationSession;
    session->tab = tab;
    EngineMupdfLoadNarration(dm->GetEngine(), session->arena, session->clips);
    if (len(session->clips) == 0) {
        delete session;
        return false;
    }
    ScrollState view = dm->GetScrollState();
    int page = view.page;
    float y = (float)view.y;
    if (origin && origin->page > 0) {
        page = origin->page;
        y = origin->y;
    }
    int clip = EngineMupdfFindNarration(dm->GetEngine(), session->clips, dm->LocationFromPageNo(page), y);
    if (clip < 0) {
        delete session;
        return false;
    }
    int scope = tab->readAloudScope;
    // the previous utterance is still audible until this returns; do it before
    // the new clip's highlight replaces the old one (issue #6692)
    TtsStop();
    if (!IsWindowTabValid(tab)) {
        delete session;
        return true;
    }
    if (gNarration) {
        ReadAloudFinishSession(gNarration->tab, nullptr);
    }
    bool opened = OpenNarrationClip(*session, clip);
    if (!IsWindowTabValid(tab)) {
        NarrationAudioClose();
        delete session;
        return true;
    }
    if (!opened) {
        delete session;
        tab->readAloudScope = scope;
        return false;
    }
    if (origin && origin->fromCursor) {
        session->fromCursor = true;
        session->cursor = origin->cursor;
    }
    if (GetReadAloudSourceTab()) {
        ReadAloudStopRememberPos();
    }
    ClearTabReadAloudSession(tab);
    tab->readAloudScope = scope;
    tab->readAloudAutoScroll = true;
    gNarration = session;
    gReadAloudSessionTab = tab;
    ReadAloudSetSourceTab(tab);
    NarrationAudioSetRate(gSettings->readAloudSpeed > 0 ? gSettings->readAloudSpeed : 1);
    ReadAloudHighlightTimerStart(tab->win);
    ReadAloudPlaybackBarUpdateSession(tab);
    ToolbarUpdateStateForWindow(tab->win, true);
    return true;
}

static void ShowNarrationClip(EpubNarrationSession& session) {
    WindowTab* tab = session.tab;
    DisplayModel* dm = tab->AsFixed();
    RectF target;
    auto* engine = dm->GetEngine();
    session.page = EngineMupdfNarrationPage(engine, session.clips[session.clip].target, target, session.highlight);
    session.shownClip = session.clip;
    session.layoutGen = engine->LayoutGeneration();
    if (!session.page.IsValid()) {
        return;
    }
    MainWindow* win = tab->win;
    int page = dm->PageNoFromLocation(session.page);
    // same as auto-scroll: don't move the page while a menu is tracking the click
    bool menuOpen = false;
#if OS_WIN && !defined(SUMATRA_NG)
    menuOpen = IsThreadInMenuMode();
#endif
    if (tab->readAloudAutoScroll && win->CurrentTab() == tab && page > 0 && !menuOpen) {
        win->readAloudScrollFromCode = true;
        if (!dm->PageVisible(page)) {
            dm->GoToPage(page, false);
        }
        RectF anchor(target.x, target.y, 1, 1);
        if (len(session.highlight) > 0 && session.highlight[0].loc == session.page) {
            anchor = session.highlight[0].rect;
        }
        if (dm->GetPageInfo(page)) {
            dm->ScrollScreenToRect(page, dm->CvtToScreen(page, anchor));
        }
        win->readAloudScrollFromCode = false;
    }
    win->RedrawCanvas();
}
#endif

static void ReadAloudStartFromViewportTop(WindowTab* tab, Str errMsg) {
    dbgtts("StartFromViewportTop\n");
    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        logf("tts: StartFromViewportTop: not a fixed-layout document\n");
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    int startPage = 0;
    int startGlyph = 0;
    if (!ReadAloudGetViewportStart(dm, &startPage, &startGlyph)) {
        logf("tts: StartFromViewportTop: GetViewportStart failed\n");
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    str::Builder cleaned;
    ReadAloudHighlightMap map{};
    if (!ReadAloudHighlightBuildFromDocument(dm, startPage, startGlyph, &map, cleaned)) {
        logf("tts: StartFromViewportTop: BuildFromDocument failed (page=%d glyph=%d)\n", startPage, startGlyph);
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    ReadAloudStartText(tab, ToStr(cleaned), &map, 0, errMsg);
}

static void ReadAloudStartFromSelection(WindowTab* tab, Str errMsg) {
    DisplayModel* dm = tab->AsFixed();
    if (!dm || dm->textSelection->result.len <= 0) {
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    str::Builder cleaned;
    ReadAloudHighlightMap map{};
    if (!ReadAloudHighlightBuildFromTextSelection(dm->textSelection, &map, cleaned)) {
        bool isTextOnlySelection = false;
        TempStr text = GetSelectedTextTemp(tab, StrL("\r\n"), isTextOnlySelection);
        TempStr cleanedStr = ReadAloudCleanTextTemp(text);
        ReadAloudStartText(tab, cleanedStr, nullptr, 0, errMsg);
        return;
    }

    ReadAloudStartText(tab, ToStr(cleaned), &map, 0, errMsg);
}

void ReadAloudInTab(WindowTab* tab) {
    if (!tab || !tab->win) {
        logf("tts: InTab: null tab or window\n");
        return;
    }

    if (!HasPermission(Perm::CopySelection)) {
        logf("tts: InTab: CopySelection permission denied\n");
        ReadAloudShowNotif(tab, Tr("This document doesn't allow copying text."));
        return;
    }

    bool isTextOnlySelection = false;
    TempStr text = GetSelectedTextTemp(tab, StrL("\r\n"), isTextOnlySelection);

    tab->readAloudScope = WindowTab::ReadAloudScopeSmart;
    if (len(text) > 0 && isTextOnlySelection) {
        dbgtts("InTab: using selection path (len=%d)\n", len(text));
        ReadAloudStartFromSelection(tab, Tr("No text available to read aloud"));
    } else {
        dbgtts("InTab: using viewport-top path (hasSelection=%d isTextOnly=%d)\n", len(text) > 0, isTextOnlySelection);
#if OS_WIN
        if (StartNarration(tab, nullptr)) {
            return;
        }
#endif
        ReadAloudStartFromViewportTop(tab, Tr("No text available to read aloud"));
    }
}

static void ReadAloudStartFromGlyph(WindowTab* tab, int startPage, int startGlyph, Str errMsg) {
    dbgtts("StartFromGlyph page=%d glyph=%d\n", startPage, startGlyph);
    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        logf("tts: StartFromGlyph: not a fixed-layout document\n");
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    str::Builder cleaned;
    ReadAloudHighlightMap map{};
    if (!ReadAloudHighlightBuildFromDocument(dm, startPage, startGlyph, &map, cleaned)) {
        logf("tts: StartFromGlyph: BuildFromDocument failed (page=%d glyph=%d)\n", startPage, startGlyph);
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    ReadAloudStartText(tab, ToStr(cleaned), &map, 0, errMsg);
}

static void ReadAloudStartFromCursor(WindowTab* tab, Point screenPt, Str errMsg) {
    dbgtts("StartFromCursor\n");
    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        logf("tts: StartFromCursor: not a fixed-layout document\n");
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    int startPage = 0;
    int startGlyph = 0;
    if (!ReadAloudGetCursorStart(dm, screenPt, &startPage, &startGlyph)) {
        logf("tts: StartFromCursor: GetCursorStart failed\n");
        ReadAloudShowNotif(tab, errMsg);
        return;
    }

    ReadAloudStartFromGlyph(tab, startPage, startGlyph, errMsg);
}

static bool StartNarrationFromScreen(WindowTab* tab, Point screenPt) {
#if OS_WIN
    NarrationOrigin origin;
    origin.fromCursor = true;
    origin.cursor = screenPt;
    DisplayModel* dm = tab->AsFixed();
    if (dm) {
        int page = dm->GetPageNoByPoint(screenPt);
        if (page > 0) {
            origin.page = page;
            origin.y = dm->CvtFromScreen(screenPt, page).y;
        }
    }
    return StartNarration(tab, &origin);
#else
    (void)tab;
    (void)screenPt;
    return false;
#endif
}

void ReadAloudFromCursorInTab(WindowTab* tab, Point screenPt) {
    if (!tab || !tab->win) {
        logf("tts: FromCursorInTab: null tab or window\n");
        return;
    }

    if (!HasPermission(Perm::CopySelection)) {
        logf("tts: FromCursorInTab: CopySelection permission denied\n");
        ReadAloudShowNotif(tab, Tr("This document doesn't allow copying text."));
        return;
    }

    tab->readAloudScope = WindowTab::ReadAloudScopeCursor;
    if (StartNarrationFromScreen(tab, screenPt)) {
        return;
    }
    ReadAloudStartFromCursor(tab, screenPt, Tr("No text available to read aloud"));
}

// the context-menu click, remembered as a glyph when the menu opened
static void ReadAloudFromContextCursor(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }
    if (!HasPermission(Perm::CopySelection)) {
        logf("tts: FromContextCursor: CopySelection permission denied\n");
        ReadAloudShowNotif(tab, Tr("This document doesn't allow copying text."));
        return;
    }

    MainWindow* win = tab->win;
    Str errMsg = Tr("No text available to read aloud");
    tab->readAloudScope = WindowTab::ReadAloudScopeCursor;
    // stop follow-scroll before building the new text; the menu has already
    // closed, so the timer would otherwise move the page during that work
    TtsStop();
    if (!IsWindowTabValid(tab)) {
        return;
    }
#if OS_WIN
    NarrationOrigin origin;
    origin.fromCursor = true;
    origin.cursor = win->contextMenuPt;
    if (win->contextMenuReadPage > 0) {
        origin.page = win->contextMenuReadPage;
        origin.y = win->contextMenuPagePt.y;
    }
    if (StartNarration(tab, &origin)) {
        return;
    }
#endif
    if (win->contextMenuReadPage > 0 && win->contextMenuReadGlyph >= 0) {
        ReadAloudStartFromGlyph(tab, win->contextMenuReadPage, win->contextMenuReadGlyph, errMsg);
        return;
    }
    ReadAloudStartFromCursor(tab, win->contextMenuPt, errMsg);
}

void ReadAloudFromViewportTopInTab(WindowTab* tab) {
    if (!tab || !tab->win) {
        logf("tts: FromViewportTopInTab: null tab or window\n");
        return;
    }

    if (!HasPermission(Perm::CopySelection)) {
        logf("tts: FromViewportTopInTab: CopySelection permission denied\n");
        ReadAloudShowNotif(tab, Tr("This document doesn't allow copying text."));
        return;
    }

    tab->readAloudScope = WindowTab::ReadAloudScopeViewport;
#if OS_WIN
    if (StartNarration(tab, nullptr)) {
        return;
    }
#endif
    ReadAloudStartFromViewportTop(tab, Tr("No text available to read aloud"));
}

void ReadAloudSelectionInTab(WindowTab* tab) {
    if (!tab || !tab->win) {
        return;
    }

    if (!HasPermission(Perm::CopySelection)) {
        logf("tts: SelectionInTab: CopySelection permission denied\n");
        ReadAloudShowNotif(tab, Tr("This document doesn't allow copying text."));
        return;
    }

    tab->readAloudScope = WindowTab::ReadAloudScopeSelection;
    ReadAloudStartFromSelection(tab, Tr("No text available to read aloud"));
}

// true if read aloud was paused and can be resumed in this tab
bool CanContinueReadAloud(WindowTab* tab) {
    if (HasNarration(tab)) {
        return GetReadAloudSourceTab() != tab;
    }
    if (!tab || len(tab->readAloudText) == 0) {
        return false;
    }
    int pos = tab->readAloudResumePos;
    int maxPos = tab->readAloudHighlightBase + tab->readAloudText.len;
    return pos >= 0 && pos < maxPos;
}

void ReadAloudContinueInTab(WindowTab* tab) {
    if (!CanContinueReadAloud(tab) || !tab->win) {
        return;
    }

    if (!HasPermission(Perm::CopySelection)) {
        logf("tts: ContinueInTab: CopySelection permission denied\n");
        ReadAloudShowNotif(tab, Tr("This document doesn't allow copying text."));
        return;
    }

#if OS_WIN
    if (HasNarration(tab)) {
        gReadAloudSessionTab = tab;
        tab->readAloudAutoScroll = true;
        gNarration->shownClip = -1;
        ReadAloudSetSourceTab(tab);
        NarrationAudioResume();
        ReadAloudHighlightTimerStart(tab->win);
        ReadAloudPlaybackBarUpdateSession(tab);
        ToolbarUpdateStateForWindow(tab->win, true);
        return;
    }
    if (gNarration) {
        ReadAloudFinishSession(gNarration->tab, nullptr);
    }
#endif
    int resumeInText = tab->readAloudResumePos - tab->readAloudHighlightBase;
    tab->readAloudChunkEnd = resumeInText;
    tab->readAloudChunkStart = resumeInText;
    tab->readAloudQueuedEnd = 0;
    tab->readAloudResumePos = -1;
    tab->readAloudAutoScroll = true;
    ReadAloudSetSourceTab(tab);
    ReadAloudHighlightTimerStart(tab->win);

    SpeakChunkResult res = ReadAloudSpeakChunk(tab, Tr("No text available to read aloud"));
    if (res == SpeakChunkResult::TabGone) {
        return;
    }
    if (res == SpeakChunkResult::Failed) {
        ReadAloudFinishSession(tab, tab->win);
        return;
    }
    ReadAloudPlaybackBarUpdateSession(tab);
}

WindowTab* GetReadAloudSourceTab() {
    return gReadAloudSourceTab;
}

bool ReadAloudNarrationTick(MainWindow* win) {
#if OS_WIN
    auto* session = gNarration;
    WindowTab* tab = GetReadAloudSourceTab();
    if (!tab || !HasNarration(tab) || tab->win != win) {
        return false;
    }
    double position = 0;
    NarrationAudioState state = NarrationAudioTick(position);
    if (state == NarrationAudioState::Loading) {
        return true;
    }
    const auto& clip = session->clips[session->clip];
    if (state == NarrationAudioState::Playing && (clip.end < 0 || position < clip.end)) {
        session->played = true;
        session->position = position;
        if (session->shownClip != session->clip || session->layoutGen != tab->GetEngine()->LayoutGeneration()) {
            ShowNarrationClip(*session);
            ReadAloudPlaybackBarTick(win);
        }
        return true;
    }

    int next = session->clip + 1;
    if (state == NarrationAudioState::Playing && next < len(session->clips)) {
        const auto& following = session->clips[next];
        constexpr double kAdjacentClipTolerance = 0.02;
        if (str::Eq(clip.audio, following.audio) && fabs(clip.end - following.begin) <= kAdjacentClipTolerance) {
            session->clip = next;
            return true;
        }
    }
    Str failed = state == NarrationAudioState::Failed ? clip.audio : Str{};
    if (OpenNarrationClip(*session, next, failed)) {
        return true;
    }
    bool fallback = !session->played;
    bool fromCursor = session->fromCursor;
    Point cursor = session->cursor;
    int scope = tab->readAloudScope;
    ReadAloudFinishSession(tab, win);
    if (fallback) {
        tab->readAloudScope = scope;
        if (fromCursor) {
            ReadAloudStartFromCursor(tab, cursor, Tr("No text available to read aloud"));
        } else {
            ReadAloudStartFromViewportTop(tab, Tr("No text available to read aloud"));
        }
    }
    return true;
#else
    (void)win;
    return false;
#endif
}

TempStr ReadAloudNarrationStateTemp() {
#if OS_WIN
    if (gNarration) {
        const auto& session = *gNarration;
        return fmt("narration=%d clip=%d positionMs=%d chapter=%d rects=%d\n", len(session.clips), session.shownClip,
                   (int)(session.position * 1000), session.page.chapter, len(session.highlight));
    }
#endif
    return StrL("narration=0\n");
}

float ReadAloudSpeedAt(int idx) {
    int n = dimofi(kReadAloudSpeeds);
    idx = ClampI(idx, 0, n - 1);
    return kReadAloudSpeeds[idx];
}

void ReadAloudShowNotif(WindowTab* tab, Str msg) {
    NotificationCreateArgs args;
    args.win = tab->win;
    args.msg = msg;
    args.timeoutMs = 2000;
    ShowNotification(args);
}

void ReadAloudUpdateAutoScroll(MainWindow* win) {
    if (!win || !TtsIsSpeaking()) {
        return;
    }
#if OS_WIN && !defined(SUMATRA_NG)
    // the context menu runs a nested loop, and this timer still fires in it.
    // scrolling here moves the page under the click (issue #6692)
    if (IsThreadInMenuMode()) {
        return;
    }
#endif
    // a link is pressed and opens on button up: scrolling would move it from
    // under the pointer (and MoveDocBy refuses to)
    if (win->linkOnLastButtonDown) {
        return;
    }

    WindowTab* tab = GetReadAloudSourceTab();
    if (!tab || tab->win != win || !tab->readAloudAutoScroll) {
        return;
    }

    DisplayModel* dm = tab->AsFixed();
    if (!dm) {
        return;
    }

    // In non-continuous modes (single page, facing, book view) the spoken word
    // can be on a page that isn't laid out, and scrolling cannot reach it, so
    // turn to that page first. The scrolling below still runs: zoomed in, the
    // word can be off screen on a page that is itself visible.
    if (!IsContinuous(dm->GetDisplayMode())) {
        int pageNo = 0;
        int pageCount = 0;
        if (ReadAloudGetProgressPage(tab, &pageNo, &pageCount) && !dm->PageVisible(pageNo)) {
            win->readAloudScrollFromCode = true;
            dm->GoToPage(pageNo, false);
            win->readAloudScrollFromCode = false;
        }
    }

    Rect wordRect;
    if (!ReadAloudGetCurrentWordScreenRect(win, &wordRect)) {
        return;
    }

    int margin = DpiScale(48);
    if (ReadAloudIsWordRectFullyVisibleInViewport(win, wordRect, margin)) {
        return;
    }

    Rect canvas = win->canvasRc;

    int dx = 0;
    int dy = 0;
    if (wordRect.y < margin) {
        dy = wordRect.y - margin;
    } else if (wordRect.y + wordRect.dy > canvas.dy - margin) {
        dy = wordRect.y + wordRect.dy - (canvas.dy - margin);
    }
    if (wordRect.x < margin) {
        dx = wordRect.x - margin;
    } else if (wordRect.x + wordRect.dx > canvas.dx - margin) {
        dx = wordRect.x + wordRect.dx - (canvas.dx - margin);
    }

    if (dx == 0 && dy == 0) {
        return;
    }

    int maxStep = std::max(canvas.dy / 4, DpiScale(120));
    dx = ClampI(dx, -maxStep, maxStep);
    dy = ClampI(dy, -maxStep, maxStep);

    win->readAloudScrollFromCode = true;
    win->MoveDocBy(dx, dy);
    win->readAloudScrollFromCode = false;
}

void ReadAloudPlaybackBarUpdateSession(WindowTab* tab) {
    if (!tab) {
        // no read-aloud source any more (callers pass GetReadAloudSourceTab()),
        // so no bar should be up. Hiding also drops the tab each bar points at,
        // which is about to be deleted on the tab-close path
        for (MainWindow* win : gWindows) {
            ReadAloudPlaybackBarHide(win);
        }
        return;
    }
    if (!tab->win || (!HasNarration(tab) && len(tab->readAloudText) == 0)) {
        ReadAloudPlaybackBarHide(tab->win);
        return;
    }

    ReadAloudPlaybackBar* bar = ReadAloudPlaybackBarEnsure(tab->win);
    if (!bar) {
        return;
    }
    ReadAloudBarSetSession(bar, tab);

    // hide bars on other windows
    for (MainWindow* win : gWindows) {
        if (win != tab->win && ReadAloudBarIsShown(win)) {
            ReadAloudPlaybackBarHide(win);
        }
    }
}

// Voice selection menu
TempStr TtsLangIdToLocaleNameTemp(Str lang) {
    if (len(lang) == 0) {
        return str::DupTemp(StrL("unknown"));
    }

    // SAPI voices report a hex language id like "409"
    if (str::ContainsChar(lang, '-')) {
        return str::DupTemp(lang);
    }

#if OS_WIN
    char* langZ = CStrTemp(lang);
    char* end = nullptr;
    unsigned long langId = strtoul(langZ, &end, 16);
    if (end == langZ || langId == 0) {
        return str::DupTemp(lang);
    }

    WCHAR localeName[LOCALE_NAME_MAX_LENGTH] = {};
    int n = LCIDToLocaleName((LCID)langId, localeName, dimof(localeName), 0);
    if (n <= 0) {
        return str::DupTemp(lang);
    }

    return ToUtf8Temp(localeName);
#else
    return str::DupTemp(lang);
#endif
}

void HandleReadAloudMenuSelection(MainWindow* win, int selected) {
    if (!win || selected == 0) {
        return;
    }

    WindowTab* currTab = win->CurrentTab();

    if (selected == CmdTtsMenuPauseReading) {
        ReadAloudStopRememberPos();
        ToolbarUpdateStateForWindow(win, true);
    } else if (selected == CmdTtsMenuStopReading) {
        ReadAloudPlaybackStop();
    } else if (selected == CmdTtsMenuReadCurrentPage) {
        if (currTab) {
            if (TtsIsSpeaking()) {
                TtsStop();
            }
            ReadAloudFromViewportTopInTab(currTab);
        }
    } else if (selected == CmdTtsMenuReadFromCursor) {
        if (currTab && win->contextMenuPtValid) {
            ReadAloudFromContextCursor(currTab);
        }
    } else if (selected == CmdTtsMenuContinueReading) {
        if (TtsIsSpeaking()) {
            TtsStop();
        }
        ReadAloudContinueInTab(currTab);
    } else if (selected == CmdTtsMenuReadSelection) {
        if (TtsIsSpeaking()) {
            TtsStop();
        }
        ReadAloudSelectionInTab(currTab);
    } else if (selected == CmdTtsVoiceDefault) {
        if (TtsSetVoiceById(StrL(""))) {
            ReadAloudSaveVoicePref(StrL(""));
        }
    } else if (selected >= CmdTtsVoiceFirst && selected <= CmdTtsVoiceLast) {
        TempStr voiceId = ReadAloudVoiceIdTemp(selected - CmdTtsVoiceFirst);
        if (len(voiceId) > 0 && TtsSetVoiceById(voiceId)) {
            ReadAloudSaveVoicePref(voiceId);
        }
    } else if (selected >= CmdTtsSpeedFirst && selected <= CmdTtsSpeedLast) {
        int speedIndex = selected - CmdTtsSpeedFirst;
        if (speedIndex >= 0 && speedIndex < ReadAloudSpeedCount()) {
            ReadAloudSetSpeed(ReadAloudSpeedAt(speedIndex));
        }
    }
    win->RedrawCanvas();
}

bool HandleReadAloudMenuCommand(MainWindow* win, int cmdId) {
    if (cmdId == CmdTtsVoiceDefault || (cmdId >= CmdTtsMenuReadCurrentPage && cmdId <= CmdTtsMenuStopReading) ||
        (cmdId >= CmdTtsVoiceFirst && cmdId <= CmdTtsVoiceLast) ||
        (cmdId >= CmdTtsSpeedFirst && cmdId <= CmdTtsSpeedLast)) {
        HandleReadAloudMenuSelection(win, cmdId);
        return true;
    }
    return false;
}

// handles kWmTtsEvent posted by the tts backend
void ReadAloudOnTtsEvent(MainWindow* win) {
    // TtsStop posts the end of the old utterance. Starting the next chunk
    // from that event speaks the old text under the new highlight.
    if (TtsSuppressIdle()) {
        TtsProcessEvents();
        return;
    }
    TtsProcessEvents();
    ReadAloudAfterTtsEvents();

    WindowTab* tab = gReadAloudSourceTab;
    if (HasNarration(tab)) {
        return;
    }

    if (TtsIsSpeaking() && tab && tab->win) {
        tab->win->RedrawCanvas();
        // Tick, not UpdateSession: relayout rebuilds virt tops and
        // clears pressed, so Pause/Stop/Speed mouse-up is lost (issue #6106)
        dbgtts("event speaking pos=%d\n", TtsGetSpokenPosUtf8());
        ReadAloudPlaybackBarTick(tab->win);
    }

    // also gets here for word boundary events while still speaking;
    // only the end of speech needs handling
    if (TtsIsSpeaking() || !tab) {
        return;
    }
    dbgtts("event idle hasMore=%d chunkEnd=%d textLen=%d\n", (int)ReadAloudHasMoreChunks(tab), tab->readAloudChunkEnd,
           tab->readAloudText.len);
    if (ReadAloudHasMoreChunks(tab)) {
        SpeakChunkResult res = ReadAloudSpeakChunk(tab, Tr("No text available to read aloud"));
        if (res != SpeakChunkResult::Failed) {
            return;
        }
    }
    ReadAloudFinishSession(tab, win);
}

bool ApplyReadAloudVoiceFromSettings() {
    if (!gSettings) {
        return false;
    }

    float speed = gSettings->readAloudSpeed;
    TtsSetSpeed(speed > 0 ? speed : 1.0f);

    Str voiceId = gSettings->readAloudVoiceId;
    if (len(voiceId) == 0) {
        // the default voice needs no reset while no engine exists; creating
        // one costs ~30 ms of startup
        if (TtsIsInitialized()) {
            TtsSetVoiceById(StrL(""));
        }
        return false;
    }

    if (!TtsSetVoiceById(voiceId)) {
        logf("ApplyReadAloudVoiceFromSettings: voice '%s' not available, using system default\n", voiceId);
        str::ReplaceWithCopy(&gSettings->readAloudVoiceId, Str{});
        TtsSetVoiceById(StrL(""));
        return true;
    }
    return false;
}

static Str TtsVoiceLangForSort(const TtsVoiceInfo& voice) {
    return len(voice.lang) == 0 ? StrL("ffff") : voice.lang;
}

static bool TtsVoiceLess(const TtsVoiceInfo& a, const TtsVoiceInfo& b) {
    int langCmp = str::CmpI(TtsVoiceLangForSort(a), TtsVoiceLangForSort(b));
    if (langCmp != 0) {
        return langCmp < 0;
    }
    return str::CmpI(a.name ? a.name : StrL(""), b.name ? b.name : StrL("")) < 0;
}

void TtsFreeVoices(Vec<TtsVoiceInfo>& voices) {
    for (TtsVoiceInfo& voice : voices) {
        str::Free(voice.id);
        str::Free(voice.name);
        str::Free(voice.lang);
    }
    VecReset(voices);
}

void TtsSortVoicesByLanguage(Vec<TtsVoiceInfo>& voices) {
    for (int i = 1; i < len(voices); i++) {
        TtsVoiceInfo value = voices[i];
        int j = i - 1;
        while (j >= 0 && TtsVoiceLess(value, voices[j])) {
            voices[j + 1] = voices[j];
            j--;
        }
        voices[j + 1] = value;
    }
}
