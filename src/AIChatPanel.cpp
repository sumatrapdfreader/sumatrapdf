/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// the AI chat sidebar: a single panel shared by all providers (Claude Code,
// Grok Build, OpenAI Codex). Everything backend-specific comes from
// AIChatProvider (see AIChatCommon.h); this file owns the UI and the
// process/stream plumbing.

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/File.h"
#include "base/Win.h"
#include "base/UITask.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"
#include "gui/win/WebView.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "AppSettings.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "SumatraPDF.h"
#include "SumatraDialogs.h"
#include "SvgIcons.h"
#include "Translations.h"
#include "Theme.h"
#include "DarkMode.h"
#include "EmbeddedResources.h"

#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "AIChatPanelCommon.h"
#include "AIChatAPI.h"

// timer ids on hwndAiChatBox
constexpr UINT_PTR kTimerAutoSelectSession = 42;
constexpr UINT_PTR kTimerWebViewSize = 43;

// Serve only the chat page and its bundled dependencies on the provider's
// virtual host. WebView2 copies each response and frees its owned data.
static bool AIChatGetResource(void* ctx, Str path, WebViewResourceResult* res) {
    auto* provider = (AIChatProvider*)ctx;
    if (AIChatPathIs(path, StrL("index.html")) || str::Eq(path, StrL("/"))) {
        Str html = str::Dup(AIChatFormatChatHtmlTemp(provider->virtualHost, BgColorForProvider(provider)));
        res->data = (const u8*)html.s;
        res->dataLen = len(html);
        res->contentType = str::Dup(StrL("text/html; charset=utf-8"));
        return true;
    }
    for (Str name : {StrL("markdown-it.min.js"), StrL("temml.min.js"), StrL("temml.css")}) {
        if (!AIChatPathIs(path, name)) {
            continue;
        }
        int size = 0;
        res->data = GetEmbeddedFileData(name, &size);
        if (!res->data) {
            return false;
        }
        res->dataLen = size;
        res->contentType = str::Dup(str::EndsWith(name, StrL(".css")) ? StrL("text/css") : StrL("text/javascript"));
        return true;
    }
    return false;
}

// --- WebView helpers ---

// Execute JS on the WebView AND record it in the current tab's chat log
void WebViewEval(MainWindow* win, Str js, bool record) {
    if (win->aiChatWebView && win->aiChatWebViewReady) {
        win->aiChatWebView->Eval(js);
    }
    if (record) {
        AIChatTabState* st = GetTabState(win->CurrentTab(), win->aiChatProvider);
        if (st) {
            st->chatLog.Append(js);
            st->chatLog.AppendChar('\n');
        }
    }
}

// Replay a tab's chat log into the WebView
static void ReplayChatLog(MainWindow* win, AIChatTabState* st) {
    if (!st || len(st->chatLog) == 0) {
        return;
    }
    if (!win->aiChatWebView || !win->aiChatWebViewReady) {
        return;
    }
    // the log is newline-separated JS commands
    Str log = ToStr(st->chatLog);
    Str rest = log;
    Str line;
    while (str::NextLine(rest, line, rest)) {
        if (len(line) > 0) {
            win->aiChatWebView->Eval(str::DupTemp(line));
        }
    }
}

// --- Panel title ---

static void UpdateAIChatPanelTitle(MainWindow* win, int labelDx) {
    AIChatProvider* p = CurrentProvider(win);
    if (!win || !win->aiChatLabel || !p) {
        return;
    }
    Str docName = Tr("document");
    WindowTab* tab = win->CurrentTab();
    if (tab && !tab->IsAboutTab() && tab->filePath) {
        Str title = tab->GetTabTitle();
        if (len(title) > 0) {
            docName = title;
        }
    }

    PlatformFont* font = win->aiChatLabel->font;
    if (!font) {
        font = GetDefaultGuiFont(true, false);
    }
    if (labelDx <= 0 && win->hwndAiChatBox) {
        labelDx = HwndClientRect(win->hwndAiChatBox).dx;
    }
    int maxDx = AIChatLabelMaxTextDx(labelDx);
    TempStr label = AIChatFitPanelTitleTemp(font, p->TitleTemp(), docName, maxDx);
    win->aiChatLabel->SetText(label);
}

// --- Layout ---

static void LayoutAIChatBox(MainWindow* win) {
    if (!win->aiChatLayout) {
        return;
    }
    Rect rc = HwndClientRect(win->hwndAiChatBox);
    if (rc.dx <= 0 || rc.dy <= 0) {
        return;
    }

    UpdateAIChatPanelTitle(win, rc.dx);
    LayoutTreeToSize(win->hwndAiChatBox, win->aiChatLayout, {rc.dx, rc.dy}, &win->aiChatRoot);

    // the webview is created lazily so it's not part of the layout; a flex
    // spacer reserves its area and we position it into the spacer's bounds
    if (win->aiChatWebView) {
        Rect wr = win->aiChatWebViewSlot->lastBounds;
        MoveWindow(win->aiChatWebView->hwnd, wr.x, wr.y, wr.dx, wr.dy, TRUE);
        // defer UpdateWebviewSize during rapid WM_SIZE to avoid WebView2 put_Bounds freeze
        KillTimer(win->hwndAiChatBox, kTimerWebViewSize);
        SetTimer(win->hwndAiChatBox, kTimerWebViewSize, 50, nullptr);
    }
}

// The panel itself stays left-to-right, like the sidebar's: it holds a browser,
// and its rows reverse their own children.
void UpdateAIChatPanelRtl(MainWindow* win, bool rtl) {
    if (!win->hwndAiChatBox) {
        return;
    }
    HwndSetRtl(win->hwndAiChatBox, false);
    HWND browser = win->aiChatWebView ? win->aiChatWebView->hwnd : nullptr;
    for (HWND h = GetWindow(win->hwndAiChatBox, GW_CHILD); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (h != browser) {
            HwndSetRtlTree(h, rtl);
        }
    }
    LayoutSetRtl(win->aiChatLayout, rtl);
    LayoutAIChatBox(win);
}

// --- Session combo ---

void AIChatSetSessionItems(MainWindow* win, StrVec& items, int sel) {
    if (!win->aiChatSessionCombo) {
        return;
    }
    win->aiChatSessionCombo->SetItems(items);
    CbSetCurrentSelection(win->aiChatSessionCombo, sel);
}

static void OnCustomAISettings(MainWindow* win) {
    ShowCustomAISettings(win->hwndFrame);
}

static void OnSessionComboChange(MainWindow* win) {
    AIChatProvider* p = CurrentProvider(win);
    if (!p) {
        return;
    }
    int sel = CbGetCurrentSelection(win->aiChatSessionCombo);

    WindowTab* tab = win->CurrentTab();
    AIChatTabState* st = GetTabState(tab, win->aiChatProvider);
    if (!tab || len(tab->filePath) == 0 || !st) {
        return;
    }

    if (sel == 0) {
        // "New Session" — clear current session
        AIChatLog(p->logger, StrL("session"), StrL("new"));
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
    AIChatLog(p->logger, StrL("session"), sessionId);
    str::ReplaceWithCopy(&st->sessionId, sessionId);
    st->chatLog.Reset();
    AIChatResetAPI(st);
    WebViewClearChat(win);
    // LoadSessionHistory writes to the webview which rebuilds chatLog
    p->LoadSessionHistory(win, st->sessionId, path::GetDirTemp(tab->filePath));
}

// --- Settings <-> UI ---

static void PopulateModelCombo(MainWindow* win, AIChatProvider* p) {
    StrVec models;
    p->BuildModelsList(models);
    bool isAPI = p->backend == AIChatBackend::CustomAPI;
    bool showLabel = isAPI && len(models) < 2;
    win->aiChatModelCombo->SetIsVisible(!showLabel);
    win->aiChatModelLabel->SetIsVisible(showLabel);
    if (showLabel) {
        Str text = len(models) ? models[0] : Tr("No model set");
        win->aiChatModelLabel->SetText(text);
        win->aiChatModelLabel->SetTooltip(text);
    }
    StrVec items;
    for (int i = 0; i < len(models); i++) {
        items.Append(isAPI ? models[i] : AIChatModelDisplayNameTemp(models[i], {}));
    }
    win->aiChatModelCombo->SetItems(items);
}

// Apply persisted settings to the UI controls
static void ApplyAIChatSettingsToUI(MainWindow* win) {
    AIChatProvider* p = CurrentProvider(win);
    if (!p) {
        return;
    }
    if (win->aiChatModelCombo) {
        PopulateModelCombo(win, p);
        StrVec models;
        p->BuildModelsList(models);
        Str model = AIChatResolveModel(models, p->GetModel(), p->defaultModel);
        int modelIdx = AIChatFindModelInList(models, model);
        if (modelIdx < 0 && len(models) > 0) {
            modelIdx = 0;
        }
        CbSetCurrentSelection(win->aiChatModelCombo, modelIdx);
    }
    if (win->aiChatOptionCombo) {
        int optionIdx = p->GetOption();
        if (optionIdx < 0 || optionIdx >= p->optionCount) {
            optionIdx = p->optionDefault;
        }
        CbSetCurrentSelection(win->aiChatOptionCombo, optionIdx);
    }
    if (win->aiChatCheckbox) {
        win->aiChatCheckbox->SetIsChecked(p->GetFlag());
    }
}

// a provider's model list arrived after its panel was built; keeps the
// picked model, which is only saved on send
void AIChatModelsChanged(AIChatProvider* p) {
    for (MainWindow* win : gWindows) {
        if (!win->aiChatModelCombo || CurrentProvider(win) != p) {
            continue;
        }
        bool isAPI = p->backend == AIChatBackend::CustomAPI;
        Str cur = isAPI ? p->GetModel() : HwndGetTextTemp(win->aiChatModelCombo->hwnd);
        PopulateModelCombo(win, p);
        StrVec models;
        p->BuildModelsList(models);
        int idx = AIChatFindModelInList(models, cur);
        if (idx < 0) {
            Str model = AIChatResolveModel(models, p->GetModel(), p->defaultModel);
            idx = std::max(AIChatFindModelInList(models, model), 0);
        }
        CbSetCurrentSelection(win->aiChatModelCombo, idx);
        if (isAPI) {
            LayoutAIChatBox(win);
        }
    }
}

// Read current settings from UI controls and save
static void SyncAIChatSettingsFromUI(MainWindow* win) {
    AIChatProvider* p = CurrentProvider(win);
    if (!p) {
        return;
    }
    if (win->aiChatModelCombo) {
        StrVec models;
        p->BuildModelsList(models);
        int sel = AIChatFindModelInList(models, HwndGetTextTemp(win->aiChatModelCombo->hwnd));
        if (sel >= 0) {
            p->SetModel(models[sel]);
        }
    }
    if (win->aiChatOptionCombo) {
        p->SetOption(CbGetCurrentSelection(win->aiChatOptionCombo));
    }
    if (win->aiChatCheckbox) {
        p->SetFlag(win->aiChatCheckbox->IsChecked());
    }
    AIChatUpdateSidebarDx(win, win->aiChatDx, false);
    ScheduleSaveSettings();
}

// --- Working state ---

static void OnContextChanged(MainWindow* win) {
    auto* st = GetTabState(win->CurrentTab(), win->aiChatProvider);
    for (int i = 0; i < dimofi(win->aiChatContext); i++) {
        if (win->aiChatContext[i]->IsChecked()) {
            SetAIContext(st, (AIContext)i);
            break;
        }
    }
    UpdateAIChatPanelForCurrentTab(win);
    if (win->aiChatRange->IsVisible()) SetFocus(win->aiChatRange->hwnd);
}

static void OnRangeChanged(MainWindow* win) {
    if (win->aiChatProvider == (int)AIChatBackend::CustomAPI) {
        SetAIPageRange(GetTabState(win->CurrentTab(), win->aiChatProvider), win->aiChatRange->GetTextTemp());
    }
}

void UpdateAIChatPanelForCurrentTab(MainWindow* win) {
    if (!win || !win->hwndAiChatBox) {
        return;
    }
    WindowTab* tab = win->CurrentTab();
    AIChatTabState* st = GetTabState(tab, win->aiChatProvider);
    bool supported = IsAIChatSupportedForTab(tab);
    bool working = supported && st && (st->process != nullptr || st->apiRequest != nullptr);
    bool enableInput = supported && !working;

    if (win->aiChatInput) {
        EnableWindow(win->aiChatInput->hwnd, enableInput);
        SendMessageW(win->aiChatInput->hwnd, EM_SETCUEBANNER, TRUE,
                     (LPARAM)CWStrTemp(AIChatInputHint(supported, working)));
    }
    if (win->aiChatSessionCombo) {
        EnableWindow(win->aiChatSessionCombo->hwnd, enableInput);
    }
    if (win->aiChatModelCombo) {
        EnableWindow(win->aiChatModelCombo->hwnd, enableInput);
    }
    if (win->aiChatOptionCombo) {
        bool bypass =
            win->aiChatProvider == (int)AIChatBackend::Codex && win->aiChatCheckbox && win->aiChatCheckbox->IsChecked();
        EnableWindow(win->aiChatOptionCombo->hwnd, enableInput && !bypass);
    }
    if (win->aiChatSettingsBtn) {
        win->aiChatSettingsBtn->SetIsEnabled(enableInput);
        win->aiChatSettingsBtn->SetTooltip(Tr("Settings..."));
        if (win->aiChatModelLabel->IsVisible() && len(win->aiChatModelCombo->items) == 0) {
            win->aiChatModelLabel->SetText(Tr("No model set"));
            win->aiChatModelLabel->SetTooltip(Tr("No model set"));
        }
    }
    if (win->aiChatCheckbox) {
        bool custom = win->aiChatProvider == (int)AIChatBackend::CustomAPI;
        win->aiChatCheckbox->SetIsVisible(!custom);
        AIContext mode = custom ? GetAIContext(st) : AIContext::None;
        for (int i = 0; i < dimofi(win->aiChatContext); i++) {
            auto* radio = win->aiChatContext[i];
            radio->SetIsVisible(custom);
            radio->SetIsEnabled(enableInput);
            radio->SetIsChecked(mode == (AIContext)i);
            HwndSetText(radio->hwnd, AIContextLabel((AIContext)i));
        }
        auto* range = win->aiChatRange;
        range->SetIsVisible(mode == AIContext::Range);
        range->SetIsEnabled(enableInput);
        if (mode == AIContext::Range && !str::Eq(range->GetTextTemp(), st->apiRange)) {
            range->SetText(st->apiRange);
        }
        EnableWindow(win->aiChatCheckbox->hwnd, enableInput);
        AIChatProvider* p = CurrentProvider(win);
        if (p) {
            HwndSetText(win->aiChatCheckbox->hwnd, Tr(p->checkboxLabel));
        }
    }
    if (win->aiChatStopBtn) {
        win->aiChatStopBtn->SetText(AIChatStopLabel(st));
        win->aiChatStopBtn->SetIsVisible(working);
        win->aiChatStopBtn->SetIsEnabled(working);
    }
    LayoutAIChatBox(win);
}

// --- Stream updates (posted from the reader thread) ---

void OnAIChatFinished(MainWindow* win, AIChatProvider* p, AIChatTabState* st, bool isActiveTab) {
    if (st && st->process) {
        if (WaitForSingleObject(st->process, 0) == WAIT_OBJECT_0) {
            DWORD exitCode = 0;
            GetExitCodeProcess(st->process, &exitCode);
            AIChatLog(p->logger, StrL("exit"), fmt("%lu", exitCode));
        }
        st->CloseProcess(p->terminateOnFinish);
    }
    if (isActiveTab) {
        WebViewFlushBlock(win);
        UpdateAIChatPanelForCurrentTab(win);
        ScanAIChatSessions(win, AIChatScanMode::Populate);
    }
}

// the window may be gone by the time an update arrives: look it up again
MainWindow* AIChatUpdateWindow(HWND hwndFrame, MainWindow*) {
    return AIChatFindMainWindowByFrame(hwndFrame);
}

bool AIChatPanelShown(MainWindow* win) {
    return win->hwndAiChatBox != nullptr;
}

void AIChatUpdateApplied(MainWindow*) {}

// --- Reader thread ---

struct AIChatReadThreadCtx {
    HANDLE hReadPipe = nullptr;
    AIChatStreamCtx stream;
};

static void AIChatReadThread(AIChatReadThreadCtx* ctx) {
    HANDLE hPipe = ctx->hReadPipe;
    AIChatProvider* p = GetAIChatProvider(ctx->stream.providerId);

    // Most SSE/provider lines are well under 4KB; grow to heap for rare large lines.
    char lineScratch[4096]{};
    str::Builder lineBuf;
    lineBuf.UseExternalBuffer(Str(lineScratch, sizeofi(lineScratch)));
    constexpr int kMaxProviderLineSize = 1024 * 1024;
    bool lineTooLong = false;
    char buf[4096];
    DWORD bytesRead;

    while (ReadFile(hPipe, buf, sizeof(buf) - 1, &bytesRead, nullptr) && bytesRead > 0) {
        buf[bytesRead] = 0;
        for (DWORD i = 0; i < bytesRead; i++) {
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

    CloseHandle(hPipe);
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
    raw.Reserve(4096);
    bool exited = AIChatReadUntilExit(launch.hReadPipe, launch.hProcess, 5 * 60 * 1000, raw);
    launch.hReadPipe = nullptr;
    if (!exited) {
        TerminateProcess(launch.hProcess, 1);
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
    Str out = ToStr(raw);
    int off = 0;
    while (off < out.len) {
        int start = off;
        while (off < out.len && out.s[off] != '\n' && out.s[off] != '\r') {
            off++;
        }
        if (off > start) {
            TempStr line = str::DupTemp(Str(out.s + start, off - start));
            AIChatLog(p->logger, StrL("<<<"), line);
            p->ParseStreamLine(line, &ctx);
        }
        while (off < out.len && (out.s[off] == '\n' || out.s[off] == '\r')) {
            off++;
        }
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
    AIChatProvider* p = CurrentProvider(win);
    if (!p || !win->aiChatInput) {
        return;
    }
    if (!IsAIChatSupportedForTab(win->CurrentTab())) {
        return;
    }
    HWND hwndInput = win->aiChatInput->hwnd;
    int inputLen = HwndGetTextLen(hwndInput);
    if (inputLen == 0) {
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

    TempWStr inputW = HwndGetTextWTemp(hwndInput);
    TempStr input = ToUtf8Temp(inputW);
    HwndSetText(hwndInput, StrL(""));

    WebViewAddUser(win, input);

    bool isNewSession = len(st->sessionId) == 0;
    if (isNewSession && p->generatesSessionId) {
        str::ReplaceWithCopy(&st->sessionId, AIChatGenerateSessionIdTemp());
    }

    Str filePath = tab->filePath;
    TempStr dir = path::GetDirTemp(filePath);

    // sync and save settings from UI
    SyncAIChatSettingsFromUI(win);

    StrVec models;
    p->BuildModelsList(models);
    Str model = AIChatResolveModel(models, p->GetModel(), p->defaultModel);
    int optionIdx = p->GetOption();
    if (optionIdx < 0 || optionIdx >= p->optionCount) {
        optionIdx = p->optionDefault;
    }

    if (p->backend == AIChatBackend::CustomAPI) {
        AIChatStartAPI(win, input, model);
        return;
    }

    TempStr exePath = p->FindExecutableTemp();
    if (len(exePath) == 0) {
        AIChatLog(p->logger, StrL("error"), fmt("Cannot find %s executable", p->exeName));
        WebViewAddError(win, fmt(Tr("Cannot find %s. Is %s installed?").s, p->exeName, p->name));
        UpdateAIChatPanelForCurrentTab(win);
        return;
    }

    AIChatLog(p->logger, StrL(">>> user"), input);
    AIChatLog(p->logger, StrL(">>> session"),
              fmt("%s (%s)", st->sessionId ? st->sessionId : kAIChatPendingSessionId(),
                  Str(isNewSession ? "new" : "resume")));
    AIChatLog(p->logger, StrL(">>> cwd"), dir);

    AIChatCmdArgs args;
    args.exePath = exePath;
    args.model = model;
    args.sessionId = st->sessionId;
    args.filePath = filePath;
    args.dir = dir;
    // Raw user text; providers quote with QuoteCmdLineArgTemp when building the
    // CreateProcessW command line (naive " -> \" is not enough on Windows).
    args.escapedInput = input;
    args.option = optionIdx;
    args.flag = p->GetFlag();
    args.isNewSession = isNewSession;
    TempStr cmdLine = p->BuildCmdLineTemp(args);

    AIChatLog(p->logger, StrL(">>> cmd"), cmdLine);

    AIChatProcessLaunchResult launch;
    if (!AIChatLaunchProcessWithStdoutPipe(cmdLine, dir, &launch, st)) {
        AIChatLog(p->logger, StrL("error"), fmt("Failed to launch %s process", p->exeName));
        WebViewAddError(win, fmt(Tr("Failed to launch %s. Is it installed and in PATH?").s, p->exeName));
        UpdateAIChatPanelForCurrentTab(win);
        return;
    }

    st->process = launch.hProcess;
    UpdateAIChatPanelForCurrentTab(win);
    AIChatLog(p->logger, StrL(">>> start"), fmt("pid %lu", launch.processId));

    auto* ctx = new AIChatReadThreadCtx();
    ctx->hReadPipe = launch.hReadPipe;
    ctx->stream.hwndFrame = win->hwndFrame;
    ctx->stream.providerId = win->aiChatProvider;
    ctx->stream.sessionId = str::Dup(st->sessionId ? st->sessionId : kAIChatPendingSessionId());
    st->turnId = AIChatNewTurnId();
    ctx->stream.turnId = st->turnId;
    RunAsync(MkFunc0(AIChatReadThread, ctx), StrL("AIChatReadThread"));
}

static void OnStopAIChat(MainWindow* win) {
    StopAIChat(win);
    EditSetFocus(win->aiChatInput);
}

// --- WndProcs ---

static LRESULT CALLBACK WndProcAIChatInput(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR /*idSubclass*/,
                                           DWORD_PTR data) {
    MainWindow* win = (MainWindow*)data;
    if (msg == WM_KEYDOWN && wp == VK_RETURN && !IsShiftPressed()) {
        SendAIChatMessage(win);
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void CloseAIChatPanelFromLabel(MainWindow* win);

static LRESULT CALLBACK WndProcAIChatBox(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR /*idSubclass*/,
                                         DWORD_PTR data) {
    MainWindow* win = (MainWindow*)data;
    if (!win) {
        return DefSubclassProc(hwnd, msg, wp, lp);
    }

    LRESULT res = TryReflectMessages(hwnd, msg, wp, lp);
    if (res) {
        return res;
    }

    // the panel header (label + close button) is a virtual control tree, so
    // this window paints it (background included) and hands it its input
    if (VirtHostOnMessage(hwnd, win->aiChatRoot, msg, wp, lp, res, ThemeControlBackgroundColor())) {
        return res;
    }

    switch (msg) {
        case WM_ERASEBKGND: {
            HDC hdc = (HDC)wp;
            HdcFillRect(hdc, HwndClientRect(hwnd), win->brControlBgColor);
            return TRUE;
        }
        case WM_CTLCOLORSTATIC: {
            HDC hdc = (HDC)wp;
            SetTextColor(hdc, ThemeWindowTextColor());
            SetBkMode(hdc, TRANSPARENT);
            return (LRESULT)win->brControlBgColor;
        }
        case WM_SIZE:
            LayoutAIChatBox(win);
            break;
        case WM_TIMER:
            if (wp == kTimerAutoSelectSession) {
                KillTimer(hwnd, kTimerAutoSelectSession);
                ScanAIChatSessions(win, AIChatScanMode::AutoSelect);
            } else if (wp == kTimerWebViewSize) {
                KillTimer(hwnd, kTimerWebViewSize);
                if (win->aiChatWebView) {
                    win->aiChatWebView->UpdateWebviewSize();
                }
            }
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

static void OnAIChatSplitterMove(VirtSplitter::MoveEvent* ev) {
    MainWindow* win = FindMainWindowByHwnd(ev->w->GetHwnd());
    if (!win) {
        return;
    }
    Point pcur = ev->ClientPos();
    Rect rFrame = HwndClientRect(win->hwndFrame);
    int dx = gSettings->sidebarOnOppositeSide ? pcur.x : rFrame.dx - pcur.x;
    if (dx < kAIChatMinDx || dx > rFrame.dx / 2) {
        ev->resizeAllowed = false;
        return;
    }
    if (ev->queryOnly) {
        return;
    }
    AIChatUpdateSidebarDx(win, dx, ev->finishedDragging);
    if (ev->finishedDragging) {
        ScheduleUiUpdate(win, kUiRelayout | kUiNoToolbars);
    }
}

// called from SumatraPDF.cpp for width change relayout
// reposition children and repaint after the container is moved/resized
void RelayoutAIChatPanel(MainWindow* win) {
    if (!win || !win->hwndAiChatBox || !win->uiState.aiChatVisible) {
        return;
    }
    LayoutAIChatBox(win);
    KillTimer(win->hwndAiChatBox, kTimerWebViewSize);
    if (win->aiChatWebView && win->aiChatWebViewReady) {
        win->aiChatWebView->UpdateWebviewSize();
    }
    RedrawWindow(win->hwndAiChatBox, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
    if (win->aiChatSplitter) {
        win->aiChatSplitter->Invalidate();
    }
}

// --- Lazy WebView2 init ---

// the per-process WebView2 data dirs the chat panels used. Every window's
// panel shares them (one WebView2 environment per process), so they are
// deleted when the process exits, not when a panel closes
static StrVec gAIChatWebViewDataDirs;

// how long to wait for the WebView2 browser process to let go of the files
constexpr int kDataDirDeleteTries = 20;
constexpr int kDataDirDeleteRetryMs = 50;

void DeleteAIChatWebViewDataDirs() {
    for (Str dir : gAIChatWebViewDataDirs) {
        for (int i = 0; i < kDataDirDeleteTries; i++) {
            dir::RemoveAll(dir);
            if (!dir::Exists(dir)) {
                break;
            }
            ::Sleep(kDataDirDeleteRetryMs);
        }
        if (dir::Exists(dir)) {
            logf("DeleteAIChatWebViewDataDirs: couldn't delete '%s'\n", dir);
        }
    }
    gAIChatWebViewDataDirs.Reset();
}

static void DeleteAIChatWebView(MainWindow* win) {
    delete win->aiChatWebView;
    win->aiChatWebView = nullptr;
    win->aiChatWebViewReady = false;
}

// WebView2 loads the chat HTML asynchronously, so appendText()/marked and the
// rest of the page's JS don't exist until the navigation finishes. Anything the
// app evals before then is lost (it only lands in st->chatLog). This fires when
// the page is actually loaded, so we (re)render the current tab's chat into it -
// replacing the old "wait 600ms and hope" timer.
static void OnAIChatWebViewNavigated(void* ctx, Str, bool) {
    MainWindow* win = (MainWindow*)ctx;
    if (!IsMainWindowValidAndNotClosing(win) || !win->hwndAiChatBox) {
        return;
    }
    if (win->aiChatWebView) {
        // only now does the page's JS exist to eval into
        win->aiChatWebViewReady = true;
        // the webview is created lazily, often before the panel has its final
        // size, leaving its window (and so the WebView2 controller) at 0x0. Now
        // that the page has loaded and the panel is laid out, re-run the layout
        // to move/size the webview into its slot and make its controller visible.
        win->aiChatWebView->SetControllerVisible(true);
        RelayoutAIChatPanel(win);
    }
    OnAIChatTabChanged(win);
}

// Only the embedded chat page can post link clicks to the host.
struct AIChatWebView : WebviewWnd {
    void OnBrowserMessage(Str msg) override {
        if (str::TrimPrefix(msg, StrL("chatLink:"))) {
            OpenAIChatLink((MainWindow*)events.ctx, msg);
        }
    }
};

static void EnsureWebViewReady(MainWindow* win) {
    if (win->aiChatWebView) {
        return;
    }
    if (!HasWebView()) {
        return;
    }
    AIChatProvider* p = CurrentProvider(win);
    if (!p) {
        return;
    }
    auto* webView = new AIChatWebView();
    webView->events.ctx = win;
    webView->events.navigationStarting = [](void*, Str url, bool newWindow) {
        return !newWindow && AIChatPathIs(url, StrL("index.html"));
    };
    webView->events.navigationCompleted = OnAIChatWebViewNavigated;
    TempStr localAppData = GetSpecialFolderTemp(CSIDL_LOCAL_APPDATA);
    // use unique data dir per process to avoid locking conflicts
    webView->dataDir =
        str::Dup(fmt("%s\\SumatraPDF\\%s_%d", localAppData, p->webViewDataDirPrefix, (int)GetCurrentProcessId()));
    AppendIfNotExists(&gAIChatWebViewDataDirs, webView->dataDir);
    wstr::Free(webView->resourceUriPrefix);
    webView->resourceUriPrefix = wstr::Dup(ToWStrTemp(p->virtualHost));
    webView->resourceProvider.ctx = p;
    webView->resourceProvider.getResource = AIChatGetResource;

    Rect rc = HwndClientRect(win->hwndAiChatBox);
    CreateWebViewArgs wvArgs;
    wvArgs.parent = win->hwndAiChatBox;
    wvArgs.pos = Rect(0, 0, rc.dx, rc.dy);
    webView->Create(wvArgs);

    if (webView->hwnd) {
        // set first: the navigated handler looks for it
        win->aiChatWebView = webView;
        TempStr url = fmt("%sindex.html", p->virtualHost);
        webView->Navigate(url);
        // make the webview visible, like the manual browser does; without this
        // the embedded controller stays hidden (isVisible defaults to false) and
        // the loaded page never paints
        webView->SetIsVisible(true);
        RelayoutAIChatPanel(win);
    } else {
        delete webView;
    }
}

// --- Provider switching ---

// reconfigure the panel's provider-specific parts: title, option combo
// items, checkbox label, model list and the webview (its chat colors and
// virtual host are provider-specific, so it's recreated on demand)
static void SetPanelProvider(MainWindow* win, int providerId) {
    if (win->aiChatProvider == providerId) {
        return;
    }
    AIChatProvider* p = GetAIChatProvider(providerId);
    if (!p) {
        return;
    }
    win->aiChatProvider = providerId;
    // Custom AI has only one protocol. Use its option slot for settings.
    bool showSettings = p->backend == AIChatBackend::CustomAPI && HasPermission(Perm::SavePreferences);
    win->aiChatOptionCombo->SetIsVisible(!showSettings);
    win->aiChatSettingsBtn->SetIsVisible(showSettings);
    if (win->aiChatCheckbox) {
        HwndSetText(win->aiChatCheckbox->hwnd, Tr(p->checkboxLabel));
    }
    if (win->aiChatOptionCombo) {
        StrVec options;
        for (int i = 0; i < p->optionCount; i++) {
            options.Append(Tr(p->optionItems[i]));
        }
        win->aiChatOptionCombo->SetItems(options);
    }
    ApplyAIChatSettingsToUI(win);
    UpdateAIChatPanelTitle(win, 0);
    DeleteAIChatWebView(win);
}

// --- Theme ---

// apply theme colors to the panel's native controls and, since the chat
// colors are baked into the WebView's html, recreate the WebView (the chat
// log is replayed into it once the new page has loaded)
void UpdateAIChatTheme(MainWindow* win) {
    if (!win || !win->hwndAiChatBox) {
        return;
    }
    Color bgCol = ThemeControlBackgroundColor();
    Color txtCol = ThemeWindowTextColor();
    if (win->aiChatSettingsBtn) {
        int dpi = win->frameDpi > 0 ? win->frameDpi : DpiGet();
        SetDlgButtonIcon(win->aiChatSettingsBtn, Str(gIconSettings), dpi);
    }
    if (win->aiChatInput) {
        win->aiChatInput->SetColors(txtCol, bgCol);
    }
    if (win->aiChatCheckbox) {
        win->aiChatCheckbox->SetColors(txtCol, bgCol);
        for (auto* radio : win->aiChatContext) radio->SetColors(txtCol, bgCol);
        win->aiChatRange->SetColors(txtCol, bgCol);
    }
    // the panel is created after the frame-wide dark mode pass, so its
    // controls (e.g. the checkbox) need their own subclass + theme pass
    DarkModeApplyToChildControls(win->hwndAiChatBox);
    if (win->aiChatWebView) {
        DeleteAIChatWebView(win);
        if (win->uiState.aiChatVisible) {
            EnsureWebViewReady(win);
            // the new webview's navigationCompleted callback replays the chat
            // once its page has loaded
        }
    }
    RedrawWindow(win->hwndAiChatBox, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

// --- Public API ---

void CreateAIChatPanel(MainWindow* win) {
    if (!IsAIChatAvailable()) {
        return;
    }
    HMODULE hmod = GetModuleHandle(nullptr);
    int dx = gSettings->sidebarDx;
    DWORD style = WS_CHILD | WS_CLIPCHILDREN;
    HWND parent = win->hwndFrame;
    win->hwndAiChatBox = CreateWindowExW(0, WC_STATIC, L"", style, 0, 0, dx, 0, parent, nullptr, hmod, nullptr);

    // the splitter is part of the frame's content row and outlives the panel;
    // we only take it over while the panel exists
    if (win->aiChatSplitter) {
        win->aiChatSplitter->SetIsVisible(false);
        win->aiChatSplitter->onMove = MkFunc1Void(OnAIChatSplitterMove);
    }

    PlatformFont* font = GetAppFont();

    // label
    PlatformFont* labelFont = GetAppSidebarLabelFont();
    auto header = NewLabelWithClose(win->hwndAiChatBox, labelFont, MkFunc0(CloseAIChatPanelFromLabel, win));
    win->aiChatLabel = header.label;
    win->aiChatHeader = header.box;

    // session combo
    {
        DropDown::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.font = font;
        args.isRtl = IsUIRtl();
        win->aiChatSessionCombo = new DropDown();
        win->aiChatSessionCombo->Create(args);
        win->aiChatSessionCombo->onSelectionChanged = MkFunc0(OnSessionComboChange, win);
    }

    // webview deferred
    win->aiChatWebView = nullptr;
    win->aiChatWebViewReady = false;

    // model combo
    {
        DropDown::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.font = font;
        args.isRtl = IsUIRtl();
        win->aiChatModelCombo = new DropDown();
        win->aiChatModelCombo->Create(args);
        win->aiChatModelLabel = NewVirtText({.font = font, .isRtl = IsUIRtl(), .ellipsis = true});
    }

    // effort / sandbox combo
    {
        DropDown::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.font = font;
        args.isRtl = IsUIRtl();
        win->aiChatOptionCombo = new DropDown();
        win->aiChatOptionCombo->Create(args);
    }

    // Custom AI settings replace the option combo.
    {
        auto* b = new VirtIconButton();
        b->name = StrL("custom-ai-settings");
        b->SetTooltip(Tr("Settings..."));
        b->SetFlag(vwfPrimaryClickOnly, true);
        b->onClick = MkFunc0(OnCustomAISettings, win);
        win->aiChatSettingsBtn = b;
    }

    // skip-permissions / always-approve / skip-sandbox checkbox
    {
        Checkbox::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.text = Tr("Skip Permissions");
        args.font = font;
        args.isRtl = IsUIRtl();
        win->aiChatCheckbox = new Checkbox();
        win->aiChatCheckbox->Create(args);
        win->aiChatCheckbox->onStateChanged = MkFunc0(UpdateAIChatPanelForCurrentTab, win);
    }

    for (int i = 0; i < dimofi(win->aiChatContext); i++) {
        auto* radio = NewDlgRadio(win->hwndAiChatBox, AIContextLabel((AIContext)i), font, false, i == 0);
        radio->onStateChanged = MkFunc0(OnContextChanged, win);
        radio->SetIsVisible(false);
        win->aiChatContext[i] = radio;
    }
    {
        Edit::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.font = font;
        args.withBorder = true;
        args.cueText = StrL("1-5,8,12-15");
        win->aiChatRange = new Edit();
        win->aiChatRange->Create(args);
        win->aiChatRange->onTextChanged = MkFunc0(OnRangeChanged, win);
        win->aiChatRange->SetIsVisible(false);
    }

    // stop button (hidden by default, shown when agent is working)
    {
        auto* b = NewThemedButton(win->hwndAiChatBox, Tr("Stop"), font, false);
        b->onClick = MkFunc0(OnStopAIChat, win);
        b->SetIsVisible(false);
        win->aiChatStopBtn = b;
    }

    // input box
    {
        Edit::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.isMultiLine = true;
        args.idealSizeLines = 3;
        args.withBorder = true;
        args.cueText = AIChatInputHint(true, false);
        args.font = font;
        win->aiChatInput = new Edit();
        win->aiChatInput->Create(args);
    }

    UINT_PTR inputSubclassId = NextSubclassId();
    SetWindowSubclass(win->aiChatInput->hwnd, WndProcAIChatInput, inputSubclassId, (DWORD_PTR)win);

    win->aiChatBoxSubclassId = NextSubclassId();
    SetWindowSubclass(win->hwndAiChatBox, WndProcAIChatBox, win->aiChatBoxSubclassId, (DWORD_PTR)win);

    // layout: label, session combo, webview area (flex), input row, options row
    {
        auto* inputRow = new HBox();
        inputRow->alignCross = CrossAxisAlign::Stretch;
        inputRow->AddChild(win->aiChatInput, 1);
        inputRow->AddChild(win->aiChatStopBtn);

        auto* optionsRow = new HBox();
        optionsRow->alignCross = CrossAxisAlign::CrossCenter;
        optionsRow->AddChild(win->aiChatModelCombo, 1);
        optionsRow->AddChild(win->aiChatModelLabel, 1);
        optionsRow->AddChild(new Spacer(2, 0));
        optionsRow->AddChild(win->aiChatOptionCombo, 1);
        optionsRow->AddChild(win->aiChatSettingsBtn);

        auto* vbox = new VBox();
        vbox->alignCross = CrossAxisAlign::Stretch;
        vbox->AddChild(win->aiChatHeader);
        vbox->AddChild(win->aiChatSessionCombo);
        win->aiChatWebViewSlot = new Spacer(0, 0);
        vbox->AddChild(win->aiChatWebViewSlot, 1);
        vbox->AddChild(inputRow);
        vbox->AddChild(new Spacer(0, 4));
        vbox->AddChild(optionsRow);
        // Keep the full permissions label visible even in a narrow panel.
        vbox->AddChild(win->aiChatCheckbox);
        for (int i = 0; i < dimofi(win->aiChatContext); i += 2) {
            auto* row = new HBox();
            row->AddChild(win->aiChatContext[i], 1);
            row->AddChild(win->aiChatContext[i + 1], 1);
            vbox->AddChild(row);
        }
        vbox->AddChild(win->aiChatRange);
        win->aiChatLayout = vbox;
    }
    UpdateAIChatPanelRtl(win, IsUIRtl());

    // initialize provider-specific parts (default: Claude)
    win->aiChatProvider = -1;
    SetPanelProvider(win, 0);

    AIChatApplySavedSidebarDx(win);
    UpdateAIChatTheme(win);
}

void UpdateAIChatDpi(MainWindow* win, int dpi) {
    if (!win || !win->hwndAiChatBox || dpi <= 0) {
        return;
    }
    PlatformFont* font = GetAppFontForDpi(dpi);
    PlatformFont* labelFont = GetAppSidebarLabelFontForDpi(dpi);
    win->aiChatLabel->font = labelFont;
    win->aiChatSessionCombo->SetFont(font);
    win->aiChatModelCombo->SetFont(font);
    win->aiChatModelLabel->font = font;
    win->aiChatOptionCombo->SetFont(font);
    win->aiChatCheckbox->SetFont(font);
    for (auto* radio : win->aiChatContext) radio->SetFont(font);
    win->aiChatRange->SetFont(font);
    win->aiChatInput->SetFont(font);
    win->aiChatStopBtn->font = font;
    SetDlgButtonIcon(win->aiChatSettingsBtn, Str(gIconSettings), dpi);
    int padY = DpiScaleByDpi(dpi, 5);
    int padX = DpiScaleByDpi(dpi, 12);
    win->aiChatStopBtn->textPadding = Insets{padY, padX, padY, padX};
    if (win->aiChatHeader && win->aiChatHeader->ChildrenCount() > 1) {
        ApplyLabelWithCloseDpi(win->aiChatLabel, AsVirtCloseButton(win->aiChatHeader->LayoutChildAt(1)), dpi);
    }
    RelayoutAIChatPanel(win);
    HwndInvalidate(win->hwndAiChatBox, true);
}

// close the panel for the current tab (label's close button)
static void CloseAIChatPanelFromLabel(MainWindow* win) {
    WindowTab* tab = win->CurrentTab();
    if (!tab) {
        return;
    }
    AIChatSetTabPanelOpen(tab, AIChatBackend::None);
    AIChatSyncPanelsToCurrentTab(win);
    ScheduleUiUpdate(win);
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
        logf("OnAIChatToggle: IsAIChatAvailable() returned false (HasWebView=false)\n");
        return;
    }
    if (!p->IsInstalled()) {
        logf("OnAIChatToggle: provider %s is not installed (exePath=%s)\n", p->name, p->FindExecutableTemp());
        AIChatNotInstalledDialogArgs args;
        args.windowTitle = p->TitleTemp();
        args.mainInstruction = p->NotInstalledInstructionTemp();
        args.docUri = p->docUri;
        AIChatShowNotInstalledDialog(args);
        return;
    }
    if (!win->hwndAiChatBox) {
        logf("OnAIChatToggle: win->hwndAiChatBox is null\n");
        return;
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
            logf("OnAIChatToggle: IsAIChatSupportedForTab returned false for tab (filePath=%s)\n", tab->filePath);
            return;
        }
        logf("OnAIChatToggle: opening panel for backend %d\n", (int)p->backend);
        AIChatSetTabPanelOpen(tab, p->backend);
    }
    AIChatSyncPanelsToCurrentTab(win);

    if (win->uiState.aiChatVisible) {
        SetPanelProvider(win, providerId);
        UpdateAIChatPanelTitle(win, 0);
        EnsureWebViewReady(win);
        UpdateAIChatPanelForCurrentTab(win);
        ScanAIChatSessions(win, AIChatScanMode::Populate);
        EditSetFocus(win->aiChatInput);
        // if the webview was recreated (provider change), its navigationCompleted
        // callback replays the chat once the new page has loaded
        // defer auto-select so SetHtml has time to load the page
        SetTimer(win->hwndAiChatBox, kTimerAutoSelectSession, 500, nullptr);
    }
    ScheduleUiUpdate(win);
}

// call when switching tabs to update session context
void OnAIChatTabChanged(MainWindow* win) {
    if (!win || !win->hwndAiChatBox) {
        return;
    }
    WindowTab* tab = win->CurrentTab();

    // the tab we switched to may have a different provider's panel open
    AIChatBackend open = AIChatGetTabPanelOpen(tab);
    if (win->uiState.aiChatVisible && open != AIChatBackend::None && (int)open != win->aiChatProvider) {
        SetPanelProvider(win, (int)open);
        EnsureWebViewReady(win);
    }

    UpdateAIChatPanelTitle(win, 0);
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

    // if tab has in-memory chat log, replay it (fast, includes current session)
    if (len(st->chatLog) > 0) {
        ReplayChatLog(win, st);
    } else if (tab->filePath && st->sessionId) {
        // fallback: load from disk
        AIChatProvider* p = CurrentProvider(win);
        TempStr dir = path::GetDirTemp(tab->filePath);
        p->LoadSessionHistory(win, st->sessionId, dir);
    }
}

void DestroyAIChatPanel(MainWindow* win) {
    win->aiChatWebViewReady = false;

    if (win->hwndAiChatBox) {
        KillTimer(win->hwndAiChatBox, kTimerAutoSelectSession);
        KillTimer(win->hwndAiChatBox, kTimerWebViewSize);
        if (win->aiChatBoxSubclassId) {
            RemoveWindowSubclass(win->hwndAiChatBox, WndProcAIChatBox, win->aiChatBoxSubclassId);
            win->aiChatBoxSubclassId = 0;
        }
    }

    WebviewWnd* webView = win->aiChatWebView;
    win->aiChatWebView = nullptr;
    delete webView;

    // deleting the layout deletes the controls in it
    delete win->aiChatLayout;
    win->aiChatLayout = nullptr;
    // the layout owns the virtual controls the root points at, so it goes first
    delete win->aiChatRoot;
    win->aiChatRoot = nullptr;
    win->aiChatHeader = nullptr;
    win->aiChatWebViewSlot = nullptr;
    win->aiChatLabel = nullptr;
    win->aiChatSessionCombo = nullptr;
    win->aiChatModelCombo = nullptr;
    win->aiChatModelLabel = nullptr;
    win->aiChatOptionCombo = nullptr;
    win->aiChatCheckbox = nullptr;
    for (auto& radio : win->aiChatContext) radio = nullptr;
    win->aiChatRange = nullptr;
    win->aiChatStopBtn = nullptr;
    win->aiChatSettingsBtn = nullptr;
    win->aiChatInput = nullptr;

    if (win->aiChatSplitter) {
        // owned by the frame's content row, so just park it
        win->aiChatSplitter->SetIsVisible(false);
        win->aiChatSplitter->onMove = {};
    }

    if (win->hwndAiChatBox) {
        DestroyWindow(win->hwndAiChatBox);
        win->hwndAiChatBox = nullptr;
    }
}
