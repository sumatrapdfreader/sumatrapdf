/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

namespace gpui {
struct Ctx;
struct El;
} // namespace gpui

struct MainWindow;
struct PlatformFont;
struct WindowTab;
struct AIChatTabState;
struct WebViewResourceResult;

struct AIChatSessionInfo {
    Str sessionId;
    Str display;
    Str project;
    i64 timestamp;
};

class AIChatJsonlReader : NonCopyable {
    Str data;
    Str rest;

  public:
    explicit AIChatJsonlReader(Str path);
    ~AIChatJsonlReader();
    bool Next(Str& line);
    bool IsEmpty() const { return len(data) == 0; }
};

struct AIChatLogger {
    Mutex* mutex;
    Str logFileName;
    Str logTag;
};

struct AIChatNotInstalledDialogArgs {
    Str windowTitle;
    Str mainInstruction;
    Str docUri;
};

struct AIChatProcessLaunchResult {
    bool ok = false;
    void* hProcess = nullptr;
    void* hReadPipe = nullptr;
    u32 processId = 0;
};

// updates flowing from a provider (reader thread or history parsing)
// to the chat UI
enum class AIChatUpdateType {
    Progress,
    Text,
    Tool,
    Error,
    Flush,
    SessionId,
    // the CLI no longer has the session being resumed: forget it so the next
    // message starts a new one instead of failing the same way forever
    SessionLost,
    Finished,
};

// context for parsing a provider's stdout stream on the reader thread
struct AIChatStreamCtx {
    HWND hwndFrame = nullptr;
    MainWindow* win = nullptr;
    int providerId = 0;
    Str sessionId;  // owned; the session the output belongs to
    int turnId = 0; // AIChatTabState::turnId of the turn this streams
    // a one-shot request collects its output here instead of the chat panel
    struct AIChatCaptureSink* capture = nullptr;
};

void AIChatPostUpdate(AIChatStreamCtx* ctx, AIChatUpdateType type, Str text);
void AIChatStreamSetSessionId(AIChatStreamCtx* ctx, Str sessionId);
// the session being resumed is gone: show err and start over with the next message
void AIChatPostSessionLost(AIChatStreamCtx* ctx, Str err);
// an Antigravity transcript as "U\t", "A\t", "T\t" (tool) and "E\t" (error) entries
void AIChatParseAgyTranscript(Str data, StrVec& out);
// the error a Claude Code stream-json "result" line reports, empty on success
TempStr ClaudeResultErrorTemp(Str line);

// everything needed to build a provider's command line
struct AIChatCmdArgs {
    Str exePath;
    Str model;
    Str sessionId;
    Str filePath; // document the user is reading
    Str dir;      // cwd for the process
    // Raw user input (not pre-escaped). Providers must pass it through
    // QuoteCmdLineArgTemp when embedding it in a CreateProcessW command line.
    Str escapedInput;
    int option = 0;    // effort / sandbox index
    bool flag = false; // skip permissions / always approve / skip sandbox
    bool isNewSession = false;
};

// a chat CLI backend (Claude Code, Grok Build, OpenAI Codex); the panel UI
// in AIChatPanel.cpp is shared, providers supply everything backend-specific
struct AIChatProvider {
    AIChatBackend backend = AIChatBackend::None;
    AIChatLogger* logger = nullptr;
    Str name;    // "Claude Code", used in user-visible messages
    Str exeName; // "claude", used in error messages
    Str virtualHost;
    Str webViewDataDirPrefix;         // e.g. "ClaudeWebView"
    Str docUri;                       // documentation anchor for the not-installed dialog
    Str defaultModel;                 // fallback when the saved model isn't in the list
    const Str* optionItems = nullptr; // items of the effort / sandbox combo
    int optionCount = 0;
    int optionDefault = 1;
    Str checkboxLabel; // "Skip Permissions" / "Always Approve" / "Bypass sandbox and approvals"
    // session id is generated before launching the process (Claude);
    // otherwise the provider reports it mid-stream via AIChatStreamSetSessionId
    bool generatesSessionId = false;
    // the provider signals completion before the process exits, so the
    // process is terminated on Finished instead of waited for
    bool terminateOnFinish = false;

    virtual ~AIChatProvider() = default;

    virtual TempStr TitleTemp() = 0;                   // translated "Claude chat"
    virtual TempStr NotInstalledInstructionTemp() = 0; // translated dialog text
    virtual TempStr FindExecutableTemp() = 0;
    // built-in models plus extras from settings
    virtual void BuildModelsList(StrVec& models) = 0;
    // settings accessors (resolved on each call: gSettings can be reloaded)
    virtual Str GetModel() = 0;
    virtual void SetModel(Str) = 0;
    virtual int GetOption() = 0;
    virtual void SetOption(int) = 0;
    virtual bool GetFlag() = 0;
    virtual void SetFlag(bool) = 0;
    virtual Str GetBgColor() = 0;
    virtual void CollectSessions(Str dir, Vec<AIChatSessionInfo>& sessions) = 0;
    // replay a session from disk into the chat via AIChatHistory* helpers
    virtual void LoadSessionHistory(MainWindow* win, Str sessionId, Str dir) = 0;
    virtual TempStr BuildCmdLineTemp(const AIChatCmdArgs& args) = 0;
    // parse one line of the process' stdout (reader thread); emit updates
    // via AIChatPostUpdate / AIChatStreamSetSessionId
    virtual void ParseStreamLine(Str line, AIChatStreamCtx* ctx) = 0;

    virtual bool IsInstalled() { return len(FindExecutableTemp()) > 0; }
};

extern const Str kAIChatCitations;
TempStr AIChatFilePromptTemp(Str filePath);
bool AIChatSplitPrompt(Str prompt, Str* filePath, Str* message);
TempStr AIChatLocalPathTemp(Str href);
bool IsAIChatAllowed();
bool IsAIChatAvailable();
bool IsBackendInstalled(AIChatBackend backend);
bool IsAIChatSupportedForFile(Str filePath, Kind engineKind = nullptr);
bool IsAIChatSupportedForTab(WindowTab* tab);

TempStr AIChatJsonStrTemp(Str json, Str key);
inline Str AIChatFindHistoryPrompt(Str data, Str sessionId, Str key) {
    Str line;
    while (str::NextLine(data, line, data)) {
        TempStr sid = AIChatJsonStrTemp(line, StrL("session_id"));
        if (!str::Eq(sid, sessionId)) {
            continue;
        }
        TempStr prompt = AIChatJsonStrTemp(line, key);
        if (len(prompt) > 0) {
            return str::Dup(prompt);
        }
    }
    return {};
}
TempStr AIChatEncodeSessionDirTemp(Str dir);
TempStr AIChatExtractUserTextTemp(Str line);
Str AIChatSessionDescription(Str sessionPath);
void AIChatLoadSessionHistory(MainWindow* win, Str sessionPath);

MainWindow* AIChatFindMainWindowByFrame(HWND hwndFrame);

void AIChatFreeSessions(Vec<AIChatSessionInfo>& sessions);
void AIChatCollectJsonlSessions(Str sessionDir, Str project, Vec<AIChatSessionInfo>& sessions);
void AIChatCollectProjectSessions(Str dir, const Str* roots, int rootCount, Vec<AIChatSessionInfo>& sessions);
TempStr AIChatFindProjectSessionTemp(Str dir, Str sessionId, const Str* roots, int rootCount);
void AIChatSortSessionsByTimestampDesc(Vec<AIChatSessionInfo>& sessions);
i64 AIChatFileTimeToMs(const FILETIME& ft);
bool AIChatFileCacheGet(Str path, i64 size, i64 mtime, TempStr* valueOut);
void AIChatFileCacheSet(Str path, i64 size, i64 mtime, Str value);

void AIChatLog(AIChatLogger* logger, Str direction, Str text);

// in-memory record of the most recent chat traffic, for debugging failures
void AIChatDebugReset();
TempStr AIChatDebugGetTemp();

// Run one chat turn synchronously (headless) with the given backend, file and
// message, using the same provider code the panel does; returns "OK\n<text>" or
// "FAIL: <reason>\n--- debug log ---\n<log>". For -dbg-control tests.
TempStr AIChatTestResultTemp(int backend, Str filePath, Str message, int* exitCode);

// Inject a canned (user, assistant) turn into the chat webview (opening the grok
// panel if needed) to debug webview rendering without a live provider call.
TempStr AIChatTestReplayResultTemp(Str userMsg, Str response, Str action, int* exitCode);
TempStr AIChatSessionsTestTemp(int* exitCode);

void AIChatShowNotInstalledDialog(const AIChatNotInstalledDialogArgs& args);
void AIChatShowNotInstalledDialog(MainWindow* win, const AIChatNotInstalledDialogArgs& args);
bool IsAIChatNotInstalledDialogVisible();
void CloseAIChatNotInstalledDialog();
gpui::El* AIChatNotInstalledDialogBuild(MainWindow* win, gpui::Ctx* cx);

TempStr AIChatFindExecutableTemp(const StrVec& fullPathCandidates, Str searchExeName, Str searchNameNoExt = {});
// absolute path from an override env var (e.g. CLAUDE_CLI_PATH), if it exists
TempStr AIChatCliPathOverrideTemp(Str envVar);
// exePath quoted for a command line. An npm .cmd shim is resolved to what it
// runs (the native .exe or node + script): through cmd.exe the prompt's quotes,
// % and & would be reinterpreted.
TempStr AIChatExeCmdTemp(Str exePath);
TempStr AIChatResolveCmdShimTemp(Str shimPath, Str shimContent, Str nodeExe);
// "KEY=value" entries for a chat CLI's environment: ours minus variables that
// would make it think it runs nested in a Claude Code session, plus overrides
// that keep its output machine-readable (no colors, no self-update)
void AIChatChildEnv(StrVec& out);
#if OS_WIN
// AIChatChildEnv() as a CreateProcessW(CREATE_UNICODE_ENVIRONMENT) block
WCHAR* AIChatChildEnvBlockTemp();
#endif

void AIChatAppendModelUnique(StrVec& models, Str model);
inline void AIChatAppendModels(StrVec& models, Str values) {
    StrVec parts;
    Split(&parts, values, StrL(","), true);
    for (Str model : parts) {
        AIChatAppendModelUnique(models, model);
    }
}
int AIChatFindModelInList(const StrVec& models, Str model);
Str AIChatResolveModel(const StrVec& models, Str model, Str defaultModel);
TempStr AIChatModelDisplayNameTemp(Str model, Str defaultDisplay);

// how the chat's messages look: the AIChat settings over the theme. Colors can
// have an alpha, so that they tint whatever the background is
struct AIChatLook {
    Str fontName; // a view into the settings
    int fontSize = 0;
    float lineSpacing = 0;
    int messagePadding = 0;
    bool bubbles = true;
    Color bg = 0;
    Color fg = 0;
    Color muted = 0;
    Color user = 0;
    Color userBg = 0;
    Color assistantBg = 0;
    Color border = 0;
    Color codeBg = 0;
    Color link = 0;
    Color error = 0;
    Color errorBg = 0;
};

AIChatLook AIChatGetLook(Str bgColor);
#if !defined(SUMATRA_NG)
TempStr AIChatFormatChatHtmlTemp(Str virtualHost, Str bgColor);
#endif
Str AIChatStyleSnapshot();

void AIChatCloseProcess(void** processHandle, bool terminateIfRunning);
bool AIChatLaunchProcessWithStdoutPipe(Str cmdLine, Str cwd, AIChatProcessLaunchResult* out,
                                       AIChatTabState* turn = nullptr);
bool AIChatRunCapture(Str cmdLine, int timeoutMs, str::Builder& out);
int AIChatReadPipeChunk(void* hReadPipe, char* buf, int size);
void AIChatCloseReadPipe(void* hReadPipe);
// reads the whole pipe into `out` and closes it
void AIChatReadPipeToEnd(void* hReadPipe, str::Builder& out);
bool AIChatReadUntilExit(void* hReadPipe, void* hProcess, int timeoutMs, str::Builder& out);
// waits up to timeoutMs for the process to exit; true if it did
bool AIChatWaitForProcess(void* hProcess, int timeoutMs);
void AIChatTerminateProcess(void* hProcess);

TempStr AIChatGenerateSessionIdTemp();
TempStr AIChatFormatSessionIdTemp(const u8* bytes);
int AIChatLabelMaxTextDx(int labelDx);
TempStr AIChatPanelTitleTemp(Str title, Str docName);
TempStr AIChatFitPanelTitleTemp(PlatformFont* font, Str title, Str docName, int maxDx);

AIChatBackend AIChatGetTabPanelOpen(WindowTab* tab);
void AIChatSetTabPanelOpen(WindowTab* tab, AIChatBackend backend);
void AIChatSyncPanelsToCurrentTab(MainWindow* win);
void AIChatApplySavedSidebarDx(MainWindow* win);
void AIChatUpdateSidebarDx(MainWindow* win, int dx, bool persist);
void AIChatWaitForTabProcessesToFinish(MainWindow* win, bool (*tabHasRunningProcess)(WindowTab*));
