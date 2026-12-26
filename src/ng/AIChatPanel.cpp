/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// the AI chat sidebar: a single panel shared by all providers (Claude Code,
// Grok Build, OpenAI Codex, Antigravity). Everything backend-specific comes
// from AIChatProvider (see AIChatCommon.h); this file owns the UI and the
// process/stream plumbing.
//
// ng: orig's panel is a WS_CHILD static window holding win32 combos, an edit
// and a WebView2, laid out by hand and relaid out on every WM_SIZE. Here it is
// a gpui column the shell builds every frame, the messages are gpui elements
// and the win32 timers are the shell's tick. The rows, their order, the look of
// the messages and the behaviour are orig's.

#include "gui/GpuiBridge.h"

#include "base/CmdLineArgs.h"
#include "base/File.h"
#include "base/UITask.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "AppSettings.h"
#include "AppTools.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "Theme.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"

#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "AIChatPanelCommon.h"
#include "AIChatAPI.h"
#include "SumatraDialogs.h"

#include "SumatraLog.h"

// orig defers the "pick the most recent session" pass with a 500 ms timer
constexpr int kAutoSelectDelayMs = 500;

// --- the panel --------------------------------------------------------------

enum class ChatMsgKind {
    User,
    Assistant,
    Tool,
    Error,
};

struct ChatMsg {
    ChatMsgKind kind = ChatMsgKind::User;
    str::Builder text;
    // Assistant: the parsed reply, and whether `text` has grown since
    gp::Entity<gp::TextViewState> md;
    bool changed = true;
};

struct AIChatPanel {
    MainWindow* win = nullptr;
    Vec<ChatMsg*> msgs;
    // text goes on at the end of the last message, until flushBlock()
    bool replyOpen = false;
    gp::Entity<gpc::MessageScrollerState> scroller;

    DialogSelect sessionSel;
    DialogSelect modelSel;
    DialogSelect optionSel;
    gp::InputState* input = nullptr;
    gp::InputState* range = nullptr;
    bool flagChecked = false;
    // orig's kTimerAutoSelectSession
    Countdown autoSelect;
    // the selects are polled once a frame (see DialogSelect::PollChanged)
    bool initialized = false;
};

static Vec<AIChatPanel*> gPanels;

static AIChatPanel* PanelOf(MainWindow* win) {
    if (!win) {
        return nullptr;
    }
    for (AIChatPanel* p : gPanels) {
        if (p->win == win) {
            return p;
        }
    }
    return nullptr;
}

// --- the messages -----------------------------------------------------------

static gp::App* AppOf(MainWindow* win) {
    return win && win->gpuiWin ? win->gpuiWin->app : nullptr;
}

static void ClearMessages(AIChatPanel* p) {
    gp::App* app = AppOf(p->win);
    for (ChatMsg* m : p->msgs) {
        if (app && m->md.IsValid()) {
            gp::EntityDrop(app, m->md.id);
        }
        delete m;
    }
    VecReset(p->msgs);
    p->replyOpen = false;
    gpc::MessageScrollerState* scroller = app ? p->scroller.Get(app) : nullptr;
    if (scroller) {
        scroller->Reset(nullptr, 0);
    }
}

static void AddMessage(AIChatPanel* p, ChatMsgKind kind, Str text) {
    auto* m = new ChatMsg();
    m->kind = kind;
    m->text.Append(text);
    VecAppend(p->msgs, m);
    p->replyOpen = kind == ChatMsgKind::Assistant;
    gp::App* app = AppOf(p->win);
    if (gpc::MessageScrollerState* scroller = app ? p->scroller.Get(app) : nullptr) {
        scroller->Append(nullptr, 1);
    }
}

// what JsEscapeTemp() did to the text of a logged call
static TempStr JsUnescapeTemp(Str s) {
    str::Builder b;
    for (int i = 0; i < len(s); i++) {
        char c = s.s[i];
        if (c == '\\' && i + 1 < len(s)) {
            c = s.s[++i];
            c = c == 'n' ? '\n' : c == 'r' ? '\r' : c == 't' ? '\t' : c;
        }
        b.AppendChar(c);
    }
    return ToStrTemp(b);
}

// ng: the shared code drives orig's chat page with js calls and a tab's
// chatLog is made of them, one a line; here they edit the message list
static void RunChatCall(AIChatPanel* p, Str js) {
    static const struct {
        Str name;
        ChatMsgKind kind;
    } kCalls[] = {
        {StrL("appendText('"), ChatMsgKind::Assistant},
        {StrL("addUser('"), ChatMsgKind::User},
        {StrL("addTool('"), ChatMsgKind::Tool},
        {StrL("addError('"), ChatMsgKind::Error},
    };
    if (str::Eq(js, StrL("flushBlock()"))) {
        p->replyOpen = false;
        return;
    }
    if (str::Eq(js, StrL("clearChat()"))) {
        ClearMessages(p);
        return;
    }
    for (auto& call : kCalls) {
        if (!str::StartsWith(js, call.name) || !str::EndsWith(js, StrL("')"))) {
            continue;
        }
        Str arg(js.s + len(call.name), len(js) - len(call.name) - 2);
        TempStr text = JsUnescapeTemp(arg);
        if (call.kind == ChatMsgKind::Assistant && p->replyOpen) {
            ChatMsg* m = p->msgs[len(p->msgs) - 1];
            m->text.Append(text);
            m->changed = true;
        } else {
            AddMessage(p, call.kind, text);
        }
        // orig's scrollToBottom()
        gp::App* app = AppOf(p->win);
        if (gpc::MessageScrollerState* scroller = app ? p->scroller.Get(app) : nullptr) {
            scroller->ScrollToEnd(nullptr);
        }
        return;
    }
    logf("AIChat: unknown chat call '%s'\n", js);
}

// Show it in the panel AND record it in the current tab's chat log
void WebViewEval(MainWindow* win, Str js, bool record) {
    if (AIChatPanel* p = PanelOf(win)) {
        RunChatCall(p, js);
        AppShellInvalidate(win);
    }
    if (record) {
        AIChatTabState* st = GetTabState(win->CurrentTab(), win->aiChatProvider);
        if (st) {
            st->chatLog.Append(js);
            st->chatLog.AppendChar('\n');
        }
    }
}

// Replay a tab's chat log into the panel
static void ReplayChatLog(MainWindow* win, AIChatTabState* st) {
    AIChatPanel* p = PanelOf(win);
    if (!st || !p) {
        return;
    }
    Str rest = ToStr(st->chatLog);
    Str line;
    while (str::NextLine(rest, line, rest)) {
        if (len(line) > 0) {
            RunChatCall(p, line);
        }
    }
}

// --- Session combo ---

void AIChatSetSessionItems(MainWindow* win, StrVec& items, int sel) {
    AIChatPanel* p = PanelOf(win);
    if (!p) {
        return;
    }
    p->sessionSel.SetItems(items, sel);
    p->sessionSel.SetSel(win->gpuiWin ? win->gpuiWin->app : nullptr, sel);
    AppShellInvalidate(win);
}

static void OnSessionComboChange(MainWindow* win, int sel) {
    AIChatProvider* provider = CurrentProvider(win);
    if (!provider) {
        return;
    }

    WindowTab* tab = win->CurrentTab();
    AIChatTabState* st = GetTabState(tab, win->aiChatProvider);
    if (!tab || len(tab->filePath) == 0 || !st) {
        return;
    }

    if (sel == 0) {
        // "New Session" - clear current session
        AIChatLog(provider->logger, StrL("session"), StrL("new"));
        str::ReplaceWithCopy(&st->sessionId, Str{});
        st->chatLog.Reset();
        AIChatResetAPI(st);
        WebViewClearChat(win);
        return;
    }

    Str sessionId = AIChatSessionIdAt(win, sel);
    if (len(sessionId) == 0) {
        return;
    }
    AIChatLog(provider->logger, StrL("session"), sessionId);
    str::ReplaceWithCopy(&st->sessionId, sessionId);
    st->chatLog.Reset();
    AIChatResetAPI(st);
    WebViewClearChat(win);
    // LoadSessionHistory writes to the webview which rebuilds chatLog
    provider->LoadSessionHistory(win, st->sessionId, path::GetDirTemp(tab->filePath));
}

// --- Settings <-> UI ---

// Apply persisted settings to the UI controls
static void ApplyAIChatSettingsToUI(MainWindow* win) {
    AIChatPanel* p = PanelOf(win);
    AIChatProvider* provider = CurrentProvider(win);
    if (!p || !provider) {
        return;
    }
    gp::App* app = win->gpuiWin ? win->gpuiWin->app : nullptr;

    StrVec models;
    provider->BuildModelsList(models);
    StrVec items;
    for (int i = 0; i < len(models); i++) {
        items.Append(provider->backend == AIChatBackend::CustomAPI ? models[i]
                                                                   : AIChatModelDisplayNameTemp(models[i], {}));
    }
    Str model = AIChatResolveModel(models, provider->GetModel(), provider->defaultModel);
    int modelIdx = std::max(AIChatFindModelInList(models, model), 0);
    p->modelSel.SetItems(items, modelIdx);
    p->modelSel.SetSel(app, modelIdx);

    StrVec options;
    for (int i = 0; i < provider->optionCount; i++) {
        options.Append(Tr(provider->optionItems[i]));
    }
    int optionIdx = provider->GetOption();
    if (optionIdx < 0 || optionIdx >= provider->optionCount) {
        optionIdx = provider->optionDefault;
    }
    p->optionSel.SetItems(options, optionIdx);
    p->optionSel.SetSel(app, optionIdx);

    p->flagChecked = provider->GetFlag();
}

// a provider's model list arrived after its panel was built; keeps the
// picked model, which is only saved on send
void AIChatModelsChanged(AIChatProvider* provider) {
    for (MainWindow* win : gWindows) {
        AIChatPanel* p = PanelOf(win);
        if (!p || CurrentProvider(win) != provider) {
            continue;
        }
        Str cur =
            provider->backend == AIChatBackend::CustomAPI ? provider->GetModel() : str::DupTemp(p->modelSel.SelText());
        StrVec models;
        provider->BuildModelsList(models);
        StrVec items;
        for (int i = 0; i < len(models); i++) {
            items.Append(provider->backend == AIChatBackend::CustomAPI ? models[i]
                                                                       : AIChatModelDisplayNameTemp(models[i], {}));
        }
        int idx = AIChatFindModelInList(models, cur);
        if (idx < 0) {
            Str model = AIChatResolveModel(models, provider->GetModel(), provider->defaultModel);
            idx = std::max(AIChatFindModelInList(models, model), 0);
        }
        gp::App* app = win->gpuiWin ? win->gpuiWin->app : nullptr;
        p->modelSel.SetItems(items, idx);
        p->modelSel.SetSel(app, idx);
        AppShellInvalidate(win);
    }
}

// Read current settings from UI controls and save
static void SyncAIChatSettingsFromUI(MainWindow* win) {
    AIChatPanel* p = PanelOf(win);
    AIChatProvider* provider = CurrentProvider(win);
    if (!p || !provider) {
        return;
    }
    StrVec models;
    provider->BuildModelsList(models);
    int sel = AIChatFindModelInList(models, p->modelSel.SelText());
    if (sel >= 0) {
        provider->SetModel(models[sel]);
    }
    if (p->optionSel.sel >= 0) {
        provider->SetOption(p->optionSel.sel);
    }
    provider->SetFlag(p->flagChecked);
    AIChatUpdateSidebarDx(win, win->aiChatDx, false);
    ScheduleSaveSettings();
}

// --- Working state ---

static bool AIChatIsWorking(MainWindow* win) {
    AIChatTabState* st = GetTabState(win->CurrentTab(), win->aiChatProvider);
    return st && (st->process != nullptr || st->apiRequest != nullptr);
}

void UpdateAIChatPanelForCurrentTab(MainWindow* win) {
    AppShellInvalidate(win);
}

// --- Stream updates (posted from the reader thread) ---

void OnAIChatFinished(MainWindow* win, AIChatProvider* p, AIChatTabState* st, bool isActiveTab) {
    if (st && st->process) {
        if (AIChatWaitForProcess(st->process, 0)) {
            AIChatLog(p->logger, StrL("exit"), StrL("(process ended)"));
        }
        AIChatCloseProcess(&st->process, p->terminateOnFinish);
    }
    if (isActiveTab) {
        WebViewFlushBlock(win);
        SetAIChatWorking(win, false);
        ScanAIChatSessions(win, AIChatScanMode::Populate);
    }
}

MainWindow* AIChatUpdateWindow(HWND, MainWindow* win) {
    return win;
}

bool AIChatPanelShown(MainWindow* win) {
    return PanelOf(win) != nullptr;
}

void AIChatUpdateApplied(MainWindow* win) {
    AppShellInvalidate(win);
}

// --- Reader thread ---

struct AIChatReadThreadCtx {
    void* hReadPipe = nullptr;
    AIChatStreamCtx stream;
};

static void AIChatReadThread(AIChatReadThreadCtx* ctx) {
    AIChatProvider* p = GetAIChatProvider(ctx->stream.providerId);

    str::Builder lineBuf;
    str::BuilderReserve(lineBuf, 4096);
    constexpr int kMaxProviderLineSize = 1024 * 1024;
    bool lineTooLong = false;
    char buf[4096];
    int bytesRead;

    while ((bytesRead = AIChatReadPipeChunk(ctx->hReadPipe, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < bytesRead; i++) {
            if (buf[i] == '\n') {
                if (lineTooLong) {
                    AIChatPostUpdate(&ctx->stream, AIChatUpdateType::Error, StrL("Provider output line was too long"));
                } else {
                    Str line = ToStr(lineBuf);
                    if (line) {
                        AIChatLog(p->logger, StrL("<<<"), line);
                    }
                    p->ParseStreamLine(line, &ctx->stream);
                }
                lineBuf.Reset();
                lineTooLong = false;
            } else if (buf[i] != '\r' && !lineTooLong) {
                if (len(lineBuf) >= kMaxProviderLineSize) {
                    lineTooLong = true;
                    lineBuf.Reset();
                    continue;
                }
                lineBuf.AppendChar(buf[i]);
            }
        }
    }

    Str rem = lineTooLong ? Str{} : ToStr(lineBuf);
    if (rem) {
        AIChatLog(p->logger, StrL("<<<"), rem);
        p->ParseStreamLine(rem, &ctx->stream);
    }
    AIChatLog(p->logger, StrL("eof"), StrL("(stdout closed)"));

    AIChatCloseReadPipe(ctx->hReadPipe);
    AIChatPostUpdate(&ctx->stream, AIChatUpdateType::Finished, {});
    str::Free(ctx->stream.sessionId);
    delete ctx;
}

// --- Headless chat runner (for -dbg-control tests) ---

// Runs one chat turn synchronously with no UI: builds the command line, launches
// the process, reads its whole stdout, then feeds each line through the real
// provider parser while capturing the emitted text/errors. Same provider code
// the panel uses, so it exercises the real path.
bool RunAIChatSync(AIChatBackend backend, Str filePath, Str message, Str& outText, Str& outErr) {
    if (backend == AIChatBackend::CustomAPI) return AIChatRunAPISync(message, outText, outErr);
    AIChatProvider* p = GetAIChatProvider((int)backend);
    if (!p) {
        outErr = str::Dup(StrL("unknown backend"));
        return false;
    }
    TempStr exePath = p->FindExecutableTemp();
    if (len(exePath) == 0) {
        outErr = str::Dup(fmt("%s is not installed (not found in PATH)", p->exeName));
        return false;
    }

    StrVec models;
    p->BuildModelsList(models);
    Str model = AIChatResolveModel(models, p->GetModel(), p->defaultModel);
    int optionIdx = p->GetOption();
    if (optionIdx < 0 || optionIdx >= p->optionCount) {
        optionIdx = p->optionDefault;
    }
    TempStr sessionId = p->generatesSessionId ? AIChatGenerateSessionIdTemp() : Str{};
    TempStr dir = len(filePath) > 0 ? path::GetDirTemp(filePath) : str::DupTemp(StrL("."));
    if (len(dir) == 0) {
        dir = str::DupTemp(StrL("."));
    }

    AIChatCmdArgs args;
    args.exePath = exePath;
    args.model = model;
    args.sessionId = sessionId;
    args.filePath = filePath;
    args.dir = dir;
    args.escapedInput = message;
    args.option = optionIdx;
    args.flag = p->GetFlag();
    args.isNewSession = true;
    TempStr cmdLine = p->BuildCmdLineTemp(args);

    AIChatLog(p->logger, StrL(">>> test-user"), message);
    AIChatLog(p->logger, StrL(">>> test-file"), filePath);
    AIChatLog(p->logger, StrL(">>> test-cwd"), dir);
    AIChatLog(p->logger, StrL(">>> cmd"), cmdLine);

    AIChatProcessLaunchResult launch;
    if (!AIChatLaunchProcessWithStdoutPipe(cmdLine, dir, &launch)) {
        outErr = str::Dup(fmt("failed to launch %s", p->exeName));
        AIChatLog(p->logger, StrL("<<< error"), outErr);
        return false;
    }

    str::Builder raw;
    str::BuilderReserve(raw, 4096);
    bool exited = AIChatReadUntilExit(launch.hReadPipe, launch.hProcess, 5 * 60 * 1000, raw);
    launch.hReadPipe = nullptr;
    if (!exited) {
        AIChatTerminateProcess(launch.hProcess);
        AIChatCloseProcess(&launch.hProcess, false);
        outErr = str::Dup(StrL("chat timed out"));
        AIChatLog(p->logger, StrL("<<< error"), outErr);
        return false;
    }
    AIChatCloseProcess(&launch.hProcess, false);

    // parse the collected output through the real provider parser, capturing the
    // text it emits instead of posting to a (nonexistent) webview
    AIChatCaptureSink sink;
    AIChatStreamCtx ctx;
    ctx.providerId = (int)backend;
    ctx.capture = &sink;
    Str rest = ToStr(raw);
    Str line;
    while (str::NextLine(rest, line, rest)) {
        if (len(line) == 0) {
            continue;
        }
        TempStr l = str::DupTemp(line);
        AIChatLog(p->logger, StrL("<<<"), l);
        p->ParseStreamLine(l, &ctx);
    }
    str::Free(ctx.sessionId);

    Str err = ToStr(sink.err);
    if (len(err) > 0) {
        outErr = str::Dup(err);
        return false;
    }
    Str txt = ToStr(sink.text);
    str::TrimWSInPlace(txt, str::TrimOpt::Both);
    if (len(txt) == 0) {
        outErr = str::Dup(StrL("response contained no text"));
        return false;
    }
    outText = str::Dup(txt);
    return true;
}

// --- Sending a message ---

static void SendAIChatMessage(MainWindow* win) {
    AIChatPanel* p = PanelOf(win);
    AIChatProvider* provider = CurrentProvider(win);
    if (!p || !provider || !p->input) {
        return;
    }
    if (!IsAIChatSupportedForTab(win->CurrentTab())) {
        return;
    }
    TempStr input = str::DupTemp(FromGpui(gp::InputValue(p->input)));
    str::TrimWSInPlace(input, str::TrimOpt::Both);
    if (len(input) == 0) {
        return;
    }

    WindowTab* tab = win->CurrentTab();
    AIChatTabState* st = GetTabState(tab, win->aiChatProvider);
    if (!tab || len(tab->filePath) == 0 || !st) {
        return;
    }
    if (st->process || st->apiRequest) {
        return; // this tab already has a running request
    }
    gp::InputSetValue(p->input, GStrL(""));

    WebViewAddUser(win, input);
    SetAIChatWorking(win, true);

    bool isNewSession = len(st->sessionId) == 0;
    if (isNewSession && provider->generatesSessionId) {
        str::ReplaceWithCopy(&st->sessionId, AIChatGenerateSessionIdTemp());
    }

    Str filePath = tab->filePath;
    TempStr dir = path::GetDirTemp(filePath);

    // sync and save settings from UI
    SyncAIChatSettingsFromUI(win);

    StrVec models;
    provider->BuildModelsList(models);
    Str model = AIChatResolveModel(models, provider->GetModel(), provider->defaultModel);
    int optionIdx = provider->GetOption();
    if (optionIdx < 0 || optionIdx >= provider->optionCount) {
        optionIdx = provider->optionDefault;
    }

    if (provider->backend == AIChatBackend::CustomAPI) {
        AIChatStartAPI(win, input, model);
        return;
    }

    TempStr exePath = provider->FindExecutableTemp();
    if (len(exePath) == 0) {
        AIChatLog(provider->logger, StrL("error"), fmt("Cannot find %s executable", provider->exeName));
        WebViewAddError(win, fmt(Tr("Cannot find %s. Is %s installed?").s, provider->exeName, provider->name));
        SetAIChatWorking(win, false);
        return;
    }

    AIChatLog(provider->logger, StrL(">>> user"), input);
    AIChatLog(provider->logger, StrL(">>> session"),
              fmt("%s (%s)", st->sessionId ? st->sessionId : kAIChatPendingSessionId(),
                  Str(isNewSession ? "new" : "resume")));
    AIChatLog(provider->logger, StrL(">>> cwd"), dir);

    AIChatCmdArgs args;
    args.exePath = exePath;
    args.model = model;
    args.sessionId = st->sessionId;
    args.filePath = filePath;
    args.dir = dir;
    // Raw user text; providers quote with QuoteCmdLineArgTemp when building the
    // command line (naive " -> \" is not enough on Windows).
    args.escapedInput = input;
    args.option = optionIdx;
    args.flag = provider->GetFlag();
    args.isNewSession = isNewSession;
    TempStr cmdLine = provider->BuildCmdLineTemp(args);

    AIChatLog(provider->logger, StrL(">>> cmd"), cmdLine);

    AIChatProcessLaunchResult launch;
    if (!AIChatLaunchProcessWithStdoutPipe(cmdLine, dir, &launch)) {
        AIChatLog(provider->logger, StrL("error"), fmt("Failed to launch %s process", provider->exeName));
        WebViewAddError(win, fmt(Tr("Failed to launch %s. Is it installed and in PATH?").s, provider->exeName));
        SetAIChatWorking(win, false);
        return;
    }

    st->process = launch.hProcess;
    AIChatLog(provider->logger, StrL(">>> start"), fmt("pid %d", (int)launch.processId));

    auto* ctx = new AIChatReadThreadCtx();
    ctx->hReadPipe = launch.hReadPipe;
    ctx->stream.win = win;
    ctx->stream.providerId = win->aiChatProvider;
    ctx->stream.sessionId = str::Dup(st->sessionId ? st->sessionId : kAIChatPendingSessionId());
    st->turnId = AIChatNewTurnId();
    ctx->stream.turnId = st->turnId;
    RunAsync(MkFunc0(AIChatReadThread, ctx), StrL("AIChatReadThread"));
}

// --- Provider switching ---

// reconfigure the panel's provider-specific parts: title, option combo
// items, checkbox label and model list. The messages are the tab's, so the
// caller shows the right ones (OnAIChatTabChanged)
static void SetPanelProvider(MainWindow* win, int providerId) {
    if (win->aiChatProvider == providerId) {
        return;
    }
    AIChatProvider* p = GetAIChatProvider(providerId);
    AIChatPanel* panel = PanelOf(win);
    if (!p || !panel) {
        return;
    }
    win->aiChatProvider = providerId;
    ApplyAIChatSettingsToUI(win);
}

// --- Theme ---

// the messages read their look when they are drawn; only their heights are kept
void UpdateAIChatTheme(MainWindow* win) {
    AIChatPanel* p = PanelOf(win);
    gp::App* app = AppOf(win);
    if (gpc::MessageScrollerState* scroller = p && app ? p->scroller.Get(app) : nullptr) {
        scroller->Remeasure(nullptr);
    }
    AppShellInvalidate(win);
}

// --- Public API ---

void CreateAIChatPanel(MainWindow* win) {
    if (PanelOf(win)) {
        return;
    }
    auto* p = new AIChatPanel();
    p->win = win;
    VecAppend(gPanels, p);

    gp::App* app = win->gpuiWin ? win->gpuiWin->app : nullptr;
    p->sessionSel.Init(app);
    p->modelSel.Init(app);
    p->optionSel.Init(app);
    p->range = new gp::InputState();
    p->range->focus = gp::FocusHandleNew(app);
    gp::InputSetPlaceholder(p->range, GStrL("1-5,8,12-15"));
    p->input = new gp::InputState();
    p->input->kind = gp::InputKind::Textarea;
    p->input->submitOnEnter = true;
    p->input->focus = gp::FocusHandleNew(app);
    p->scroller = gp::EntityNewState<gpc::MessageScrollerState>(app);
    gpc::MessageScrollerState::Init(p->scroller.Get(app), 0);

    // initialize provider-specific parts (default: Claude)
    win->aiChatProvider = -1;
    SetPanelProvider(win, 0);

    AIChatApplySavedSidebarDx(win);
}

// close the panel for the current tab (the header's close button)
static void CloseAIChatPanelFromLabel(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        return;
    }
    AIChatSetTabPanelOpen(tab, AIChatBackend::None);
    AIChatSyncPanelsToCurrentTab(win);
    AppShellInvalidate(win);
}

// command entry point: toggle the panel for the given provider
void OnAIChatToggle(MainWindow* win, int providerId) {
    logf("OnAIChatToggle: providerId=%d\n", providerId);
    AIChatProvider* p = GetAIChatProvider(providerId);
    if (!p) {
        logf("OnAIChatToggle: GetAIChatProvider(%d) returned null\n", providerId);
        return;
    }
    if (!IsAIChatAvailable()) {
        logf("OnAIChatToggle: IsAIChatAvailable() returned false\n");
        return;
    }
    if (!p->IsInstalled()) {
        logf("OnAIChatToggle: provider %s is not installed\n", p->name);
        AIChatNotInstalledDialogArgs args;
        args.windowTitle = p->TitleTemp();
        args.mainInstruction = p->NotInstalledInstructionTemp();
        args.docUri = p->docUri;
        AIChatShowNotInstalledDialog(win, args);
        return;
    }
    if (!PanelOf(win)) {
        CreateAIChatPanel(win);
    }
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        logf("OnAIChatToggle: win->CurrentTab() returned null\n");
        return;
    }
    if (AIChatGetTabPanelOpen(tab) == p->backend) {
        logf("OnAIChatToggle: closing panel for backend %d\n", (int)p->backend);
        AIChatSetTabPanelOpen(tab, AIChatBackend::None);
    } else {
        if (!IsAIChatSupportedForTab(tab)) {
            logf("OnAIChatToggle: not supported for tab (filePath=%s)\n", tab->filePath);
            return;
        }
        logf("OnAIChatToggle: opening panel for backend %d\n", (int)p->backend);
        AIChatSetTabPanelOpen(tab, p->backend);
    }
    AIChatSyncPanelsToCurrentTab(win);

    if (win->uiState.aiChatVisible) {
        SetPanelProvider(win, providerId);
        OnAIChatTabChanged(win);
        // deferred as in orig, whose page needs the time to load
        AIChatPanel* panel = PanelOf(win);
        panel->autoSelect.Arm(kAutoSelectDelayMs);
    }
    logf("OnAIChatToggle:\n%s", AIChatPanelStateTemp(win));
    AppShellInvalidate(win);
}

// call when switching tabs to update session context
void OnAIChatTabChanged(MainWindow* win) {
    AIChatPanel* p = PanelOf(win);
    if (!p) {
        return;
    }
    WindowTab* tab = win->CurrentTab();

    // the tab we switched to may have a different provider's panel open
    AIChatBackend open = AIChatGetTabPanelOpen(tab);
    if (win->uiState.aiChatVisible && open != AIChatBackend::None && (int)open != win->aiChatProvider) {
        SetPanelProvider(win, (int)open);
    }

    bool supported = IsAIChatSupportedForTab(tab);
    UpdateAIChatPanelForCurrentTab(win);

    if (!win->uiState.aiChatVisible) {
        return;
    }

    if (!supported) {
        WebViewShowUnsupportedFileType(win);
        return;
    }

    ScanAIChatSessions(win, AIChatScanMode::Populate);
    WebViewClearChat(win);

    AIChatTabState* st = GetTabState(tab, win->aiChatProvider);
    if (!st) {
        return;
    }

    // update working state for this tab
    SetAIChatWorking(win, (st->process != nullptr || st->apiRequest != nullptr));

    // if tab has in-memory chat log, replay it (fast, includes current session)
    if (len(st->chatLog) > 0) {
        ReplayChatLog(win, st);
    } else if (tab->filePath && st->sessionId) {
        // fallback: load from disk
        AIChatProvider* provider = CurrentProvider(win);
        TempStr dir = path::GetDirTemp(tab->filePath);
        provider->LoadSessionHistory(win, st->sessionId, dir);
    }
}

// ng: the chat has no web view, so no data dir
void DeleteAIChatWebViewDataDirs() {}

void DestroyAIChatPanel(MainWindow* win) {
    AIChatPanel* p = PanelOf(win);
    if (!p) {
        return;
    }
    VecRemove(gPanels, p);
    ClearMessages(p);
    if (gp::App* app = AppOf(win); app && p->scroller.IsValid()) {
        gp::EntityDrop(app, p->scroller.id);
    }
    p->sessionSel.Free();
    p->modelSel.Free();
    p->optionSel.Free();
    InputBlurWhereFocused(p->range, win->gpuiWin);
    delete p->range;
    delete p->input;
    delete p;
}

// --- the gpui column --------------------------------------------------------

struct AIChatView {
    MainWindow* win = nullptr;

    static void OnClose(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnInput(AIChatView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnLink(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t href);
    static void OnStop(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSettings(AIChatView* self, gp::Ctx*, const gp::ClickEvent*) { ShowCustomAISettings(self->win); }
    static void OnContext(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t value) {
        MainWindow* win = self->win;
        SetAIContext(GetTabState(win->CurrentTab(), win->aiChatProvider), (AIContext)value);
        if ((AIContext)value == AIContext::Range) gp::InputFocus(PanelOf(win)->range, cx->app, cx->win);
        gp::Notify(cx);
    }
    static void OnRange(AIChatView* self, gp::Ctx*, const gp::InputEvent* ev) {
        MainWindow* win = self->win;
        if (ev->kind == gp::InputEventKind::Change && win->aiChatProvider == (int)AIChatBackend::CustomAPI) {
            SetAIPageRange(GetTabState(win->CurrentTab(), win->aiChatProvider),
                           FromGpui(gp::InputValue(PanelOf(win)->range)));
        }
    }
    static void OnFlag(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSplitterDrag(AIChatView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev);
    static void OnSplitterUp(AIChatView* self, gp::Ctx* cx, const gp::MouseUpEvent*);
};

static gp::Entity<AIChatView> gAIChatView;

void AIChatView::OnClose(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseAIChatPanelFromLabel(self->win);
    gp::Notify(cx);
}

void AIChatView::OnInput(AIChatView* self, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind != gp::InputEventKind::PressEnter) {
        return;
    }
    SendAIChatMessage(self->win);
    gp::Notify(cx);
}

void AIChatView::OnStop(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    StopAIChat(self->win);
    gp::Notify(cx);
}

void AIChatView::OnFlag(AIChatView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    AIChatPanel* p = PanelOf(self->win);
    AIChatProvider* provider = CurrentProvider(self->win);
    if (p && provider) {
        p->flagChecked = !p->flagChecked;
        provider->SetFlag(p->flagChecked);
        ScheduleSaveSettings();
    }
    gp::Notify(cx);
}

// the schemes orig's sanitizedMarkdown() lets through
static bool IsChatLink(Str url) {
    return str::StartsWithI(url, StrL("https://")) || str::StartsWithI(url, StrL("http://")) ||
           str::StartsWithI(url, StrL("mailto:"));
}

// a link in an answer opens in the user's browser
void AIChatView::OnLink(AIChatView*, gp::Ctx*, const gp::ClickEvent*, int64_t href) {
    Str url((char*)href);
    if (IsChatLink(url)) {
        SumatraLaunchBrowser(url);
    }
}

// --- drawing the messages: the css of orig's chat page (kAIChatHtmlFmt) -------

struct ChatRows {
    AIChatPanel* panel = nullptr;
    AIChatLook look;
};

static uint32_t ChatHeading(uint8_t level, gp::Style* style, void* data) {
    auto* look = (const AIChatLook*)data;
    float scale = level == 1 ? 1.3f : level == 2 ? 1.2f : level == 3 ? 1.1f : 1.f;
    style->fontSize = (float)look->fontSize * scale;
    return gp::StyleFieldFontSize;
}

static gp::El* BuildReply(gp::Ctx* cx, ChatMsg* m, gp::Str id, const AIChatLook* look) {
    Str text = ToStr(m->text);
    if (!m->md.IsValid()) {
        m->md = gp::TextViewState::Markdown(cx->app, ToGpui(text));
    } else if (m->changed) {
        m->md.Get(cx)->SetText(ToGpui(text), cx->app, cx->win);
    }
    m->changed = false;

    float font = (float)look->fontSize;
    gp::Style code;
    code.pad = gp::Edges::New(8, 8, 8, 8);
    code.radius = 6;
    // the messages' font would reach the code otherwise
    code.fontFamily = gp::FontFamilyIntern(gp::ThemeNow(cx->app).monoFontFamily);
    gp::Style inlineCode;
    inlineCode.fontFamily = code.fontFamily;
    inlineCode.fontSize = font * 0.92f;
    inlineCode.radius = 3;
    gp::Style cell;
    cell.pad = gp::Edges::New(6, 6, 3, 3);
    gp::TextViewStyle style = gp::TextViewStyle::Default();
    style.WithForeground(ToGpui(look->fg))
        .WithMutedForeground(ToGpui(look->muted))
        .WithBorder(ToGpui(look->border))
        .WithLink(ToGpui(look->link))
        .WithCodeBackground(ToGpui(look->codeBg))
        .WithCodeBlock(code, gp::StyleFieldPad | gp::StyleFieldRadius | gp::StyleFieldFontFamily)
        .WithInlineCode(inlineCode, gp::StyleFieldFontFamily)
        .WithInlineCodeStyle(inlineCode, gp::StyleFieldFontSize | gp::StyleFieldRadius)
        .WithTableCell(cell, gp::StyleFieldPad)
        .WithHeading(&ChatHeading, (void*)look)
        .WithDark(!IsLightColor(look->bg));
    gp::TextView* view =
        gp::TextView::New(cx, m->md)
            ->Font(font)
            ->Style(style)
            ->ParagraphGap(font * 0.6f)
            ->BodyLineHeight(look->lineSpacing)
            ->DecimalLists()
            // raw HTML stays text and pictures are not fetched
            ->MarkdownRawHtml(false)
            ->ImageSource([](gp::Str, void*) -> gp::ImageSource { return {}; })
            ->Link([](gp::TextViewLink* link, const gp::App*, void*) { return IsChatLink(FromGpui(link->url)); })
            ->OnLink(gp::ListenTo(gAIChatView, &AIChatView::OnLink, (int64_t)0));
    view->codeFont = font * 0.92f;
    return view->IntoEl()->Id(id)->W(gp::kFill)->MinW(0);
}

static gp::El* BuildMessageRow(void* user, gp::Ctx* cx, int idx) {
    auto* rows = (ChatRows*)user;
    const AIChatLook* look = &rows->look;
    ChatMsg* m = rows->panel->msgs[idx];
    gp::Arena* a = cx->a;
    float font = (float)look->fontSize;
    float pad = (float)look->messagePadding;
    bool bubbles = look->bubbles;
    // #chat's gap and the page's padding
    float top = idx == 0 ? 8.f : bubbles ? 10.f : 4.f;
    float bottom = idx == len(rows->panel->msgs) - 1 ? 12.f : 0.f;
    gp::El* row = gp::Div(a)->FlexCol()->W(gp::kFill)->PadX(10)->PadT(top)->PadB(bottom);
    row->LineHeight(look->lineSpacing)->FontFamily(ToGpui(look->fontName));

    gp::Str id = GpuiDup(a, fmt("aichat-msg-%d", idx));
    if (m->kind == ChatMsgKind::Assistant) {
        gp::El* body = BuildReply(cx, m, id, look);
        if (!bubbles) {
            return row->Child(body);
        }
        return row->Child(gp::Div(a)
                              ->FlexCol()
                              ->W(gp::kFill)
                              ->MinW(0)
                              ->Pad(pad)
                              ->Corners(10, 10, 10, 3)
                              ->Border(1, ToGpui(look->border))
                              ->Bg(ToGpui(look->assistantBg))
                              ->Child(body));
    }

    Str text = ToStr(m->text);
    if (m->kind == ChatMsgKind::User && !bubbles) {
        text = fmt("You: %s", text);
    }
    Color color = look->fg;
    if (m->kind == ChatMsgKind::Tool) {
        color = look->muted;
        font *= 0.85f;
    } else if (m->kind == ChatMsgKind::Error) {
        color = look->error;
    } else if (!bubbles) {
        color = look->user;
    }
    gp::El* body = gp::SelectableText::New(cx, id, GpuiDup(a, text))->TextStyle(font, ToGpui(color))->IntoEl();
    gp::El* box = gp::Div(a)->FlexCol()->MinW(0)->Child(body);
    if (m->kind == ChatMsgKind::Tool) {
        body->Italic();
        box->W(gp::kFill)->PadL(8)->PadT(1)->PadB(1)->BorderL(3, ToGpui(look->border));
        return row->Child(box);
    }
    if (m->kind == ChatMsgKind::Error) {
        box->W(gp::kFill);
        if (bubbles) {
            box->Pad(pad)->Radius(10)->Border(1, ToGpui(look->error))->Bg(ToGpui(look->errorBg));
        } else {
            body->Bold();
            box->PadT(2)->PadB(2);
        }
        return row->Child(box);
    }
    if (bubbles) {
        box->Pad(pad)->Corners(10, 10, 3, 10)->Bg(ToGpui(look->userBg));
        return row->Child(gp::Div(a)->FlexRow()->W(gp::kFill)->PadL(24)->JustifyEnd()->Child(box));
    }
    body->Bold();
    // a line before each question
    box->W(gp::kFill)->PadT(6)->PadB(2)->BorderT(1, ToGpui(look->border));
    return row->PadT(top + 6)->Child(box);
}

static gp::El* BuildMessages(AIChatPanel* p, gp::Ctx* cx, AIChatProvider* provider) {
    // the scroller calls back while the frame is laid out
    auto* rows = gp::ArenaNew<ChatRows>(cx->a);
    rows->panel = p;
    rows->look = AIChatGetLook(BgColorForProvider(provider));
    gp::El* box = gp::Div(cx->a)->FlexCol()->Flex1()->W(gp::kFill)->MinH(0)->Bg(ToGpui(rows->look.bg));
    box->Child(gpc::MessageScroller::New(cx, GStrL("aichat-messages"), p->scroller, &BuildMessageRow, rows)
                   ->JumpButton(false)
                   // the rows have the page's padding
                   ->WithRowStyle(gp::Style{}, gp::StyleFieldPad)
                   ->IntoEl());
    return box;
}

// orig's OnAIChatSplitterMove: the panel ends where the cursor is, never
// narrower than kAIChatMinDx and never wider than half the frame
void AIChatView::OnSplitterDrag(AIChatView* self, gp::Ctx* cx, const gp::DragMoveEvent* ev) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    int dx = IsUIRtl() ? (int)ev->event.x : win->frameRc.dx - (int)ev->event.x;
    int maxDx = std::max(kAIChatMinDx, win->frameRc.dx / 2);
    dx = limitValue(dx, kAIChatMinDx, maxDx);
    if (dx == win->aiChatDx) {
        return;
    }
    AIChatUpdateSidebarDx(win, dx, false);
    gp::Notify(cx);
}

void AIChatView::OnSplitterUp(AIChatView* self, gp::Ctx* cx, const gp::MouseUpEvent*) {
    MainWindow* win = self->win;
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    logf("AIChat: panel width %d\n", win->aiChatDx);
    AIChatUpdateSidebarDx(win, win->aiChatDx, true);
    gp::Notify(cx);
}

// orig's UpdateAIChatPanelTitle: "<provider> chat with <document>"
static TempStr PanelTitleTemp(MainWindow* win, AIChatProvider* p) {
    Str docName = Tr("document");
    WindowTab* tab = win->CurrentTab();
    if (tab && !tab->IsAboutTab() && tab->filePath) {
        Str title = tab->GetTabTitle();
        if (len(title) > 0) {
            docName = title;
        }
    }
    return AIChatPanelTitleTemp(p->TitleTemp(), docName);
}

int AIChatPanelDx(MainWindow* win) {
    if (!win || !win->uiState.aiChatVisible || !PanelOf(win)) {
        return 0;
    }
    int dx = win->aiChatDx > 0 ? win->aiChatDx : DpiScale(360);
    return dx + kSplitterDx;
}

// the deferred auto-select orig runs off kTimerAutoSelectSession
void AIChatTick(MainWindow* win, int elapsedMs) {
    AIChatPanel* p = PanelOf(win);
    if (!p || !p->autoSelect.Tick(elapsedMs)) {
        return;
    }
    ScanAIChatSessions(win, AIChatScanMode::AutoSelect);
    AppShellInvalidate(win);
}

gp::El* AIChatPanelBuild(MainWindow* win, gp::Ctx* cx) {
    AIChatPanel* p = PanelOf(win);
    AIChatProvider* provider = p ? CurrentProvider(win) : nullptr;
    if (!p || !win->uiState.aiChatVisible || !provider) {
        return nullptr;
    }
    if (!gAIChatView.IsValid()) {
        gAIChatView = gp::EntityNewState<AIChatView>(cx->app);
    }
    auto* view = (AIChatView*)gp::EntityGet(cx->app, gAIChatView.id);
    view->win = win;

    if (!p->initialized) {
        p->initialized = true;
        ApplyAIChatSettingsToUI(win);
    }
    // the drop-downs report a change through an entity subscription; polling
    // them here is what the port's dialogs do too
    if (p->sessionSel.PollChanged(cx->app)) {
        OnSessionComboChange(win, p->sessionSel.sel);
    }
    if (p->modelSel.PollChanged(cx->app) || p->optionSel.PollChanged(cx->app)) {
        SyncAIChatSettingsFromUI(win);
    }

    const gp::Theme& th = gp::ThemeNow(cx->app);
    bool supported = IsAIChatSupportedForTab(win->CurrentTab());
    auto* st = GetTabState(win->CurrentTab(), win->aiChatProvider);
    bool working = AIChatIsWorking(win);
    bool enableInput = supported && !working;
    p->input->onChange = gp::ListenTo(gAIChatView, &AIChatView::OnInput);
    gp::InputSetPlaceholder(p->input, ToGpui(AIChatInputHint(supported, working)));

    gp::El* col = gp::Div(cx->a)->FlexCol()->SizeFull()->Gap(4)->Pad(4)->Bg(th.tokens.background);

    // header: the title and a close button, as every other pane in the port
    gp::El* header = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->ItemsCenter()->Gap(4);
    header->Child(gp::TextEl(cx->a, GpuiDup(cx->a, PanelTitleTemp(win, provider)))
                      ->Font(13)
                      ->Bold()
                      ->Flex1()
                      ->MinW(0)
                      ->Truncate()
                      ->Fg(th.foreground));
    header->Child(gpc::Button::New(cx, GStrL("aichat-close"))
                      ->Label(GStrL("\xc3\x97"))
                      ->Ghost()
                      ->Compact()
                      ->WithSize(gp::UiSize::Small)
                      ->OnClick(gp::ListenTo(gAIChatView, &AIChatView::OnClose))
                      ->IntoEl());
    col->Child(header);

    col->Child(p->sessionSel.Build(cx, StrL("aichat-session"), gp::kFill, !enableInput));

    col->Child(BuildMessages(p, cx, provider));

    // Enter sends, Shift+Enter inserts a line break; Stop appears while working
    gp::El* inputRow = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Gap(4);
    inputRow->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(EditStyle(
        cx, gpc::Textarea::New(cx, GStrL("aichat-input"), p->input)->Rows(3)->Disabled(!enableInput)->IntoEl(),
        p->input, EditLook::Frame)));
    if (working) {
        gp::El* buttons = gp::Div(cx->a)->FlexCol()->Gap(4);
        buttons->Child(gpc::Button::New(cx, GStrL("aichat-stop"))
                           ->Label(GpuiDup(cx->a, AIChatStopLabel(st)))
                           ->WithSize(gp::UiSize::Small)
                           ->OnClick(gp::ListenTo(gAIChatView, &AIChatView::OnStop))
                           ->IntoEl());
        inputRow->Child(buttons);
    }
    col->Child(inputRow);

    // the options row: model, effort / sandbox, the provider's flag
    gp::El* optionsRow = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->ItemsCenter()->Gap(4);
    bool custom = provider->backend == AIChatBackend::CustomAPI;
    if (custom && len(p->modelSel.titles) < 2) {
        Str model = len(p->modelSel.titles) ? p->modelSel.SelText() : Tr("No model set");
        optionsRow->Child(gp::TextEl(cx->a, GpuiDup(cx->a, model))->Flex1()->MinW(0)->Truncate()->Fg(th.foreground));
    } else {
        optionsRow->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(
            p->modelSel.Build(cx, StrL("aichat-model"), gp::kFill, !enableInput)));
    }
    if (custom && CanConfigureCustomAI()) {
        optionsRow->Child(DlgGhostButton(cx, GStrL("custom-ai-settings"), Tr("Settings..."),
                                         gp::ListenTo(gAIChatView, &AIChatView::OnSettings), !enableInput));
    } else {
        optionsRow->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(
            p->optionSel.Build(cx, StrL("aichat-option"), gp::kFill, !enableInput)));
    }
    col->Child(optionsRow);
    if (custom) {
        AIContext mode = GetAIContext(st);
        for (int i = 0; i < 4; i += 2) {
            gp::El* row = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0();
            for (int j = i; j < i + 2; j++) {
                auto* radio = gpc::Radio::New(cx, GpuiDup(cx->a, fmt("aichat-context-%d", j)))
                                  ->Label(ToGpui(AIContextLabel((AIContext)j)))
                                  ->Checked(mode == (AIContext)j)
                                  ->Disabled(!enableInput)
                                  ->WithSize(gp::UiSize::Small)
                                  ->OnClick(gp::ListenTo(gAIChatView, &AIChatView::OnContext, (int64_t)j))
                                  ->IntoEl();
                row->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(radio));
            }
            col->Child(row);
        }
        if (mode == AIContext::Range) {
            if (!str::Eq(FromGpui(gp::InputValue(p->range)), st->apiRange)) {
                gp::InputSetValue(p->range, ToGpui(st->apiRange));
            }
            p->range->onChange = gp::ListenTo(gAIChatView, &AIChatView::OnRange);
            col->Child(
                gpc::Input::New(cx, GStrL("aichat-range"), p->range)->W(gp::kFill)->Disabled(!enableInput)->IntoEl());
        }
    } else {
        col->Child(gpc::Checkbox::New(cx, GStrL("aichat-flag"))
                       ->Label(ToGpui(Tr(provider->checkboxLabel)))
                       ->Checked(p->flagChecked)
                       ->Disabled(!enableInput)
                       ->OnClick(gp::ListenTo(gAIChatView, &AIChatView::OnFlag))
                       ->IntoEl());
    }

    // the splitter goes on the left edge: the panel is on the right of the frame
    // (both are the other way round in a right-to-left UI)
    gp::El* row = gp::Div(cx->a)->FlexRow()->H(gp::kFill)->W((float)AIChatPanelDx(win))->Shrink0();
    row->Child(gp::Div(cx->a)
                   ->W((float)kSplitterDx)
                   ->H(gp::kFill)
                   ->Shrink0()
                   ->Bg(th.border)
                   ->Cursor(gp::CursorKind::ColResize)
                   ->PathClick(GStrL("aichat-splitter"))
                   ->OnDrag(GStrL("sumatra-aichat-splitter"))
                   ->OnDragMove(gp::ListenTo(gAIChatView, &AIChatView::OnSplitterDrag))
                   ->OnMouseUp(gp::ListenTo(gAIChatView, &AIChatView::OnSplitterUp))
                   ->OnMouseUpOut(gp::ListenTo(gAIChatView, &AIChatView::OnSplitterUp)));
    row->Child(gp::Div(cx->a)->FlexCol()->Flex1()->MinW(0)->H(gp::kFill)->Child(col));
    return row;
}

TempStr AIChatPanelStateTemp(MainWindow* win) {
    str::Builder out;
    AIChatPanel* p = PanelOf(win);
    if (!p) {
        out.Append(StrL("panel=none\n"));
        return ToStrTemp(out);
    }
    AIChatProvider* provider = CurrentProvider(win);
    out.Append(fmt("visible=%d provider=%d dx=%d\n", win->uiState.aiChatVisible ? 1 : 0, win->aiChatProvider,
                   AIChatPanelDx(win)));
    out.Append(fmt("messages=%d\n", len(p->msgs)));
    if (provider) {
        out.Append(fmt("title=%s\n", PanelTitleTemp(win, provider)));
        if (provider->backend == AIChatBackend::CustomAPI) {
            auto* st = GetTabState(win->CurrentTab(), win->aiChatProvider);
            out.Append(fmt("context=%s\n", AIContextLabel(GetAIContext(st))));
        } else {
            out.Append(fmt("checkbox=%s checked=%d\n", provider->checkboxLabel, p->flagChecked ? 1 : 0));
        }
    }
    out.Append(
        fmt("session=%d model=%s option=%s\n", p->sessionSel.sel, p->modelSel.SelText(), p->optionSel.SelText()));
    out.Append(fmt("working=%d supported=%d\n", AIChatIsWorking(win) ? 1 : 0,
                   IsAIChatSupportedForTab(win->CurrentTab()) ? 1 : 0));
    return ToStrTemp(out);
}
