/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

class EngineBase;
struct DisplayModel;
#if !defined(SUMATRA_NG)
struct Gfx;
#endif
struct MainWindow;
struct WindowTab;
struct TextSelection;
struct ReadAloudPlaybackBar;
#if defined(SUMATRA_NG)
struct MenuModel;
namespace gpui {
struct Ctx;
struct El;
struct PaintCtx;
} // namespace gpui
#endif

// --- text-to-speech backend (WinRT speech synthesis, SAPI 5 fallback) ---

struct TtsVoiceInfo {
    Str id;
    Str name;
    Str lang;
};

bool TtsIsAvailable();
bool TtsSpeakUtf8(Str text);
bool TtsQueueUtf8(Str text);
bool TtsDidStartQueued();

// reads and clears a flag
inline bool TtsTakeFlag(bool* flag) {
    bool v = *flag;
    *flag = false;
    return v;
}
void TtsStop();
void TtsRelease();

// true from TtsStop until the next utterance is actually speaking. A stop can
// deliver the end event late; that must not start another chunk of the old text.
#if OS_WIN
bool TtsSuppressIdle();
#else
inline bool TtsSuppressIdle() {
    return false;
}
#endif

bool TtsIsSpeaking();
bool ReadAloudIsPlaying();
bool ReadAloudNarrationTick(MainWindow*);
bool ReadAloudNarrationRects(MainWindow*, Vec<Rect>&);
void ReadAloudSetNarrationRate(float speed);

#if OS_WIN
enum class NarrationAudioState {
    Loading,
    Playing,
    Ended,
    Failed
};
bool NarrationAudioOpen(Str data);
void NarrationAudioClose();
void NarrationAudioSeek(double seconds);
void NarrationAudioPause();
void NarrationAudioResume();
void NarrationAudioSetRate(float speed);
NarrationAudioState NarrationAudioTick(double& position);
#endif

int TtsGetSpokenPosUtf8();

#if !defined(SUMATRA_NG) || OS_WIN
void TtsSetNotifyWindow(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
#endif
void TtsProcessEvents();

Vec<TtsVoiceInfo> TtsGetVoices();
void TtsFreeVoices(Vec<TtsVoiceInfo>& voices);
void TtsSortVoicesByLanguage(Vec<TtsVoiceInfo>& voices);

bool TtsSetVoiceById(Str voiceId);
bool TtsIsInitialized();
Str TtsGetVoiceId();

void TtsSetSpeed(float speed);
float TtsGetSpeed();

bool TtsOnEngineCrash(void* faultAddr);
bool TtsTakeEngineCrash();
bool TtsEngineCrashed();
bool TtsTestEngineCrash();
void TtsTestPumpOnNextSpeak();
bool ApplyReadAloudVoiceFromSettings();
#if defined(SUMATRA_NG)
void ReadAloudFreeVoiceCache();
#endif

// --- highlight of the words being spoken ---

#if !defined(SUMATRA_NG)
constexpr int kReadAloudHighlightTimerID = 8;
#endif
constexpr int kReadAloudHighlightDelayInMs = 80;

// pageLoc, not a flat pageNo: flat numbers shift when chapters re-lay out
struct ReadAloudByteLoc {
    Location pageLoc;
    int x = 0;
    int y = 0;
    int dx = 0;
    int dy = 0;
};

struct ReadAloudHighlightMap {
    int len = 0;
    int cap = 0;
    ReadAloudByteLoc* locs = nullptr;
};

void ReadAloudHighlightFree(ReadAloudHighlightMap* map);

TempStr ReadAloudCleanTextTemp(Str text);

bool ReadAloudHighlightBuildFromTextSelection(TextSelection* ts, ReadAloudHighlightMap* map, str::Builder& cleanedOut);

bool ReadAloudGetViewportStart(DisplayModel* dm, int* startPageOut, int* startGlyphOut);

bool ReadAloudCanReadFromCursor(DisplayModel* dm, Point screenPt);

bool ReadAloudGetCursorStart(DisplayModel* dm, Point screenPt, int* startPageOut, int* startGlyphOut);

bool ReadAloudHighlightBuildFromDocument(DisplayModel* dm, int startPage, int startGlyph, ReadAloudHighlightMap* map,
                                         str::Builder& cleanedOut);

void ReadAloudHighlightTimerStart(MainWindow* win);
void ReadAloudHighlightTimerStop(MainWindow* win);
#if defined(SUMATRA_NG)
void ReadAloudTick(MainWindow* win, int elapsedMs);
#endif

void ReadAloudOnUserViewChanged(MainWindow* win);
void ReadAloudUpdateAutoScroll(MainWindow* win);

bool ReadAloudGetProgressPage(WindowTab* tab, int* pageOut, int* pageCountOut);

#if defined(SUMATRA_NG)
void PaintReadAloudHighlight(MainWindow* win, gpui::PaintCtx* ctx);
#else
void PaintReadAloudHighlight(MainWindow* win, Gfx* gfx);
#endif

bool ReadAloudSentenceRange(Str text, int pos, int* startOut, int* endOut);

bool IsReadAloudLowerAscii(char c);
bool IsReadAloudLineBreak(char c);
bool IsReadAloudHorizontalSpace(char c);

// Used by Read Mode even in builds without a speech engine.
inline bool IsReadAloudSentPunct(int c) {
    return c == '.' || c == '!' || c == '?' || c == 0x3002 || c == 0xFF01 || c == 0xFF1F || c == 0x2026;
}

inline bool IsReadAloudCloser(int c) {
    return c == '"' || c == '\'' || c == ')' || c == ']' || c == '}' || c == 0x2019 || c == 0x201D || c == 0x00BB;
}

// Byte after punctuation (and closers / spaces). 0 if this looks like "e.g. the".
inline int ReadAloudAfterSentEnd(Str text, int afterPunct) {
    int after = afterPunct;
    while (after < text.len) {
        int t = after;
        int d = Utf8CodepointNext(text, t);
        if (!IsReadAloudCloser(d)) {
            break;
        }
        after = t;
    }
    while (after < text.len) {
        int t = after;
        int d = Utf8CodepointNext(text, t);
        if (d != ' ' && d != '\t') {
            break;
        }
        after = t;
    }
    if (after < text.len) {
        int t = after;
        int d = Utf8CodepointNext(text, t);
        if (d >= 'a' && d <= 'z') {
            return 0;
        }
    }
    return after;
}

int ReadAloudWordEndUtf8(Str text, int pos);
bool ReadAloudByteLocHasRect(const ReadAloudByteLoc& loc);
Rect ReadAloudByteLocToRect(const ReadAloudByteLoc& loc);
void ReadAloudClampVisual(ReadAloudHighlightMap* map, int wordStartAbs, int wordEndAbs, int* startAbs, int* endAbs);

// glyphs underlined as one stroke: a line of horizontal text or a column of
// vertical text, in page coordinates
struct ReadAloudRun {
    Location pageLoc;
    RectF bbox;
    bool vertical = false;
};

void ReadAloudCollectRuns(ReadAloudHighlightMap* map, int startAbs, int endAbs, Vec<ReadAloudRun>& out);
void ReadAloudAppendUnderlines(DisplayModel* dm, Rect canvasRc, ReadAloudHighlightMap* map, int startAbs, int endAbs,
                               int minThick, int thickDiv, Vec<Rect>& out);

// --- playback bar shown over the canvas while reading ---

void ReadAloudPlaybackBarUpdateSession(WindowTab* tab);
void ReadAloudPlaybackBarHide(MainWindow* win);
void ReadAloudPlaybackBarForgetTab(MainWindow* win, WindowTab* tab);
#if !defined(SUMATRA_NG)
void ReadAloudPlaybackBarRelayout(HWND hwndCanvas);
void ReadAloudLanguageChanged(MainWindow* win);
#endif
void ReadAloudPlaybackBarTick(MainWindow* win);

void ReadAloudPlaybackPauseOrResume();
void ReadAloudPlaybackStop();
void ReadAloudPlaybackBarDestroy(MainWindow* win);
TempStr ReadAloudPlaybackBarStateTemp(int* exitCodeOut);
TempStr ReadAloudNarrationStateTemp();
#if defined(SUMATRA_NG)
TempStr ReadAloudPlaybackBarTestTemp(Str action, int* exitCodeOut);
gpui::El* ReadAloudPlaybackBarBuild(MainWindow* win, gpui::Ctx* cx);
#endif

// --- read-aloud session: what to read, chunking, menus ---

#if !defined(SUMATRA_NG) || OS_WIN
// posted by the tts backend, handled by the native window
constexpr UINT kWmTtsEvent = WM_APP + 0x421;
#endif

constexpr int CmdTtsVoiceDefault = 0x7100;
constexpr int CmdTtsVoiceFirst = 0x7101;
constexpr int CmdTtsVoiceLast = 0x71ff;
constexpr int CmdTtsMenuReadCurrentPage = 0x7200;
constexpr int CmdTtsMenuContinueReading = 0x7201;
constexpr int CmdTtsMenuReadSelection = 0x7202;
constexpr int CmdTtsMenuPauseReading = 0x7203;
constexpr int CmdTtsMenuReadFromCursor = 0x7204;
constexpr int CmdTtsMenuStopReading = 0x7205;
constexpr int CmdTtsSpeedFirst = 0x7300;
constexpr int CmdTtsSpeedLast = 0x730f;

WindowTab* GetReadAloudSourceTab();
void ReadAloudForgetTab(WindowTab*);
void ReadAloudAfterTtsEvents();
bool CanContinueReadAloud(WindowTab* tab);

void ReadAloudInTab(WindowTab* tab);
void ReadAloudContinueInTab(WindowTab* tab);
void ReadAloudSelectionInTab(WindowTab* tab);
void ReadAloudFromViewportTopInTab(WindowTab* tab);
void ReadAloudFromCursorInTab(WindowTab* tab, Point screenPt);
void ReadAloudStopRememberPos();
void ResetReadAloudStateForTab(WindowTab* tab);
void StopReadAloudIfSourceWindow(MainWindow* win);

// handles kWmTtsEvent: advances the session, refreshes highlight and playback bar
void ReadAloudOnTtsEvent(MainWindow* win);

TempStr ReadAloudSpeedLabelTemp(float speed);
int ReadAloudSpeedCount();
float ReadAloudSpeedAt(int idx);
int ReadAloudClosestSpeedIdx();
void ReadAloudSetSpeedIdx(int idx);

#if defined(SUMATRA_NG)
void RebuildReadAloudMenu(MainWindow* win, MenuModel* menu, bool includeCursorItem = false,
                          bool canReadFromCursor = false);
bool ReadAloudLoadVoices();
#else
void RebuildReadAloudMenu(MainWindow* win, HMENU menu, bool includeCursorItem = false, bool canReadFromCursor = false);
#endif
bool HandleReadAloudMenuCommand(MainWindow* win, int cmdId);
#if !defined(SUMATRA_NG)
void SetReadAloudAppSubmenu(HMENU menu);
HMENU GetReadAloudAppSubmenu();
void SetReadAloudContextSubmenu(HMENU menu);
bool IsReadAloudContextSubmenu(HMENU menu);
HMENU GetReadAloudContextSubmenu();
void ShowTtsVoiceMenu(MainWindow* win, Rect buttonScreen);
#endif

// --- shared by ReadAloudSession.cpp and each app's ReadAloud.cpp ---

enum class SpeakChunkResult {
    Ok,
    Failed,
    TabGone,
};

extern int gReadAloudPaintLogState;
extern WindowTab* gReadAloudSourceTab;

void ReadAloudPaintLogOnce(int code, Str fmt);
bool ReadAloudGetCurrentWordAbsRange(WindowTab* tab, int* startAbsOut, int* endAbsOut);
bool ReadAloudGetSentenceAbsRange(WindowTab* tab, int wordStartAbs, int wordEndAbs, int* startAbsOut, int* endAbsOut);
bool ReadAloudGetCurrentWordScreenRect(MainWindow* win, Rect* rectOut);
bool ReadAloudIsWordRectFullyVisibleInViewport(MainWindow* win, const Rect& wordRect, int margin);
TempStr ReadAloudPlaybackBarTextTemp(WindowTab* tab);
void ReadAloudSaveVoicePref(Str voiceId);
bool ReadAloudHasMoreChunks(WindowTab* tab);
void ReadAloudFinishSession(WindowTab* tab, MainWindow* win);
SpeakChunkResult ReadAloudSpeakChunk(WindowTab* tab, Str errMsg);
void ReadAloudClearSourceTab();

void ReadAloudShowNotif(WindowTab* tab, Str msg);

// implemented by each app
void ReadAloudSetSpeed(float speed);

TempStr TtsLangIdToLocaleNameTemp(Str lang);
void HandleReadAloudMenuSelection(MainWindow* win, int selected);
ReadAloudPlaybackBar* ReadAloudPlaybackBarEnsure(MainWindow* win);
void ReadAloudBarSetSession(ReadAloudPlaybackBar* bar, WindowTab* tab);
bool ReadAloudBarIsShown(MainWindow* win);
TempStr ReadAloudVoiceIdTemp(int voiceIndex);
