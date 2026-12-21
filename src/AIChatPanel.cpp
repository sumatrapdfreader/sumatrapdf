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

// Extra per-window UI state kept local to avoid growing MainWindow.h
struct AIChatPanelUi {
    MainWindow* win = nullptr; // key only
    VirtButton* sendBtn = nullptr;
    Padding* headerPad = nullptr;
    Padding* sessionPad = nullptr;
    Padding* inputPad = nullptr;
    Padding* optPad = nullptr;
    WCHAR cueText[128]{};
};

static Vec<AIChatPanelUi*> gAIChatPanelUis;

static AIChatPanelUi* FindAIChatPanelUi(MainWindow* win) {
    for (AIChatPanelUi* ui : gAIChatPanelUis) {
        if (ui->win == win) {
            return ui;
        }
    }
    return nullptr;
}

static AIChatPanelUi* GetAIChatPanelUi(MainWindow* win) {
    AIChatPanelUi* ui = FindAIChatPanelUi(win);
    if (!ui) {
        ui = new AIChatPanelUi();
        ui->win = win;
        VecAppend(gAIChatPanelUis, ui);
    }
    return ui;
}

static void RemoveAIChatPanelUi(MainWindow* win) {
    AIChatPanelUi* ui = FindAIChatPanelUi(win);
    if (ui) {
        VecRemove(gAIChatPanelUis, ui);
        delete ui;
    }
}

/*
the providers' effort / sandbox choices (optionItems), translated when shown:
TrN("Low")
TrN("Medium")
TrN("High")
TrN("Max")
TrN("Read-only")
TrN("Workspace write")
TrN("Full access")
*/

static void PopulateOptionCombo(MainWindow* win, AIChatProvider* p) {
    if (!win->aiChatOptionCombo || !p || !p->optionItems) {
        return;
    }
    StrVec items;
    const char* s = p->optionItems;
    while (*s) {
        Str raw = Str(s);
        items.Append(trans::GetTranslation(raw));
        s += raw.len + 1;
    }
    win->aiChatOptionCombo->SetItems(items);
}

// The chat page and its markdown-it.min.js are both served to WebView2 from the
// provider's virtual host (https://<provider>/). NavigateToString/SetHtml does
// not reliably load in the current WebView2 runtime (the page stays blank),
// whereas Navigate() to a resource-served URL does - the same mechanism the
// in-app manual and CHM viewers use. markdown-it.min.js comes from IDR_EMBEDDED_PAK.
struct AIChatWebResources {
    u8* markdownJs = nullptr; // owned (malloc); from GetEmbeddedFileData
    int markdownJsLen = 0;
    Str html; // owned; the chat page HTML
};
static AIChatWebResources gAIChatWebResources;

static bool AIChatGetResource(void* ctx, Str path, WebViewResourceResult* res) {
    auto* r = (AIChatWebResources*)ctx;
    if (!r || !res || len(path) == 0) {
        return false;
    }
    if (AIChatPathIs(path, StrL("index.html")) || str::Eq(path, StrL("/")) || str::Eq(path, StrL(""))) {
        if (len(r->html) == 0) {
            return false;
        }
        res->data = (const u8*)r->html.s;
        res->dataLen = (size_t)r->html.len;
        res->contentType = str::Dup(StrL("text/html; charset=utf-8"));
        res->ownsData = false;
        return true;
    }
    if (r->markdownJs && r->markdownJsLen > 0 && AIChatPathIs(path, StrL("markdown-it.min.js"))) {
        res->data = r->markdownJs;
        res->dataLen = (size_t)r->markdownJsLen;
        res->contentType = str::Dup(StrL("text/javascript"));
        res->ownsData = false;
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

// --- Session combo ---

void AIChatSetSessionItems(MainWindow* win, StrVec& items, int sel) {
    if (!win->aiChatSessionCombo) {
        return;
    }
    win->aiChatSessionCombo->SetItems(items);
    CbSetCurrentSelection(win->aiChatSessionCombo, sel);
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
    StrVec items;
    for (int i = 0; i < len(models); i++) {
        items.Append(AIChatModelDisplayNameTemp(models[i], {}));
    }
    win->aiChatModelCombo->SetItems(items);
    if (ThemeIsWin11() && win->aiChatModelCombo->hwnd && win->aiChatModelCombo->font) {
        int dpi = DpiGetForHwnd(win->aiChatModelCombo->hwnd);
        int maxDx = 0;
        for (int i = 0; i < len(items); i++) {
            int dx = PlatformFontMeasureText(win->aiChatModelCombo->font, items[i]).dx;
            if (dx > maxDx) {
                maxDx = dx;
            }
        }
        int wantDx = maxDx + DpiScaleByDpi(dpi, 36 + 18);
        int curDx = HwndClientRect(win->aiChatModelCombo->hwnd).dx;
        SendMessageW(win->aiChatModelCombo->hwnd, CB_SETDROPPEDWIDTH, (WPARAM)std::max(wantDx, curDx), 0);
    } else if (win->aiChatModelCombo->hwnd) {
        SendMessageW(win->aiChatModelCombo->hwnd, CB_SETDROPPEDWIDTH, 0, 0);
    }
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
        TempStr cur = HwndGetTextTemp(win->aiChatModelCombo->hwnd);
        PopulateModelCombo(win, p);
        StrVec models;
        p->BuildModelsList(models);
        int idx = AIChatFindModelInList(models, cur);
        if (idx < 0) {
            Str model = AIChatResolveModel(models, p->GetModel(), p->defaultModel);
            idx = std::max(AIChatFindModelInList(models, model), 0);
        }
        CbSetCurrentSelection(win->aiChatModelCombo, idx);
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
        Str cue = AIChatInputHint(supported, working);
        SendMessageW(win->aiChatInput->hwnd, EM_SETCUEBANNER, TRUE, (LPARAM)CWStrTemp(cue));
        if (ThemeIsWin11()) {
            // also painted by PaintAIChatInputCue()
            AIChatPanelUi* ui = GetAIChatPanelUi(win);
            wcsncpy_s(ui->cueText, dimof(ui->cueText), CWStrTemp(cue), _TRUNCATE);
            InvalidateRect(win->aiChatInput->hwnd, nullptr, TRUE);
        }
        TempWStr cueW = ToWStrTemp(cue);
        AIChatPanelUi* ui = GetAIChatPanelUi(win);
        wcsncpy_s(ui->cueText, dimof(ui->cueText), cueW.s ? cueW.s : L"", _TRUNCATE);
        SendMessageW(win->aiChatInput->hwnd, EM_SETCUEBANNER, TRUE, (LPARAM)cueW.s);
        InvalidateRect(win->aiChatInput->hwnd, nullptr, TRUE);
    }
    if (win->aiChatSessionCombo) {
        EnableWindow(win->aiChatSessionCombo->hwnd, enableInput);
    }
    if (win->aiChatModelCombo) {
        EnableWindow(win->aiChatModelCombo->hwnd, enableInput);
    }
    if (win->aiChatOptionCombo) {
        EnableWindow(win->aiChatOptionCombo->hwnd, enableInput);
    }
    if (win->aiChatCheckbox) {
        EnableWindow(win->aiChatCheckbox->hwnd, enableInput);
        AIChatProvider* p = CurrentProvider(win);
        if (p) {
            HwndSetText(win->aiChatCheckbox->hwnd, Tr(p->checkboxLabel));
        }
    }
    if (AIChatPanelUi* ui = FindAIChatPanelUi(win); ui && ui->sendBtn) {
        bool showSend = ThemeIsWin11() && !working;
        ui->sendBtn->SetIsVisible(showSend);
        ui->sendBtn->SetIsEnabled(showSend && enableInput);
    }
    if (win->aiChatStopBtn) {
        win->aiChatStopBtn->SetText(Tr("Stop"));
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
        AIChatCloseProcess(&st->process, p->terminateOnFinish);
    }
    if (isActiveTab) {
        WebViewFlushBlock(win);
        SetAIChatWorking(win, false);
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
    SetAIChatWorking(win, true);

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
        SetAIChatWorking(win, false);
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
    if (!AIChatLaunchProcessWithStdoutPipe(cmdLine, dir, &launch)) {
        AIChatLog(p->logger, StrL("error"), fmt("Failed to launch %s process", p->exeName));
        WebViewAddError(win, fmt(Tr("Failed to launch %s. Is it installed and in PATH?").s, p->exeName));
        SetAIChatWorking(win, false);
        return;
    }

    st->process = launch.hProcess;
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

// --- WndProcs ---

static void PaintAIChatInputCue(HWND hwnd, MainWindow* win) {
    if (!ThemeIsWin11() || GetWindowTextLengthW(hwnd) != 0) {
        return;
    }
    AIChatPanelUi* ui = FindAIChatPanelUi(win);
    if (!ui || ui->cueText[0] == 0) {
        return;
    }
    HDC hdc = GetDC(hwnd);
    if (!hdc) {
        return;
    }
    RECT rc{};
    SendMessageW(hwnd, EM_GETRECT, 0, (LPARAM)&rc);
    bool rtl = HwndIsRtl(hwnd);
    if (rtl) {
        rc.right -= 2;
    } else {
        rc.left += 2;
    }
    HFONT hf = (HFONT)SendMessageW(hwnd, WM_GETFONT, 0, 0);
    HGDIOBJ oldFont = hf ? SelectObject(hdc, hf) : nullptr;
    SetBkMode(hdc, TRANSPARENT);
    Color bgCol = ThemeControlBackgroundColor();
    Color cueCol = BlendOver(ThemeWindowTextColor(), bgCol, IsLightColor(bgCol) ? 0x9a : 0x8f);
    SetTextColor(hdc, cueCol);
    UINT flags = DT_TOP | DT_WORDBREAK | DT_NOPREFIX | (rtl ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT);
    DrawTextW(hdc, ui->cueText, -1, &rc, flags);
    if (oldFont) {
        SelectObject(hdc, oldFont);
    }
    ReleaseDC(hwnd, hdc);
}

static LRESULT CALLBACK WndProcAIChatInput(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR /*idSubclass*/,
                                           DWORD_PTR data) {
    MainWindow* win = (MainWindow*)data;
    if (msg == WM_KEYDOWN && wp == VK_RETURN && !IsShiftPressed()) {
        SendAIChatMessage(win);
        return 0;
    }
    if (msg == WM_PAINT && ThemeIsWin11()) {
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        PaintAIChatInputCue(hwnd, win);
        return res;
    }
    if (ThemeIsWin11() && (msg == WM_CHAR || msg == WM_PASTE || msg == WM_SETTEXT || msg == WM_CLEAR ||
                           msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_SIZE)) {
        bool wasEmpty = GetWindowTextLengthW(hwnd) == 0;
        LRESULT res = DefSubclassProc(hwnd, msg, wp, lp);
        bool isEmpty = GetWindowTextLengthW(hwnd) == 0;
        if (wasEmpty || isEmpty || msg == WM_SIZE) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return res;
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
    Point pcur = HwndGetCursorPos(win->hwndFrame);
    Rect rFrame = HwndClientRect(win->hwndFrame);
    int dx = rFrame.dx - pcur.x;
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
    auto* webView = new WebviewWnd();
    webView->events.ctx = win;
    webView->events.navigationCompleted = OnAIChatWebViewNavigated;
    TempStr localAppData = GetSpecialFolderTemp(CSIDL_LOCAL_APPDATA);
    // use unique data dir per process to avoid locking conflicts
    webView->dataDir =
        str::Dup(fmt("%s\\SumatraPDF\\%s_%d", localAppData, p->webViewDataDirPrefix, (int)GetCurrentProcessId()));
    AppendIfNotExists(&gAIChatWebViewDataDirs, webView->dataDir);
    int markdownJsLen = 0;
    u8* markdownJs = GetEmbeddedFileData(StrL("markdown-it.min.js"), &markdownJsLen);
    if (!markdownJs || markdownJsLen <= 0) {
        free(markdownJs);
        delete webView;
        return;
    }
    wstr::Free(webView->resourceUriPrefix);
    webView->resourceUriPrefix = wstr::Dup(ToWStrTemp(p->virtualHost));
    // serve both the chat page and markdown-it.min.js from the virtual host
    free(gAIChatWebResources.markdownJs);
    gAIChatWebResources.markdownJs = markdownJs;
    gAIChatWebResources.markdownJsLen = markdownJsLen;
    str::ReplaceWithCopy(&gAIChatWebResources.html, AIChatFormatChatHtmlTemp(p->virtualHost, BgColorForProvider(p)));
    webView->resourceProvider.ctx = &gAIChatWebResources;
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
    if (win->aiChatCheckbox) {
        HwndSetText(win->aiChatCheckbox->hwnd, Tr(p->checkboxLabel));
    }
    if (win->aiChatOptionCombo) {
        PopulateOptionCombo(win, p);
    }
    ApplyAIChatSettingsToUI(win);
    UpdateAIChatPanelTitle(win, 0);
    DeleteAIChatWebView(win);
}

// --- Theme ---

// windows 11: semibold sidebar title
static void UpdateAIChatLabelFont(MainWindow* win, int dpi) {
    if (!win->aiChatLabel || dpi <= 0) {
        return;
    }
    PlatformFont* bold = GetAppSidebarLabelFontForDpi(dpi);
    if (!ThemeIsWin11()) {
        win->aiChatLabel->font = bold;
        return;
    }
    int px = DpiScaleByDpi(dpi, 14);
    LOGFONTW lf{};
    HFONT hf = bold ? bold->GetHFont() : nullptr;
    if (hf && GetObjectW(hf, sizeof(lf), &lf) == sizeof(lf) && lf.lfHeight != 0) {
        px = std::abs(lf.lfHeight);
    }
    win->aiChatLabel->font = GetUserGuiFontSemibold({}, px);
}

constexpr int kAIChatPadDxWin11 = 12;
constexpr int kAIChatGapDyWin11 = 8;

static void UpdateAIChatSpacing(MainWindow* win, int dpi) {
    auto* pad = (Padding*)win->aiChatLayout;
    if (!pad || dpi <= 0) {
        return;
    }
    bool win11 = ThemeIsWin11();
    int dx = win11 ? DpiScaleByDpi(dpi, kAIChatPadDxWin11) : 0;
    int gap = win11 ? DpiScaleByDpi(dpi, kAIChatGapDyWin11) : 0;
    // WebView spans full panel width in Win11 so its scrollbar hugs the right edge
    // while native rows keep symmetric left/right padding matching the chat cards
    pad->insets = Insets{win11 ? DpiScaleByDpi(dpi, 8) : 0, 0, win11 ? dx : 0, 0};
    AIChatPanelUi* ui = FindAIChatPanelUi(win);
    if (ui) {
        if (ui->headerPad) {
            ui->headerPad->insets = Insets{0, dx, 0, dx};
        }
        if (ui->sessionPad) {
            ui->sessionPad->insets = Insets{0, dx, 0, dx};
        }
        if (ui->inputPad) {
            ui->inputPad->insets = Insets{0, dx, 0, dx};
            if (auto* inputRow = (HBox*)ui->inputPad->child) {
                inputRow->gap = win11 ? gap : 0;
                inputRow->alignCross = win11 ? CrossAxisAlign::CrossEnd : CrossAxisAlign::Stretch;
            }
        }
        if (ui->optPad) {
            ui->optPad->insets = Insets{win11 ? 0 : 4, dx, 0, dx};
            if (auto* optionsRow = (HBox*)ui->optPad->child) {
                if (optionsRow->ChildrenCount() >= 5) {
                    ((Spacer*)optionsRow->LayoutChildAt(1))->dx = win11 ? gap : 2;
                    ((Spacer*)optionsRow->LayoutChildAt(3))->dx = win11 ? gap : 8;
                }
            }
        }
    }
    if (auto* vbox = (VBox*)pad->child) {
        vbox->gap = gap;
    }
    if (win->aiChatHeader) {
        win->aiChatHeader->gap = win11 ? DpiScaleByDpi(dpi, 4) : 0;
        if (win->aiChatHeader->ChildrenCount() > 1) {
            ApplyCloseButtonDpi(AsVirtCloseButton(win->aiChatHeader->LayoutChildAt(1)), dpi);
        }
    }
    pad->lastBounds = {};
}

// apply theme colors to the panel's native controls and, since the chat
// colors are baked into the WebView's html, recreate the WebView (the chat
// log is replayed into it once the new page has loaded)
void UpdateAIChatTheme(MainWindow* win) {
    if (!win || !win->hwndAiChatBox) {
        return;
    }
    bool win11 = ThemeIsWin11();
    int dpi = DpiGetForHwnd(win->hwndAiChatBox);
    Color bgCol = ThemeControlBackgroundColor();
    Color txtCol = ThemeWindowTextColor();
    if (win->aiChatInput) {
        win->aiChatInput->SetColors(txtCol, bgCol);
        win->aiChatInput->winuiFill = win11;
        win->aiChatInput->textPadding = win11 ? DpiScaleByDpi(dpi, 8) : 0;
        win->aiChatInput->ApplyTextPadding();
        win->aiChatInput->ApplyRoundedFrame();
    }
    DropDown* combos[] = {win->aiChatSessionCombo, win->aiChatModelCombo, win->aiChatOptionCombo};
    for (DropDown* dd : combos) {
        if (!dd) {
            continue;
        }
        if (win11) {
            bool light = IsLightColor(bgCol);
            dd->SetColors(txtCol, BlendOver(kColWhite, bgCol, light ? 0xb3 : 0x0f));
        } else if (dd->bgColor != kColorUnset || dd->textColor != kColorUnset) {
            dd->SetColors(kColorUnset, kColorUnset);
        }
        dd->ApplyRoundedFrame();
    }
    if (win->aiChatModelCombo && win->aiChatModelCombo->hwnd && !win11) {
        SendMessageW(win->aiChatModelCombo->hwnd, CB_SETDROPPEDWIDTH, 0, 0);
    }
    if (win->aiChatStopBtn) {
        win->aiChatStopBtn->cornerRadius = win11 ? DpiScaleByDpi(dpi, 4) : 0;
        if (win11) {
            SetVirtButtonStyle(win->aiChatStopBtn, VirtButtonStyle::Outline);
        }
    }
    if (AIChatPanelUi* ui = FindAIChatPanelUi(win); ui && ui->sendBtn) {
        ui->sendBtn->cornerRadius = win11 ? DpiScaleByDpi(dpi, 4) : 0;
        if (win11) {
            SetVirtButtonStyle(ui->sendBtn, VirtButtonStyle::Filled);
        }
        bool working = false;
        WindowTab* tab = win->CurrentTab();
        if (AIChatTabState* st = GetTabState(tab, win->aiChatProvider)) {
            working = st->process != nullptr || st->apiRequest != nullptr;
        }
        bool showSend = win11 && !working;
        ui->sendBtn->SetIsVisible(showSend);
        ui->sendBtn->SetIsEnabled(showSend && IsAIChatSupportedForTab(tab));
    }
    UpdateAIChatLabelFont(win, dpi);
    UpdateAIChatSpacing(win, dpi);
    if (win->aiChatCheckbox) {
        win->aiChatCheckbox->SetColors(txtCol, bgCol);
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

    // skip-permissions / always-approve / skip-sandbox checkbox
    {
        Checkbox::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.text = Tr("Skip Permissions");
        args.font = font;
        args.isRtl = IsUIRtl();
        win->aiChatCheckbox = new Checkbox();
        win->aiChatCheckbox->Create(args);
    }

    // send / stop buttons (send shown when idle in Win11; stop shown when working)
    AIChatPanelUi* ui = GetAIChatPanelUi(win);
    {
        auto* b = NewThemedButton(win->hwndAiChatBox, Tr("Send"), font, true);
        b->onClick = MkFunc0(SendAIChatMessage, win);
        b->SetIsVisible(ThemeIsWin11());
        if (ThemeIsWin11()) {
            SetVirtButtonStyle(b, VirtButtonStyle::Filled);
            b->textPadding = DpiScaledInsets(7, 14);
        }
        ui->sendBtn = b;
    }
    {
        auto* b = NewThemedButton(win->hwndAiChatBox, Tr("Stop"), font, false);
        b->onClick = MkFunc0(StopAIChat, win);
        b->SetIsVisible(false);
        if (ThemeIsWin11()) {
            SetVirtButtonStyle(b, VirtButtonStyle::Outline);
            b->textPadding = DpiScaledInsets(7, 14);
        }
        win->aiChatStopBtn = b;
    }

    // input box
    {
        Edit::CreateArgs args;
        args.parent = win->hwndAiChatBox;
        args.isMultiLine = true;
        args.idealSizeLines = 3;
        args.withBorder = true;
        args.noScrollBars = ThemeIsWin11();
        if (ThemeIsWin11()) {
            // Edit::Create scales textPadding by DPI
            args.textPadding = 8;
        }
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
        inputRow->alignCross = ThemeIsWin11() ? CrossAxisAlign::CrossEnd : CrossAxisAlign::Stretch;
        inputRow->gap = ThemeIsWin11() ? DpiScale(8) : 0;
        inputRow->AddChild(win->aiChatInput, 1);
        inputRow->AddChild(ui->sendBtn);
        inputRow->AddChild(win->aiChatStopBtn);

        auto* optionsRow = new HBox();
        optionsRow->alignCross = CrossAxisAlign::CrossCenter;
        optionsRow->AddChild(win->aiChatModelCombo, 1);
        optionsRow->AddChild(new Spacer(ThemeIsWin11() ? DpiScale(8) : 2, 0));
        optionsRow->AddChild(win->aiChatOptionCombo, 1);
        optionsRow->AddChild(new Spacer(ThemeIsWin11() ? DpiScale(8) : 8, 0));
        optionsRow->AddChild(win->aiChatCheckbox, ThemeIsWin11() ? 0 : 1);

        ui->headerPad = new Padding(win->aiChatHeader, Insets{});
        ui->sessionPad = new Padding(win->aiChatSessionCombo, Insets{});
        ui->inputPad = new Padding(inputRow, Insets{});
        ui->optPad = new Padding(optionsRow, Insets{ThemeIsWin11() ? 0 : 4, 0, 0, 0});

        auto* vbox = new VBox();
        vbox->alignCross = CrossAxisAlign::Stretch;
        vbox->AddChild(ui->headerPad);
        vbox->AddChild(ui->sessionPad);
        win->aiChatWebViewSlot = new Spacer(0, 0);
        vbox->AddChild(win->aiChatWebViewSlot, 1);
        vbox->AddChild(ui->inputPad);
        vbox->AddChild(ui->optPad);
        win->aiChatLayout = new Padding(vbox, Insets{});
    }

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
    UpdateAIChatLabelFont(win, dpi);
    UpdateAIChatSpacing(win, dpi);
    win->aiChatSessionCombo->SetFont(font);
    win->aiChatModelCombo->SetFont(font);
    win->aiChatOptionCombo->SetFont(font);
    win->aiChatCheckbox->SetFont(font);
    win->aiChatInput->SetFont(font);
    win->aiChatInput->textPadding = ThemeIsWin11() ? DpiScaleByDpi(dpi, 8) : 0;
    win->aiChatInput->ApplyTextPadding();
    int padY = DpiScaleByDpi(dpi, ThemeIsWin11() ? 7 : 5);
    int padX = DpiScaleByDpi(dpi, ThemeIsWin11() ? 14 : 12);
    if (AIChatPanelUi* ui = FindAIChatPanelUi(win); ui && ui->sendBtn) {
        ui->sendBtn->font = font;
        ui->sendBtn->textPadding = Insets{padY, padX, padY, padX};
    }
    win->aiChatStopBtn->font = font;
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

    // update working state for this tab
    SetAIChatWorking(win, (st->process != nullptr || st->apiRequest != nullptr));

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
    RemoveAIChatPanelUi(win);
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
    win->aiChatOptionCombo = nullptr;
    win->aiChatCheckbox = nullptr;
    win->aiChatStopBtn = nullptr;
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
