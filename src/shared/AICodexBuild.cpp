/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// OpenAI Codex provider for the AI chat sidebar (see AIChatPanel.cpp)
// Model discovery also reads the CLI cache on platforms without app-server pipes.

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/DirScan.h"
#include "base/File.h"
#include "base/JsonParser.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Translations.h"

#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"

#include "SumatraLog.h"

static bool gCodexExecutableSearched = false;
static Str gCodexExecutablePath;

static TempStr FindCodexExecutableTemp() {
    if (gCodexExecutableSearched) {
        return gCodexExecutablePath;
    }
    gCodexExecutableSearched = true;

    if (TempStr path = AIChatCliPathOverrideTemp(StrL("CODEX_CLI_PATH"))) {
        gCodexExecutablePath = str::Dup(path);
        return gCodexExecutablePath;
    }

    StrVec candidates;
    TempStr userProfile = GetHomeDirTemp();
    if (len(userProfile) > 0) {
#if OS_WIN
        candidates.Append(fmt("%s\\.codex\\bin\\codex.exe", userProfile));
        candidates.Append(fmt("%s\\.local\\bin\\codex.exe", userProfile));
        // the Codex desktop app's installer
        candidates.Append(fmt("%s\\AppData\\Local\\Programs\\OpenAI\\Codex\\bin\\codex.exe", userProfile));
#else
        candidates.Append(path::JoinTemp(userProfile, StrL(".codex/bin/codex")));
        candidates.Append(path::JoinTemp(userProfile, StrL(".local/bin/codex")));
#endif
    }
#if OS_DARWIN
    candidates.Append(str::DupTemp(StrL("/opt/homebrew/bin/codex")));
    candidates.Append(str::DupTemp(StrL("/Applications/Codex.app/Contents/Resources/codex")));
#endif
    gCodexExecutablePath = str::Dup(AIChatFindExecutableTemp(candidates, StrL("codex.exe"), StrL("codex")));
    return gCodexExecutablePath;
}

static Mutex gCodexBuildLogMutex;
static AIChatLogger gCodexBuildLogger = {&gCodexBuildLogMutex, StrL("gpt-5.5-log.txt"), StrL("gpt-5.5")};
static bool gTriedCodexModels = false;
static StrVec gCodexModels;

// the line that answers the model-list request (id 2) with its models
static bool ParseCodexModelsResponse(Str output, StrVec& models) {
    Str rest = output;
    Str line;
    while (str::NextLine(rest, line, rest)) {
        bool isModelListResponse = false;
        StrVec lineModels;
        json::Reader r(line);
        for (json::Value& v : r) {
            if (json::PathMatch(v.path, StrL("/id")) && v.type == json::Type::Number && str::Eq(v.value, StrL("2"))) {
                isModelListResponse = true;
            } else if (json::PathMatch(v.path, StrL("/result"), StrL("/data"), StrL("*"), StrL("/model")) &&
                       v.type == json::Type::String) {
                AIChatAppendModelUnique(lineModels, v.value);
            }
        }
        if (r.Ok() && isModelListResponse && len(lineModels) > 0) {
            models = lineModels;
            return true;
        }
    }
    return false;
}

#if OS_WIN
// Ask the authenticated Codex CLI for the same model catalog used by its picker.
// The app-server API is experimental, so every failure leaves the built-in list in use.
static bool QueryCodexModels(Str exePath, StrVec& models) {
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE hStdoutRead = nullptr;
    HANDLE hStdoutWrite = nullptr;
    HANDLE hStdinRead = nullptr;
    HANDLE hStdinWrite = nullptr;
    auto closeHandle = [](HANDLE& h) {
        if (h) {
            CloseHandle(h);
            h = nullptr;
        }
    };
    if (!CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0) ||
        !SetHandleInformation(hStdoutRead, HANDLE_FLAG_INHERIT, 0) || !CreatePipe(&hStdinRead, &hStdinWrite, &sa, 0) ||
        !SetHandleInformation(hStdinWrite, HANDLE_FLAG_INHERIT, 0)) {
        closeHandle(hStdinRead);
        closeHandle(hStdinWrite);
        closeHandle(hStdoutRead);
        closeHandle(hStdoutWrite);
        return false;
    }

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.hStdInput = hStdinRead;
    si.hStdOutput = hStdoutWrite;
    si.hStdError = hStdoutWrite;
    si.dwFlags = STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi = {};
    TempStr cmdLine = fmt("%s app-server --stdio", AIChatExeCmdTemp(exePath));
    if (!CreateProcessW(nullptr, CWStrTemp(cmdLine), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &pi)) {
        closeHandle(hStdinRead);
        closeHandle(hStdinWrite);
        closeHandle(hStdoutRead);
        closeHandle(hStdoutWrite);
        return false;
    }
    CloseHandle(pi.hThread);
    closeHandle(hStdinRead);
    closeHandle(hStdoutWrite);

    Str request = StrL(
        "{\"method\":\"initialize\",\"id\":1,\"params\":{\"clientInfo\":{\"name\":\"SumatraPDF\",\"version\":\"3.7\"}}}"
        "\n"
        "{\"method\":\"model/list\",\"id\":2,\"params\":{\"limit\":100,\"includeHidden\":false}}\n");
    DWORD nWritten = 0;
    DWORD requestLen = (DWORD)request.len;
    bool wroteRequest = WriteFile(hStdinWrite, request.s, requestLen, &nWritten, nullptr) && nWritten == requestLen;
    if (!wroteRequest) {
        closeHandle(hStdinWrite);
        TerminateProcess(pi.hProcess, 0);
        CloseHandle(pi.hProcess);
        closeHandle(hStdoutRead);
        return false;
    }

    str::Builder output;
    u64 deadline = GetTickCount64() + 3000;
    while (GetTickCount64() < deadline && output.len < 1024 * 1024) {
        DWORD available = 0;
        if (!PeekNamedPipe(hStdoutRead, nullptr, 0, nullptr, &available, nullptr)) {
            break;
        }
        if (available > 0) {
            char buf[4096];
            DWORD nRead = 0;
            DWORD toRead = std::min<DWORD>(available, dimof(buf));
            if (!ReadFile(hStdoutRead, buf, toRead, &nRead, nullptr) || nRead == 0) {
                break;
            }
            output.Append(Str(buf, (int)nRead));
            if (ParseCodexModelsResponse(ToStr(output), models)) {
                closeHandle(hStdinWrite);
                TerminateProcess(pi.hProcess, 0);
                CloseHandle(pi.hProcess);
                closeHandle(hStdoutRead);
                return true;
            }
            continue;
        }
        if (WaitForSingleObject(pi.hProcess, 10) != WAIT_TIMEOUT) {
            break;
        }
        SleepInMs(10);
    }
    closeHandle(hStdinWrite);
    if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 0);
    }
    CloseHandle(pi.hProcess);
    closeHandle(hStdoutRead);
    return false;
}
#else
static bool QueryCodexModels(Str, StrVec&) {
    return false;
}
#endif

// $CODEX_HOME, ~/.codex by default
static TempStr CodexHomeTemp() {
    TempStr configured = GetEnvVariableTemp(StrL("CODEX_HOME"));
    if (len(configured) > 0) {
        return configured;
    }
    TempStr home = GetHomeDirTemp();
    if (len(home) == 0) {
        return {};
    }
    return path::JoinTemp(home, StrL(".codex"));
}

// the models the CLI lists, from the catalog it caches
static bool ReadCodexModelsCache(StrVec& models) {
    Str data = file::ReadFile(path::JoinTemp(CodexHomeTemp(), StrL("models_cache.json")));
    StrVec cached;
    json::Reader reader(data);
    int index = -1;
    Str slug;
    bool visible = false;
    for (json::Value& v : reader) {
        bool isSlug = json::PathMatch(v.path, StrL("/models"), StrL("*"), StrL("/slug"));
        bool isVisibility = json::PathMatch(v.path, StrL("/models"), StrL("*"), StrL("/visibility"));
        if ((!isSlug && !isVisibility) || v.type != json::Type::String) {
            continue;
        }
        int current = json::PathSegIndex(json::PathNth(v.path, 1));
        if (current != index) {
            if (visible) {
                AIChatAppendModelUnique(cached, slug);
            }
            index = current;
            slug = {};
            visible = false;
        }
        if (isSlug) {
            slug = str::DupTemp(v.value);
        }
        if (isVisibility) {
            visible = str::Eq(v.value, StrL("list"));
        }
    }
    if (visible) {
        AIChatAppendModelUnique(cached, slug);
    }
    bool ok = reader.Ok() && len(cached) > 0;
    str::Free(data);
    if (ok) {
        models = cached;
    }
    return ok;
}

// turn.failed's error.message, which can itself be the API's JSON error:
// {"type":"error","status":400,"error":{"message":"The 'x' model is not supported"}}
static TempStr CodexErrorMessageTemp(Str line) {
    TempStr message;
    json::Reader reader(line);
    for (json::Value& v : reader) {
        if (v.type == json::Type::String && json::PathMatch(v.path, StrL("/error"), StrL("/message"))) {
            message = str::DupTemp(v.value);
        }
    }
    if (len(message) > 0 && message.s[0] == '{') {
        json::Reader inner(message);
        for (json::Value& v : inner) {
            if (v.type == json::Type::String && json::PathMatch(v.path, StrL("/error"), StrL("/message"))) {
                return str::DupTemp(v.value);
            }
        }
    }
    if (len(message) == 0) {
        return str::DupTemp(Tr("Codex failed without an error message"));
    }
    return message;
}

// --- Session history ---

static TempStr CodexSessionsRootTemp() {
    TempStr codexHome = CodexHomeTemp();
    if (len(codexHome) == 0) {
        return {};
    }
    return path::JoinTemp(codexHome, StrL("sessions"));
}

static TempStr NormalizeCodexPathTemp(Str path) {
    if (len(path) == 0) {
        return {};
    }
    str::TrimPrefix(path, StrL("\\\\?\\"));
    return str::DupTemp(path);
}

static bool CodexPathsEqual(Str a, Str b) {
    TempStr na = NormalizeCodexPathTemp(a);
    TempStr nb = NormalizeCodexPathTemp(b);
    if (len(na) == 0 || len(nb) == 0) {
        return false;
    }
    return path::IsSame(na, nb);
}

static bool IsCodexRolloutFileName(Str name) {
    return name && str::StartsWith(name, StrL("rollout-")) && str::EndsWithI(name, StrL(".jsonl"));
}

// history: ~/.codex/history.jsonl, read once per scan
static Str GetCodexSessionDescription(Str history, Str sessionId) {
    Str result = len(history) > 0 ? AIChatFindHistoryPrompt(history, sessionId, StrL("text")) : Str{};
    return result ? result : str::Dup(StrL("(no description)"));
}

// the first line, a rollout's session_meta; the rest can be megabytes
static TempStr ReadFirstLineTemp(Str path) {
    FILE* fp = file::OpenFILE(path);
    if (!fp) {
        return {};
    }
    str::Builder line;
    char buf[16 * 1024];
    while (true) {
        size_t n = fread(buf, 1, sizeof(buf), fp);
        if (n == 0) {
            break;
        }
        auto* nl = (const char*)memchr(buf, '\n', n);
        if (nl) {
            line.Append(Str(buf, (int)(nl - buf)));
            break;
        }
        line.Append(Str(buf, (int)n));
    }
    fclose(fp);
    return ToStrTemp(line);
}

// "<cwd>\n<id>" of a rollout's session_meta line, empty for other files
static TempStr CodexRolloutMetaTemp(DirIterEntry* de) {
    i64 mtime = AIChatFileTimeToMs(de->modificationTime);
    TempStr meta;
    if (AIChatFileCacheGet(de->filePath, de->size, mtime, &meta)) {
        return meta;
    }
    TempStr line = ReadFirstLineTemp(de->filePath);
    Str payload;
    if (str::Contains(line, StrL("\"type\":\"session_meta\""))) {
        str::Cut(line, StrL("\"payload\":"), nullptr, &payload);
    }
    TempStr cwd = payload ? AIChatJsonStrTemp(payload, StrL("cwd")) : TempStr();
    TempStr id = payload ? AIChatJsonStrTemp(payload, StrL("id")) : TempStr();
    meta = len(cwd) > 0 && len(id) > 0 ? fmt("%s\n%s", cwd, id) : TempStr();
    AIChatFileCacheSet(de->filePath, de->size, mtime, meta);
    return meta;
}

static void TryAddCodexSession(DirIterEntry* de, Str matchDir, Str history, Vec<AIChatSessionInfo>& sessions) {
    Str cwd;
    Str sessionId;
    if (!str::Cut(CodexRolloutMetaTemp(de), StrL("\n"), &cwd, &sessionId) || !CodexPathsEqual(cwd, matchDir)) {
        return;
    }
    i64 ts = AIChatFileTimeToMs(de->modificationTime);
    for (int i = 0; i < len(sessions); i++) {
        if (str::Eq(sessions[i].sessionId, sessionId)) {
            sessions[i].timestamp = std::max(ts, sessions[i].timestamp);
            return;
        }
    }
    AIChatSessionInfo si;
    si.sessionId = str::Dup(sessionId);
    si.display = GetCodexSessionDescription(history, sessionId);
    si.project = str::Dup(matchDir);
    si.timestamp = ts;
    VecAppend(sessions, si);
}

// Walk ~/.codex/sessions/YYYY/MM/DD/ for a rollout file whose name ends with sessionId.jsonl
static TempStr FindCodexRolloutPathTemp(Str sessionId) {
    TempStr root = CodexSessionsRootTemp();
    if (len(root) == 0 || len(sessionId) == 0) {
        return {};
    }
    TempStr suffix = fmt("%s.jsonl", sessionId);
    DirIter di(root);
    di.includeFiles = true;
    di.includeDirs = false;
    di.recurse = true;
    for (DirIterEntry* de : di) {
        if (str::EndsWithI(de->name, suffix)) {
            return str::DupTemp(de->filePath);
        }
    }
    return {};
}

// Scan ~/.codex/sessions/YYYY/MM/DD/rollout-*.jsonl for sessions with matching cwd
static void CollectCodexSessions(Str dir, Vec<AIChatSessionInfo>& sessions) {
    TempStr root = CodexSessionsRootTemp();
    if (len(root) == 0 || !dir::Exists(root)) {
        return;
    }

    TempStr codexHome = CodexHomeTemp();
    Str history = len(codexHome) > 0 ? file::ReadFile(path::JoinTemp(codexHome, StrL("history.jsonl"))) : Str{};

    DirIter di(root);
    di.includeFiles = true;
    di.includeDirs = false;
    di.recurse = true;
    for (DirIterEntry* de : di) {
        if (!IsCodexRolloutFileName(de->name)) {
            continue;
        }
        TryAddCodexSession(de, dir, history, sessions);
    }
    str::Free(history);

    AIChatSortSessionsByTimestampDesc(sessions);
}

static bool IsCodexInjectedUserText(Str text) {
    if (len(text) == 0) {
        return true;
    }
    if (str::Contains(text, StrL("# AGENTS.md"))) {
        return true;
    }
    if (str::Contains(text, StrL("<environment_context>"))) {
        return true;
    }
    if (str::Contains(text, StrL("<turn_aborted>"))) {
        return true;
    }
    return str::Contains(text, StrL("<INSTRUCTIONS>"));
}

static TempStr ExtractCodexRolloutUserTextTemp(Str line) {
    if (!str::Contains(line, StrL("\"type\":\"response_item\""))) {
        return {};
    }
    if (!str::Contains(line, StrL("\"role\":\"user\""))) {
        return {};
    }
    Str inputText;
    if (!str::Cut(line, StrL("\"input_text\""), nullptr, &inputText)) {
        return {};
    }
    TempStr text = AIChatJsonStrTemp(inputText, StrL("text"));
    if (len(text) == 0 || IsCodexInjectedUserText(text)) {
        return {};
    }
    str::TrimWSInPlace(text, str::TrimOpt::Both);
    return len(text) > 0 ? text : TempStr();
}

static TempStr ExtractCodexRolloutAssistantTextTemp(Str line) {
    if (!str::Contains(line, StrL("\"type\":\"response_item\""))) {
        return {};
    }
    if (!str::Contains(line, StrL("\"role\":\"assistant\""))) {
        return {};
    }
    Str outputText;
    if (!str::Cut(line, StrL("\"output_text\""), nullptr, &outputText)) {
        return {};
    }
    return AIChatJsonStrTemp(outputText, StrL("text"));
}

static void AppendCodexRolloutTools(MainWindow* win, Str line) {
    if (!str::Contains(line, StrL("\"type\":\"response_item\""))) {
        return;
    }
    TempStr name;
    if (str::Contains(line, StrL("\"type\":\"function_call\"")) ||
        str::Contains(line, StrL("\"type\":\"custom_tool_call\""))) {
        name = AIChatJsonStrTemp(line, StrL("name"));
    }
    if (len(name) > 0) {
        str::Builder desc;
        desc.Append(fmt("Tool: %s", name));
        AIChatHistoryAddTool(win, ToStr(desc));
    }
}

// Load conversation history from Codex rollout JSONL
static void LoadCodexSessionHistory(MainWindow* win, Str sessionId, Str /*dir*/) {
    TempStr sessionPath = FindCodexRolloutPathTemp(sessionId);
    if (len(sessionPath) == 0) {
        return;
    }
    AIChatJsonlReader jsonl(sessionPath);
    Str line;
    while (jsonl.Next(line)) {
        TempStr userText = ExtractCodexRolloutUserTextTemp(line);
        if (userText) {
            AIChatHistoryAddUser(win, userText);
        } else {
            TempStr assistantText = ExtractCodexRolloutAssistantTextTemp(line);
            if (len(assistantText) > 0) {
                AIChatHistoryAppendText(win, assistantText);
                AIChatHistoryFlushBlock(win);
            } else {
                AppendCodexRolloutTools(win, line);
            }
        }
    }
}

// --- The provider ---

struct CodexBuildProvider : AIChatProvider {
    CodexBuildProvider() {
        backend = AIChatBackend::Codex;
        logger = &gCodexBuildLogger;
        name = StrL("OpenAI Codex");
        exeName = StrL("codex");
        virtualHost = StrL("https://sumatrapdf.codex/");
        webViewDataDirPrefix = StrL("CodexWebView");
        docUri = StrL("/AI-Chat-with-document#openai-codex");
        defaultModel = StrL("gpt-5.5");
        static const Str options[] = {TrN("Read-only"), TrN("Workspace write"), TrN("Full access")};
        optionItems = options;
        optionCount = dimofi(options);
        optionDefault = 1;
        checkboxLabel = TrN("Skip Sandbox");
    }

    TempStr TitleTemp() override { return str::DupTemp(Tr("Codex chat")); }

    TempStr NotInstalledInstructionTemp() override {
        return str::DupTemp(Tr("OpenAI Codex CLI must be installed for this functionality"));
    }

    TempStr FindExecutableTemp() override { return FindCodexExecutableTemp(); }

    void BuildModelsList(StrVec& models) override {
        models.Reset();
        // Re-read the CLI-owned cache so a CLI refresh reaches an open viewer.
        if (ReadCodexModelsCache(models)) {
            gCodexModels = models;
            defaultModel = gCodexModels[0];
            AIChatAppendModels(models, gSettings->codexBuild.models);
            return;
        }
        if (!gTriedCodexModels) {
            gTriedCodexModels = true;
            TempStr exePath = FindCodexExecutableTemp();
            if (exePath && QueryCodexModels(exePath, gCodexModels)) {
                defaultModel = gCodexModels[0];
            }
        }
        if (len(gCodexModels) > 0) {
            for (int i = 0; i < len(gCodexModels); i++) {
                AIChatAppendModelUnique(models, gCodexModels[i]);
            }
        } else {
            AIChatAppendModelUnique(models, StrL("gpt-5.5"));
            AIChatAppendModelUnique(models, StrL("gpt-5.4"));
            AIChatAppendModelUnique(models, StrL("o3"));
        }
        AIChatAppendModels(models, gSettings->codexBuild.models);
    }

    Str GetModel() override { return gSettings->codexBuild.model; }
    void SetModel(Str model) override { str::ReplaceWithCopy(&gSettings->codexBuild.model, model); }
    int GetOption() override { return gSettings->codexBuild.sandbox; }
    void SetOption(int option) override { gSettings->codexBuild.sandbox = option; }
    bool GetFlag() override { return gSettings->codexBuild.skipSandbox; }
    void SetFlag(bool flag) override { gSettings->codexBuild.skipSandbox = flag; }
    Str GetBgColor() override { return gSettings->codexBuild.bgColor.s; }

    void CollectSessions(Str dir, Vec<AIChatSessionInfo>& sessions) override { CollectCodexSessions(dir, sessions); }

    void LoadSessionHistory(MainWindow* win, Str sessionId, Str dir) override {
        LoadCodexSessionHistory(win, sessionId, dir);
    }

    TempStr BuildCmdLineTemp(const AIChatCmdArgs& args) override {
        Str sandboxes[] = {StrL("read-only"), StrL("workspace-write"), StrL("danger-full-access")};
        Str skipFlag = args.flag ? StrL("--dangerously-bypass-approvals-and-sandbox") : Str{};
        // Codex has no system-prompt flag; fold file context into the prompt,
        // then quote the whole prompt as one Windows argv element.
        TempStr prompt = fmt("The user is currently reading the file: %s\n\n%s", args.filePath, args.escapedInput);
        if (args.isNewSession) {
            if (skipFlag) {
                return fmt("%s exec --json -C %s --skip-git-repo-check -m %s -s %s %s %s",
                           AIChatExeCmdTemp(args.exePath), QuoteCmdLineArgTemp(args.dir),
                           QuoteCmdLineArgTemp(args.model), sandboxes[args.option], skipFlag,
                           QuoteCmdLineArgTemp(prompt));
            }
            return fmt("%s exec --json -C %s --skip-git-repo-check -m %s -s %s %s", AIChatExeCmdTemp(args.exePath),
                       QuoteCmdLineArgTemp(args.dir), QuoteCmdLineArgTemp(args.model), sandboxes[args.option],
                       QuoteCmdLineArgTemp(prompt));
        }
        if (skipFlag) {
            return fmt("%s exec resume --json --skip-git-repo-check -m %s %s %s %s", AIChatExeCmdTemp(args.exePath),
                       QuoteCmdLineArgTemp(args.model), skipFlag, args.sessionId, QuoteCmdLineArgTemp(prompt));
        }
        return fmt("%s exec resume --json --skip-git-repo-check -m %s %s %s", AIChatExeCmdTemp(args.exePath),
                   QuoteCmdLineArgTemp(args.model), args.sessionId, QuoteCmdLineArgTemp(prompt));
    }

    void ParseStreamLine(Str line, AIChatStreamCtx* ctx) override {
        str::TrimWsBoth(line);
        if (len(line) == 0) {
            return;
        }
        // stderr, e.g. "error: unexpected argument" from an older CLI
        if (line.s[0] != '{') {
            // "Error: thread/resume: ... no rollout found for thread id <id>"
            if (str::Contains(line, StrL("no rollout found"))) {
                AIChatPostSessionLost(ctx, line);
            } else if (str::StartsWithI(line, StrL("error:"))) {
                AIChatPostUpdate(
                    ctx, AIChatUpdateType::Error,
                    fmt("%s\nCheck that the installed Codex CLI supports the selected model and command options.",
                        line));
            }
            return;
        }
        TempStr eventType = AIChatJsonStrTemp(line, StrL("type"));
        // a failed turn sends "error" then "turn.failed" with the same message;
        // "error" also reports retries ("Reconnecting... 2/5"), so only the last counts
        if (eventType && str::Eq(eventType, StrL("turn.failed"))) {
            TempStr message = CodexErrorMessageTemp(line);
            // the hint only helps when the model is the problem, not e.g. a usage limit
            if (str::ContainsI(message, StrL("model"))) {
                message = fmt("%s\nCheck that the installed Codex CLI supports the selected model.", message);
            }
            AIChatPostUpdate(ctx, AIChatUpdateType::Error, message);
            return;
        }

        if (eventType && str::Eq(eventType, StrL("thread.started"))) {
            TempStr threadId = AIChatJsonStrTemp(line, StrL("thread_id"));
            if (threadId) {
                AIChatStreamSetSessionId(ctx, threadId);
            }
        } else if (eventType && str::Eq(eventType, StrL("item.completed"))) {
            Str p;
            if (str::Cut(line, StrL("\"type\":\"agent_message\""), nullptr, &p)) {
                TempStr text = AIChatJsonStrTemp(p, StrL("text"));
                if (len(text) > 0) {
                    AIChatPostUpdate(ctx, AIChatUpdateType::Text, text);
                }
            } else if (str::Cut(line, StrL("\"type\":\"command_execution\""), nullptr, &p)) {
                TempStr cmd = AIChatJsonStrTemp(p, StrL("command"));
                if (len(cmd) > 0) {
                    TempStr shortCmd = ShortenStringUtf8Temp(cmd, 80);
                    str::Builder desc;
                    desc.Append(fmt("Tool: %s", shortCmd));
                    AIChatPostUpdate(ctx, AIChatUpdateType::Tool, ToStr(desc));
                    AIChatPostUpdate(ctx, AIChatUpdateType::Flush, {});
                }
            }
        } else if (eventType && str::Eq(eventType, StrL("turn.completed"))) {
            AIChatPostUpdate(ctx, AIChatUpdateType::Flush, {});
        }
    }
};

static CodexBuildProvider gCodexBuildProvider;

AIChatProvider* GetCodexBuildProvider() {
    return &gCodexBuildProvider;
}
