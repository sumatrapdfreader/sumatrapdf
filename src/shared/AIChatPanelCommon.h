/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// --- shared by AIChatPanelCommon.cpp and each app's AIChatPanel.cpp ---

bool AIChatPathIs(Str path, Str name);
AIChatProvider* CurrentProvider(MainWindow* win);
AIChatTabState* GetTabState(WindowTab* tab, int providerId);
Str kAIChatPendingSessionId();
Str BgColorForProvider(AIChatProvider* p);
void WebViewAppendText(MainWindow* win, Str text);
void WebViewAddUser(MainWindow* win, Str text);
void WebViewAddTool(MainWindow* win, Str text);
void WebViewAddError(MainWindow* win, Str text);
void WebViewFlushBlock(MainWindow* win);
void WebViewClearChat(MainWindow* win);
void WebViewShowUnsupportedFileType(MainWindow* win);
bool IsAIChatLink(Str href);
void OpenAIChatLink(MainWindow* win, Str href);
WindowTab* FindAIChatUpdateTab(MainWindow* win, int pid, int turnId);
int AIChatNewTurnId();

// implemented by each app
void WebViewEval(MainWindow* win, Str js, bool record = true);
void UpdateAIChatPanelForCurrentTab(MainWindow* win);
bool RunAIChatSync(AIChatBackend backend, Str filePath, Str message, Str& outText, Str& outErr);

// post an update to be applied on the UI thread (implemented in AIChatPanel.cpp)
// When set (only during a headless RunAIChatSync), provider updates are
// collected here instead of being posted to a webview: there's no window, and
// the message loop isn't pumping while the test blocks on the pipe.
struct AIChatCaptureSink {
    str::Builder text;
    str::Builder err;
    bool finished = false;
};

enum class AIChatScanMode {
    Populate,
    AutoSelect, // also pick the most recent session if the tab has none
};

void ScanAIChatSessions(MainWindow* win, AIChatScanMode mode);
Str AIChatSessionIdAt(MainWindow* win, int sel);
Str AIChatInputHint(bool supported, bool working);
void StopAIChat(MainWindow* win);

// implemented by each app
void AIChatSetSessionItems(MainWindow* win, StrVec& items, int sel);
MainWindow* AIChatUpdateWindow(HWND hwndFrame, MainWindow* win);
bool AIChatPanelShown(MainWindow* win);
void AIChatUpdateApplied(MainWindow* win);
void OnAIChatFinished(MainWindow* win, AIChatProvider* p, AIChatTabState* st, bool isActiveTab);

// --- Splitter ---
constexpr int kAIChatMinDx = 150;
