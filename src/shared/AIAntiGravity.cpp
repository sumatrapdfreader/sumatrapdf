/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// Antigravity CLI provider for the AI chat sidebar (see AIChatPanel.cpp)

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/DirScan.h"
#include "base/File.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "Translations.h"

#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"

#include "SumatraLog.h"

static bool gAntiGravityExecutableSearched = false;
static Str gAntiGravityExecutablePath;

// Only agy is the CLI: "antigravity" (Programs\Antigravity\antigravity.exe, and
// its bin\antigravity launcher) is the Antigravity IDE, an Electron app that
// would open a window instead of answering.
static TempStr FindAntiGravityExecutableTemp() {
    if (gAntiGravityExecutableSearched) {
        return gAntiGravityExecutablePath;
    }
    gAntiGravityExecutableSearched = true;

    if (TempStr path = AIChatCliPathOverrideTemp(StrL("ANTIGRAVITY_CLI_PATH"))) {
        gAntiGravityExecutablePath = str::Dup(path);
        return gAntiGravityExecutablePath;
    }
    StrVec candidates;
    TempStr userProfile = GetHomeDirTemp();
    if (len(userProfile) > 0) {
#if OS_WIN
        candidates.Append(fmt("%s\\AppData\\Local\\agy\\bin\\agy.exe", userProfile));
        candidates.Append(fmt("%s\\.local\\bin\\agy.exe", userProfile));
        candidates.Append(fmt("%s\\.gemini\\antigravity-cli\\bin\\agy.exe", userProfile));
        candidates.Append(fmt("%s\\AppData\\Local\\Programs\\agy\\agy.exe", userProfile));
        candidates.Append(fmt("%s\\AppData\\Roaming\\npm\\agy.cmd", userProfile));
#else
        candidates.Append(path::JoinTemp(userProfile, StrL(".local/bin/agy")));
        candidates.Append(path::JoinTemp(userProfile, StrL(".gemini/antigravity-cli/bin/agy")));
#endif
    }
    TempStr res = AIChatFindExecutableTemp(candidates, StrL("agy.exe"), StrL("agy"));
    logf("FindAntiGravityExecutableTemp: %s\n", res ? res : StrL("not found"));
    gAntiGravityExecutablePath = str::Dup(res);
    return gAntiGravityExecutablePath;
}

static Mutex gAntiGravityLogMutex;
static AIChatLogger gAntiGravityLogger = {&gAntiGravityLogMutex, StrL("antigravity-log.txt"), StrL("antigravity")};
static bool gTriedAntiGravityModels = false;
static StrVec gAntiGravityModels;

// used when `agy models` fails
static const char* kAntiGravityModels[] = {
    "gemini-3.8-flash-high",    "gemini-3.8-flash-medium", "gemini-3.8-flash-low",  "gemini-3.7-flash-high",
    "gemini-3.7-flash-medium",  "gemini-3.7-flash-low",    "gemini-3.6-flash-high", "gemini-3.6-flash-medium",
    "gemini-3.6-flash-low",     "gemini-3.1-pro-high",     "gemini-3.1-pro-low",    "claude-sonnet-4-6",
    "claude-opus-4-6-thinking", "gpt-oss-120b-medium",
};

// `agy models` prints a status line, then one "<model id>\t<display name>" line per model
static bool ParseAntiGravityModelsOutput(Str output, StrVec& models) {
    Str rest = output;
    Str line;
    while (str::NextLine(rest, line, rest)) {
        int tabIdx = str::IndexOfChar(line, '\t');
        if (tabIdx <= 0) {
            continue;
        }
        AIChatAppendModelUnique(models, Str(line.s, tabIdx));
    }
    return len(models) > 0;
}

// `agy models` reports the models available to the current login.
// Cache it for this app session; on failure use the built-in list.
static bool QueryAntiGravityModels(Str exePath, StrVec& models) {
    TempStr cmdLine = fmt("%s models", AIChatExeCmdTemp(exePath));
    str::Builder output;
    if (!AIChatRunCapture(cmdLine, 5000, output)) {
        return false;
    }
    AIChatLog(&gAntiGravityLogger, StrL("<<< models"), ToStr(output));
    return ParseAntiGravityModelsOutput(ToStr(output), models);
}

// --- Session history ---

// agy keeps each conversation in ~/.gemini/antigravity-cli/brain/<id>/, its
// steps in .system_generated/logs/transcript*.jsonl. The transcript doesn't
// record the cwd, but every prompt we send starts with kAgyFilePrefix, so the
// first one says which document (and so which folder) the conversation is about.
static const Str kAgyFilePrefix = StrL("The user is currently reading the file: ");

static TempStr AgyBrainRootTemp() {
    TempStr home = GetHomeDirTemp();
    if (len(home) == 0) {
        return {};
    }
    return path::JoinTemp(home, StrL(".gemini/antigravity-cli/brain"));
}

static TempStr AgyTranscriptPathTemp(Str conversationDir) {
    TempStr logs = path::JoinTemp(conversationDir, StrL(".system_generated/logs"));
    for (Str name : {StrL("transcript_full.jsonl"), StrL("transcript.jsonl")}) {
        TempStr path = path::JoinTemp(logs, name);
        if (file::Exists(path)) {
            return path;
        }
    }
    return {};
}

// a USER_INPUT step wraps what was typed:
// <ADDITIONAL_METADATA>...</ADDITIONAL_METADATA><USER_REQUEST>...</USER_REQUEST>
static Str AgyUserRequest(Str content) {
    Str inner;
    if (str::Cut(content, StrL("<USER_REQUEST>"), nullptr, &inner)) {
        str::Cut(inner, StrL("</USER_REQUEST>"), &inner, nullptr);
        content = inner;
    }
    str::TrimWsBoth(content);
    return content;
}

// splits our "<kAgyFilePrefix><path>\n\n<message>" prompt
static bool AgySplitPrompt(Str prompt, Str* filePath, Str* message) {
    if (!str::StartsWith(prompt, kAgyFilePrefix)) {
        return false;
    }
    Str rest = Str(prompt.s + len(kAgyFilePrefix), len(prompt) - len(kAgyFilePrefix));
    Str path;
    Str msg;
    if (!str::Cut(rest, StrL("\n"), &path, &msg)) {
        path = rest;
    }
    str::TrimWsBoth(path);
    str::TrimWsBoth(msg);
    if (filePath) {
        *filePath = path;
    }
    if (message) {
        *message = msg;
    }
    return len(path) > 0;
}

// Turns a transcript into "U\t<text>", "A\t<text>", "T\t<tool>" and "E\t<error>"
// entries, in order. User text has our file prefix removed.
void AIChatParseAgyTranscript(Str data, StrVec& out) {
    Str line;
    while (str::NextLine(data, line, data)) {
        TempStr type = AIChatJsonStrTemp(line, StrL("type"));
        TempStr source = AIChatJsonStrTemp(line, StrL("source"));
        if (str::Eq(type, StrL("USER_INPUT")) && str::Eq(source, StrL("USER_EXPLICIT"))) {
            Str text = AgyUserRequest(AIChatJsonStrTemp(line, StrL("content")));
            Str message;
            if (AgySplitPrompt(text, nullptr, &message)) {
                text = message;
            }
            if (len(text) > 0) {
                out.Append(fmt("U\t%s", text));
            }
        } else if (str::Eq(type, StrL("PLANNER_RESPONSE")) && str::Eq(source, StrL("MODEL"))) {
            // tool call args can have their own "content", so take the step's
            // text only when it comes before the tool calls
            Str head = line;
            str::Cut(line, StrL("\"tool_calls\""), &head, nullptr);
            TempStr text = AIChatJsonStrTemp(head, StrL("content"));
            str::TrimWsBoth(text);
            if (len(text) > 0) {
                out.Append(fmt("A\t%s", text));
            }
            Str calls;
            if (str::Cut(line, StrL("\"tool_calls\""), nullptr, &calls)) {
                Str nameKey = StrL("\"name\":\"");
                for (int i = str::IndexOf(calls, nameKey); i >= 0;) {
                    Str rest = Str(calls.s + i, len(calls) - i);
                    TempStr name = AIChatJsonStrTemp(rest, StrL("name"));
                    if (len(name) > 0) {
                        out.Append(fmt("T\t%s", name));
                    }
                    Str after = Str(rest.s + len(nameKey), len(rest) - len(nameKey));
                    int next = str::IndexOf(after, nameKey);
                    i = next < 0 ? -1 : i + len(nameKey) + next;
                }
            }
        } else if (str::Eq(type, StrL("ERROR_MESSAGE"))) {
            TempStr text = AIChatJsonStrTemp(line, StrL("content"));
            str::TrimWsBoth(text);
            if (len(text) > 0) {
                out.Append(fmt("E\t%s", text));
            }
        }
    }
}

// "<document path>\n<first message>" of a conversation, from its first prompt
static TempStr AgyConversationMetaTemp(Str transcriptPath) {
    i64 size = file::GetSize(transcriptPath);
    i64 mtime = AIChatFileTimeToMs(file::GetModificationTime(transcriptPath));
    TempStr meta;
    if (AIChatFileCacheGet(transcriptPath, size, mtime, &meta)) {
        return meta;
    }
    AIChatJsonlReader jsonl(transcriptPath);
    Str line;
    while (jsonl.Next(line)) {
        if (!str::Contains(line, StrL("\"USER_INPUT\""))) {
            continue;
        }
        Str filePath;
        Str message;
        if (AgySplitPrompt(AgyUserRequest(AIChatJsonStrTemp(line, StrL("content"))), &filePath, &message)) {
            meta = fmt("%s\n%s", filePath, len(message) > 0 ? message : StrL("(no description)"));
        }
        break;
    }
    AIChatFileCacheSet(transcriptPath, size, mtime, meta);
    return meta;
}

static void CollectAgySessions(Str dir, Vec<AIChatSessionInfo>& sessions) {
    TempStr root = AgyBrainRootTemp();
    if (len(root) == 0 || !dir::Exists(root)) {
        return;
    }
    DirIter di(root);
    di.includeFiles = false;
    di.includeDirs = true;
    di.recurse = false;
    for (DirIterEntry* de : di) {
        TempStr transcript = AgyTranscriptPathTemp(de->filePath);
        if (len(transcript) == 0) {
            continue;
        }
        Str filePath;
        Str display;
        if (!str::Cut(AgyConversationMetaTemp(transcript), StrL("\n"), &filePath, &display) ||
            !path::IsSame(path::GetDirTemp(filePath), dir)) {
            continue;
        }
        AIChatSessionInfo si;
        si.sessionId = str::Dup(de->name);
        si.display = str::Dup(display);
        si.project = str::Dup(dir);
        si.timestamp = AIChatFileTimeToMs(file::GetModificationTime(transcript));
        VecAppend(sessions, si);
    }
    AIChatSortSessionsByTimestampDesc(sessions);
}

static void LoadAgySessionHistory(MainWindow* win, Str sessionId) {
    TempStr root = AgyBrainRootTemp();
    // the id names a directory: don't let one from settings escape the root
    if (len(root) == 0 || len(sessionId) == 0 || str::ContainsCharAny(sessionId, StrL("/\\:."))) {
        return;
    }
    TempStr transcript = AgyTranscriptPathTemp(path::JoinTemp(root, sessionId));
    if (len(transcript) == 0) {
        return;
    }
    Str data = file::ReadFile(transcript);
    StrVec entries;
    AIChatParseAgyTranscript(data, entries);
    str::Free(data);
    for (Str e : entries) {
        Str text = Str(e.s + 2, len(e) - 2);
        switch (e.s[0]) {
            case 'U':
                AIChatHistoryAddUser(win, text);
                break;
            case 'A':
                AIChatHistoryAppendText(win, text);
                AIChatHistoryFlushBlock(win);
                break;
            case 'T':
                AIChatHistoryAddTool(win, fmt("Tool: %s", text));
                break;
            case 'E':
                AIChatHistoryAddTool(win, fmt("Error: %s", text));
                break;
        }
    }
}

// --- The provider ---

struct AntiGravityProvider : AIChatProvider {
    AntiGravityProvider() {
        backend = AIChatBackend::AntiGravity;
        logger = &gAntiGravityLogger;
        name = StrL("Antigravity");
        exeName = StrL("agy");
        virtualHost = StrL("https://sumatrapdf.antigravity/");
        webViewDataDirPrefix = StrL("AntiGravityWebView");
        docUri = StrL("/AI-Chat-with-document#antigravity");
        defaultModel = Str(kAntiGravityDefaultModel);
        static const Str options[] = {TrN("Low"), TrN("Medium"), TrN("High"), TrN("Max")};
        optionItems = options;
        optionCount = dimofi(options);
        optionDefault = 1;
        checkboxLabel = TrN("Auto Approve");
        // agy has no flag to create a conversation under an id we pick:
        // --conversation only resumes, so a made-up id fails with
        // 'conversation "<id>" not found' (#6685). It reports its id in "init".
        generatesSessionId = false;
        terminateOnFinish = true;
    }

    TempStr TitleTemp() override { return str::DupTemp(Tr("Antigravity chat")); }

    TempStr NotInstalledInstructionTemp() override {
        return str::DupTemp(Tr("Install Antigravity CLI to use this feature."));
    }

    TempStr FindExecutableTemp() override { return FindAntiGravityExecutableTemp(); }

    void BuildModelsList(StrVec& models) override {
        models.Reset();
        if (!gTriedAntiGravityModels) {
            gTriedAntiGravityModels = true;
            TempStr exePath = FindAntiGravityExecutableTemp();
            if (exePath) {
                QueryAntiGravityModels(exePath, gAntiGravityModels);
            }
        }
        if (len(gAntiGravityModels) > 0) {
            for (int i = 0; i < len(gAntiGravityModels); i++) {
                AIChatAppendModelUnique(models, gAntiGravityModels[i]);
            }
        } else {
            for (const char* model : kAntiGravityModels) {
                AIChatAppendModelUnique(models, Str(model));
            }
        }
        AIChatAppendModels(models, gSettings->antiGravity.models);
    }

    Str GetModel() override { return gSettings->antiGravity.model; }
    void SetModel(Str model) override { str::ReplaceWithCopy(&gSettings->antiGravity.model, model); }
    int GetOption() override { return gSettings->antiGravity.effort; }
    void SetOption(int option) override { gSettings->antiGravity.effort = option; }
    bool GetFlag() override { return gSettings->antiGravity.autoApprove; }
    void SetFlag(bool flag) override { gSettings->antiGravity.autoApprove = flag; }
    Str GetBgColor() override { return gSettings->antiGravity.bgColor.s; }

    void CollectSessions(Str dir, Vec<AIChatSessionInfo>& sessions) override { CollectAgySessions(dir, sessions); }

    void LoadSessionHistory(MainWindow* win, Str sessionId, Str dir) override {
        (void)dir;
        LoadAgySessionHistory(win, sessionId);
    }

    TempStr BuildCmdLineTemp(const AIChatCmdArgs& args) override {
        // must match the option list ("Low\0Medium\0High\0Max\0")
        Str efforts[] = {StrL("low"), StrL("medium"), StrL("high"), StrL("max")};
        int effortIdx = args.option;
        if (effortIdx < 0 || effortIdx >= 4) {
            effortIdx = 1;
        }
        Str autoApproveFlag = args.flag ? StrL("--dangerously-skip-permissions") : StrL("");
        // agy has no --append-system-prompt (or any system-prompt) flag, so fold
        // the file context into the user prompt itself.
        TempStr prompt = fmt("%s%s\n\n%s", kAgyFilePrefix, args.filePath, args.escapedInput);
        // agy ignores every flag that appears after -p/--print, so -p and the
        // prompt must come last, after --model/--effort/--output-format/--conversation.
        // Otherwise --output-format stream-json is dropped and agy prints plain
        // text the stream parser can't read (response comes back empty).
        TempStr conversationArg = str::DupTemp(StrL(""));
        if (len(args.sessionId) > 0 && !str::Eq(args.sessionId, StrL("pending"))) {
            conversationArg = fmt("--conversation %s", args.sessionId);
        }
        TempStr res = fmt("%s --model %s --effort %s --output-format stream-json %s %s -p %s",
                          AIChatExeCmdTemp(args.exePath), QuoteCmdLineArgTemp(args.model), efforts[effortIdx],
                          autoApproveFlag, conversationArg, QuoteCmdLineArgTemp(prompt));
        logf("AntiGravity BuildCmdLineTemp: %s\n", res);
        return res;
    }

    void ParseStreamLine(Str line, AIChatStreamCtx* ctx) override {
        AIChatLog(&gAntiGravityLogger, StrL("<<< stream"), line);
        TempStr eventName = AIChatJsonStrTemp(line, StrL("event"));
        if (len(eventName) == 0) {
            return;
        }
        if (str::Eq(eventName, StrL("init"))) {
            TempStr convId = AIChatJsonStrTemp(line, StrL("conversation_id"));
            if (len(convId) > 0) {
                AIChatPostUpdate(ctx, AIChatUpdateType::SessionId, convId);
            }
            return;
        }
        if (str::Eq(eventName, StrL("step_update"))) {
            if (str::Contains(line, StrL("\"step_type\":\"agent_response\""))) {
                TempStr delta = AIChatJsonStrTemp(line, StrL("text_delta"));
                if (len(delta) > 0) {
                    AIChatPostUpdate(ctx, AIChatUpdateType::Text, delta);
                }
            } else if (str::Contains(line, StrL("\"step_type\":\"tool_use\""))) {
                TempStr toolName = AIChatJsonStrTemp(line, StrL("tool_name"));
                if (toolName) {
                    str::Builder desc;
                    desc.Append(fmt("Tool: %s", toolName));
                    AIChatPostUpdate(ctx, AIChatUpdateType::Tool, ToStr(desc));
                }
            }
            return;
        }
        if (str::Eq(eventName, StrL("result"))) {
            TempStr status = AIChatJsonStrTemp(line, StrL("status"));
            if (status && str::Eq(status, StrL("ERROR"))) {
                TempStr err = AIChatJsonStrTemp(line, StrL("error"));
                if (err && str::Contains(err, StrL("conversation")) && str::Contains(err, StrL("not found"))) {
                    AIChatPostSessionLost(ctx, err);
                } else if (err) {
                    AIChatPostUpdate(ctx, AIChatUpdateType::Error, err);
                }
            }
            AIChatPostUpdate(ctx, AIChatUpdateType::Flush, {});
            AIChatPostUpdate(ctx, AIChatUpdateType::Finished, {});
        }
    }
};

static AntiGravityProvider gAntiGravityProvider;

AIChatProvider* GetAntiGravityProvider() {
    return &gAntiGravityProvider;
}
