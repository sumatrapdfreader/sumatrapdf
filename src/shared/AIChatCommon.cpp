/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#if defined(SUMATRA_NG)
#include "gui/GpuiBridge.h"
#else
#include "base/Base.h"
#include "gui/Dpi.h"
#endif

#include "base/CmdLineArgs.h"
#include "base/DirScan.h"
#include "base/Dict.h"
#include "base/File.h"
#include "base/UITask.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/UIModels.h"
#if !defined(SUMATRA_NG)
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/win/WinGui.h"
#include "gui/win/WebView.h"
#endif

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
#if defined(SUMATRA_NG)
#include "Commands.h"
#include "gui/AppShell.h"
#include "gui/BrowserView.h"
#include "gui/DialogWidgets.h"
#include "SumatraDialogs.h"
#endif

#include "base/GuessFileType.h"

#include "EngineAll.h"
#include "AIChatCommon.h"

#include "SumatraLog.h"

// sumatrapdfrestrict.ini: the AIChat policy, which also needs the internet
// (the agents talk to their services) and the disk (they run as processes)
bool IsAIChatAllowed() {
    return HasPermission(Perm::AIChat | Perm::InternetAccess | Perm::DiskAccess);
}

bool IsAIChatAvailable() {
    if (!IsAIChatAllowed()) {
        return false;
    }
#if OS_WASM
    // no processes to run the agents in
    return false;
#elif defined(SUMATRA_NG)
    return true;
#else
    return HasWebView();
#endif
}

bool IsAIChatSupportedForFile(Str filePath, Kind engineKind) {
    if (len(filePath) == 0) {
        return false;
    }
    // Comics, image folders, single images, and DjVu have no useful text/agent
    // payload for chat (menu/context hide these via IsAIChatSupportedForTab).
    if (engineKind == kindEngineComicBooks || engineKind == kindEngineImageDir || engineKind == kindEngineImage ||
        engineKind == kindEngineDjVu) {
        return false;
    }
    FileType kind = GuessFileTypeFromName(filePath);
    return kind == FileType::PDF;
}

bool IsAIChatSupportedForTab(WindowTab* tab) {
    if (!tab || tab->IsAboutTab() || len(tab->filePath) == 0) {
        return false;
    }
    return IsAIChatSupportedForFile(tab->filePath, tab->GetEngineType());
}

static int ParseJsonHex4(Str s, int start) {
    if (start + 4 > len(s)) {
        return -1;
    }
    int v = 0;
    for (int i = start; i < start + 4; i++) {
        char c = s.s[i];
        int d = c >= '0' && c <= '9'   ? c - '0'
                : c >= 'a' && c <= 'f' ? c - 'a' + 10
                : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                       : -1;
        if (d < 0) {
            return -1;
        }
        v = v * 16 + d;
    }
    return v;
}

static void AppendUtf8Codepoint(str::Builder& buf, int cp) {
    if (cp < 0x80) {
        buf.AppendChar((char)cp);
    } else if (cp < 0x800) {
        buf.AppendChar((char)(0xc0 | (cp >> 6)));
        buf.AppendChar((char)(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        buf.AppendChar((char)(0xe0 | (cp >> 12)));
        buf.AppendChar((char)(0x80 | ((cp >> 6) & 0x3f)));
        buf.AppendChar((char)(0x80 | (cp & 0x3f)));
    } else {
        buf.AppendChar((char)(0xf0 | (cp >> 18)));
        buf.AppendChar((char)(0x80 | ((cp >> 12) & 0x3f)));
        buf.AppendChar((char)(0x80 | ((cp >> 6) & 0x3f)));
        buf.AppendChar((char)(0x80 | (cp & 0x3f)));
    }
}

TempStr AIChatJsonStrTemp(Str json, Str key) {
    TempStr pattern = fmt("\"%s\":\"", key);
    Str rest;
    if (!str::Cut(json, pattern, nullptr, &rest)) {
        return {};
    }
    str::Builder buf;
    for (int i = 0; i < rest.len; i++) {
        char c = rest.s[i];
        if (c == '"') {
            break;
        }
        if (c == '\\' && i + 1 < rest.len) {
            i++;
            c = rest.s[i];
            if (c == 'n') {
                buf.AppendChar('\n');
            } else if (c == 't') {
                buf.AppendChar('\t');
            } else if (c == 'r') {
                buf.AppendChar('\r');
            } else if (c == 'b') {
                buf.AppendChar('\b');
            } else if (c == 'f') {
                buf.AppendChar('\f');
            } else if (c == 'u') {
                // Go's encoder writes <, > and & as \u003c etc.; others write non-ASCII so
                int cp = ParseJsonHex4(rest, i + 1);
                if (cp < 0) {
                    buf.AppendChar(c);
                    continue;
                }
                i += 4;
                if (cp >= 0xd800 && cp < 0xdc00 && i + 2 < rest.len && rest.s[i + 1] == '\\' && rest.s[i + 2] == 'u') {
                    int lo = ParseJsonHex4(rest, i + 3);
                    if (lo >= 0xdc00 && lo < 0xe000) {
                        cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                        i += 6;
                    }
                }
                AppendUtf8Codepoint(buf, cp);
            } else {
                // \\, \", \/
                buf.AppendChar(c);
            }
        } else {
            buf.AppendChar(c);
        }
    }
    return ToStrTemp(buf);
}

#if !defined(SUMATRA_NG)
MainWindow* AIChatFindMainWindowByFrame(HWND hwndFrame) {
    for (MainWindow* w : gWindows) {
        if (w->hwndFrame == hwndFrame) {
            return w;
        }
    }
    return nullptr;
}

#endif

AIChatJsonlReader::AIChatJsonlReader(Str path) {
    data = file::ReadFile(path);
    rest = data;
}

AIChatJsonlReader::~AIChatJsonlReader() {
    str::Free(data);
}

bool AIChatJsonlReader::Next(Str& line) {
    while (str::NextLine(rest, line, rest)) {
        if (len(line) > 0) {
            return true;
        }
    }
    return false;
}

void AIChatFreeSessions(Vec<AIChatSessionInfo>& sessions) {
    for (int i = 0; i < len(sessions); i++) {
        str::Free(sessions[i].sessionId);
        str::Free(sessions[i].display);
        str::Free(sessions[i].project);
    }
    VecReset(sessions);
}

void AIChatSortSessionsByTimestampDesc(Vec<AIChatSessionInfo>& sessions) {
    int n = len(sessions);
    for (int i = 0; i < n - 1; i++) {
        for (int j = 0; j < n - 1 - i; j++) {
            if (sessions[j].timestamp < sessions[j + 1].timestamp) {
                AIChatSessionInfo tmp = sessions[j];
                sessions[j] = sessions[j + 1];
                sessions[j + 1] = tmp;
            }
        }
    }
}

void AIChatCollectJsonlSessions(Str sessionDir, Str project, Vec<AIChatSessionInfo>& sessions) {
    constexpr int kUuidLen = 36;
    constexpr int kJsonlSuffixLen = 6;
    if (!dir::Exists(sessionDir)) {
        return;
    }
    DirIter di(sessionDir);
    di.includeFiles = true;
    di.includeDirs = false;
    for (DirIterEntry* de : di) {
        if (!str::EndsWithI(de->name, StrL(".jsonl"))) {
            continue;
        }
        int nameLen = len(de->name);
        if (nameLen < kUuidLen + kJsonlSuffixLen) {
            continue;
        }
        TempStr sessionId = str::DupTemp(Str(de->name.s, nameLen - kJsonlSuffixLen));
        bool duplicate = false;
        for (const AIChatSessionInfo& session : sessions) {
            if (str::Eq(session.sessionId, sessionId)) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        i64 mtime = AIChatFileTimeToMs(de->modificationTime);
        TempStr display;
        if (!AIChatFileCacheGet(de->filePath, de->size, mtime, &display)) {
            Str desc = AIChatSessionDescription(de->filePath);
            AIChatFileCacheSet(de->filePath, de->size, mtime, desc);
            display = str::DupTemp(desc);
            str::Free(desc);
        }
        AIChatSessionInfo session;
        session.sessionId = str::Dup(sessionId);
        session.display = str::Dup(display);
        session.project = str::Dup(project);
        session.timestamp = mtime;
        VecAppend(sessions, session);
    }
}

// a value parsed out of a session file, kept while the file's size and mtime
// hold: the session list is re-read on every tab switch
struct AIChatFileCacheEntry {
    i64 size = 0;
    i64 mtime = 0;
    Str value; // owned
};

struct AIChatFileCache {
    Mutex mu;
    dict::StrToInt idx{256}; // path -> index in entries
    Vec<AIChatFileCacheEntry> entries;
    ~AIChatFileCache() {
        for (AIChatFileCacheEntry& e : entries) {
            str::Free(e.value);
        }
    }
};

static AIChatFileCache gAIChatFileCache;

bool AIChatFileCacheGet(Str path, i64 size, i64 mtime, TempStr* valueOut) {
    AIChatFileCache& c = gAIChatFileCache;
    ScopedMutex lock(&c.mu);
    int idx = -1;
    if (!c.idx.Get(path, &idx)) {
        return false;
    }
    AIChatFileCacheEntry& e = c.entries[idx];
    if (e.size != size || e.mtime != mtime) {
        return false;
    }
    *valueOut = str::DupTemp(e.value);
    return true;
}

void AIChatFileCacheSet(Str path, i64 size, i64 mtime, Str value) {
    if (len(path) == 0) {
        return;
    }
    AIChatFileCache& c = gAIChatFileCache;
    ScopedMutex lock(&c.mu);
    int idx = len(c.entries);
    if (c.idx.Insert(path, idx, &idx)) {
        VecAppend(c.entries, AIChatFileCacheEntry{});
    } else {
        str::Free(c.entries[idx].value);
    }
    AIChatFileCacheEntry& e = c.entries[idx];
    e.size = size;
    e.mtime = mtime;
    e.value = str::Dup(value);
}

static TempStr AIChatProjectDirTemp(Str home, Str encodedDir, Str root) {
    return path::JoinTemp(path::JoinTemp(home, root), encodedDir);
}

void AIChatCollectProjectSessions(Str dir, const Str* roots, int rootCount, Vec<AIChatSessionInfo>& sessions) {
    TempStr home = GetHomeDirTemp();
    if (len(home) == 0) {
        return;
    }
    TempStr encodedDir = AIChatEncodeSessionDirTemp(dir);
    for (int i = 0; i < rootCount; i++) {
        AIChatCollectJsonlSessions(AIChatProjectDirTemp(home, encodedDir, roots[i]), dir, sessions);
    }
    AIChatSortSessionsByTimestampDesc(sessions);
}

TempStr AIChatFindProjectSessionTemp(Str dir, Str sessionId, const Str* roots, int rootCount) {
    TempStr home = GetHomeDirTemp();
    if (len(home) == 0) {
        return {};
    }
    TempStr encodedDir = AIChatEncodeSessionDirTemp(dir);
    TempStr fileName = fmt("%s.jsonl", sessionId);
    for (int i = 0; i < rootCount; i++) {
        TempStr path = path::JoinTemp(AIChatProjectDirTemp(home, encodedDir, roots[i]), fileName);
        if (file::Exists(path)) {
            return path;
        }
    }
    return {};
}

i64 AIChatFileTimeToMs(const FILETIME& ft) {
    return (i64)(FileTimeToU64(ft) / 10000);
}

// In-memory record of the most recent chat traffic (sent commands + received
// stream), for post-mortem debugging when a chat fails. Fed from AIChatLog, so
// every ">>>"/"<<<" line the app already logs is captured here too. Bounded: the
// whole buffer is dropped once it grows past the cap.
static Mutex gAIChatDbgMu;
static str::Builder gAIChatDbgLog;
constexpr int kAIChatDbgMaxBytes = 256 * 1024;

void AIChatDebugReset() {
    ScopedMutex lk(&gAIChatDbgMu);
    gAIChatDbgLog.Reset();
}

TempStr AIChatDebugGetTemp() {
    ScopedMutex lk(&gAIChatDbgMu);
    return str::DupTemp(ToStr(gAIChatDbgLog));
}

static TempStr LocalTimeStampTemp() {
    time_t t = time(nullptr);
    struct tm lt{};
    LocalTime(t, &lt);
    return fmt("%04d-%02d-%02d %02d:%02d:%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min,
               lt.tm_sec);
}

void AIChatLog(AIChatLogger* logger, Str direction, Str text) {
    if (len(text) == 0) {
        text = StrL("");
    }

    str::Builder entry;
    entry.Append(fmt("[%s] %s: ", LocalTimeStampTemp(), direction));
    entry.Append(text);
    if (entry.LastChar() != '\n') {
        entry.AppendChar('\n');
    }

    {
        ScopedMutex lk(&gAIChatDbgMu);
        if (len(gAIChatDbgLog) > kAIChatDbgMaxBytes) {
            gAIChatDbgLog.Reset();
        }
        gAIChatDbgLog.Append(ToStr(entry));
    }

    if (!logger) {
        return;
    }
    if (logger->logTag) {
        logf("%s %s: %s", logger->logTag, direction, text);
    }

    TempStr dir = GetSumatraDataDirTemp();
    if (len(dir) == 0 || len(logger->logFileName) == 0) {
        return;
    }
    TempStr path = path::JoinTemp(dir, logger->logFileName);
    if (len(path) == 0 || !logger->mutex) {
        return;
    }

    logger->mutex->Lock();
    file::FileHandle h = file::OpenReadWrite(path, true);
    if (h != file::kInvalidFileHandle) {
        file::SeekEnd(h);
        file::WriteAll(h, ToStr(entry));
        file::Close(h);
    }
    logger->mutex->Unlock();
}

#if defined(SUMATRA_NG)
// --- the "not installed" dialog ---------------------------------------------

struct NotInstalledDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    Str title;       // owned
    Str instruction; // owned
    Str docUri;      // owned
};

static NotInstalledDlg gNotInstalled;

struct NotInstalledView {
    static void OnOk(NotInstalledView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnLearnMore(NotInstalledView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

static gp::Entity<NotInstalledView> gNotInstalledView;

bool IsAIChatNotInstalledDialogVisible() {
    return gNotInstalled.visible;
}

void CloseAIChatNotInstalledDialog() {
    if (!gNotInstalled.visible) {
        return;
    }
    gNotInstalled.visible = false;
    str::FreePtr(&gNotInstalled.title);
    str::FreePtr(&gNotInstalled.instruction);
    str::FreePtr(&gNotInstalled.docUri);
    AppShellInvalidate(gNotInstalled.win);
}

void NotInstalledView::OnOk(NotInstalledView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseAIChatNotInstalledDialog();
    gp::Notify(cx);
}

void NotInstalledView::OnLearnMore(NotInstalledView*, gp::Ctx* cx, const gp::ClickEvent*) {
    TempStr uri = str::DupTemp(gNotInstalled.docUri);
    CloseAIChatNotInstalledDialog();
    LaunchDocumentation(uri);
    gp::Notify(cx);
}

void AIChatShowNotInstalledDialog(MainWindow* win, const AIChatNotInstalledDialogArgs& args) {
    CloseAIChatNotInstalledDialog();
    gNotInstalled.win = win;
    gNotInstalled.title = str::Dup(args.windowTitle);
    gNotInstalled.instruction = str::Dup(args.mainInstruction);
    gNotInstalled.docUri = str::Dup(args.docUri);
    gNotInstalled.visible = true;
    DialogsTrackFrameDialog(
        IsAIChatNotInstalledDialogVisible, [] { return gNotInstalled.win; }, CloseAIChatNotInstalledDialog);
    logf("AIChatShowNotInstalledDialog: '%s'\n", gNotInstalled.instruction);
    AppShellInvalidate(win);
}

gp::El* AIChatNotInstalledDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gNotInstalled.visible || gNotInstalled.win != win) {
        return nullptr;
    }
    if (!gNotInstalledView.IsValid()) {
        gNotInstalledView = gp::EntityNewState<NotInstalledView>(cx->app);
    }
    const gp::Theme& th = gp::ThemeNow(cx->app);
    TempStr content = fmt(Tr("See %s for setup instructions.").s, Tr("AI Chat documentation"));

    gp::El* body = gp::Div(cx->a)->FlexCol()->Gap(8);
    body->Child(gp::TextEl(cx->a, GpuiDup(cx->a, gNotInstalled.instruction))->Font(14)->Fg(th.foreground));
    body->Child(gp::TextEl(cx->a, GpuiDup(cx->a, content))->Font(13)->Fg(th.mutedFg));

    gp::El* learnMore = gpc::Button::New(cx, GStrL("aichat-learn-more"))
                            ->Label(ToGpui(Tr("Learn more")))
                            ->WithSize(gp::UiSize::Small)
                            ->OnClick(gp::ListenTo(gNotInstalledView, &NotInstalledView::OnLearnMore))
                            ->IntoEl();
    gp::El* footer = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->ItemsCenter()->Gap(8);
    footer->Child(learnMore);
    footer->Child(gp::Div(cx->a)->Flex1());
    footer->Child(gpc::Button::New(cx, GStrL("aichat-ok"))
                      ->Label(ToGpui(Tr("OK")))
                      ->Primary()
                      ->WithSize(gp::UiSize::Small)
                      ->OnClick(gp::ListenTo(gNotInstalledView, &NotInstalledView::OnOk))
                      ->IntoEl());

    return gpc::Dialog::New(cx)
        ->Open(true)
        ->Title(GpuiDup(cx->a, gNotInstalled.title))
        ->Body(body)
        ->Footer(footer)
        ->W(460)
        ->OnClose(gp::ListenTo(gNotInstalledView, &NotInstalledView::OnOk))
        ->IntoEl(gp::WindowSize(cx->win));
}

#else
constexpr int kBtnIdAIChatLearnMore = 100;

static HRESULT CALLBACK AIChatNotInstalledDialogCallback(HWND /*hwnd*/, UINT msg, WPARAM wParam, LPARAM /*lParam*/,
                                                         LONG_PTR lpRefData) {
    Str docUri = lpRefData ? *(Str*)lpRefData : Str{};
    switch (msg) {
        case TDN_HYPERLINK_CLICKED:
            LaunchDocumentation(docUri);
            break;
        case TDN_BUTTON_CLICKED:
            if ((int)wParam == kBtnIdAIChatLearnMore) {
                LaunchDocumentation(docUri);
                return S_FALSE;
            }
            break;
    }
    return S_OK;
}

void AIChatShowNotInstalledDialog(const AIChatNotInstalledDialogArgs& args) {
    Str linkLabel = Tr("AI Chat documentation");
    TempStr link = fmt(R"(<a href="#">%s</a>)", linkLabel);
    TempStr content = fmt(Tr("See %s for setup instructions.").s, link);

    TASKDIALOG_BUTTON buttons[2];
    buttons[0].nButtonID = IDOK;
    buttons[0].pszButtonText = CWStrTemp(Tr("OK"));
    buttons[1].nButtonID = kBtnIdAIChatLearnMore;
    buttons[1].pszButtonText = CWStrTemp(Tr("Learn more"));

    TASKDIALOGCONFIG dialogConfig{};
    DWORD flags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_ENABLE_HYPERLINKS;
    if (trans::IsCurrLangRtl()) {
        flags |= TDF_RTL_LAYOUT;
    }
    dialogConfig.cbSize = sizeof(TASKDIALOGCONFIG);
    dialogConfig.pszWindowTitle = CWStrTemp(args.windowTitle);
    dialogConfig.pszMainInstruction = CWStrTemp(args.mainInstruction);
    dialogConfig.pszContent = CWStrTemp(content);
    dialogConfig.nDefaultButton = IDOK;
    dialogConfig.dwFlags = (TASKDIALOG_FLAGS)flags;
    dialogConfig.pfCallback = AIChatNotInstalledDialogCallback;
    dialogConfig.lpCallbackData = (LONG_PTR)&args.docUri;
    dialogConfig.pButtons = buttons;
    dialogConfig.cButtons = dimof(buttons);
    dialogConfig.pszMainIcon = TD_INFORMATION_ICON;

    TaskDialogIndirect(&dialogConfig, nullptr, nullptr, nullptr);
}

#endif

#if !defined(SUMATRA_NG)
TempStr AIChatFindExecutableTemp(const StrVec& fullPathCandidates, Str searchExeName, Str searchNameNoExt) {
#ifdef _MSC_VER
    for (int i = 0; i < len(fullPathCandidates); i++) {
        if (file::Exists(fullPathCandidates[i])) {
            // copy into the temp arena: callers pass a local StrVec that is
            // destroyed on return, so returning a view into it would dangle
            return str::DupTemp(fullPathCandidates[i]);
        }
    }
    // PATH only, never the current directory (see FindExeInPathEnvTemp)
    TempStr found = FindExeInPathEnvTemp(searchExeName);
    if (len(found) == 0 && len(searchNameNoExt) > 0) {
        found = FindExeInPathEnvTemp(str::JoinTemp(searchNameNoExt, StrL(".exe")));
    }
    if (len(found) > 0) {
        return found;
    }
#endif
    return {};
}

#endif

int AIChatFindModelInList(const StrVec& models, Str model) {
    if (len(model) == 0) {
        return -1;
    }
    for (int i = 0; i < len(models); i++) {
        if (str::EqI(models[i], model)) {
            return i;
        }
    }
    return -1;
}

void AIChatAppendModelUnique(StrVec& models, Str model) {
    str::TrimWsBoth(model);
    if (len(model) == 0 || AIChatFindModelInList(models, model) >= 0) {
        return;
    }
    TempStr norm = str::DupTemp(model);
    str::ToLowerInPlace(norm);
    models.Append(norm);
}

// the saved model if it's in the list, else defaultModel
Str AIChatResolveModel(const StrVec& models, Str model, Str defaultModel) {
    int idx = AIChatFindModelInList(models, model);
    if (idx >= 0) {
        return models[idx];
    }
    idx = AIChatFindModelInList(models, defaultModel);
    if (idx >= 0) {
        return models[idx];
    }
    return defaultModel;
}

TempStr AIChatModelDisplayNameTemp(Str model, Str defaultDisplay) {
    if (len(model) == 0) {
        return str::DupTemp(defaultDisplay ? defaultDisplay : StrL(""));
    }
    TempStr dup = str::DupTemp(model);
    if (len(dup) > 0) {
        dup.s[0] = (char)toupper((unsigned char)dup.s[0]);
    }
    return dup;
}

#if !defined(SUMATRA_NG)
// no stray '%' in the CSS or JS: this goes through fmt(). Placeholders:
// markdown-it.min.js host, the :root css variables, the body class
static const char* kAIChatHtmlFmt = R"(<!DOCTYPE html><html><head><meta charset='utf-8'>
<script src='%smarkdown-it.min.js'></script>
<style>
:root { %s }
* { box-sizing: border-box; }
html, body { margin: 0; padding: 0; }
body { font-family: var(--font); font-size: var(--font-size); line-height: var(--line-height);
  background: var(--bg); color: var(--fg); padding: 8px 10px 12px 10px; overflow-wrap: anywhere; }
#chat { display: flex; flex-direction: column; align-items: stretch; gap: 10px; }
.user, .assistant, .error { padding: var(--pad); border-radius: 10px; }
.user { align-self: flex-end; margin-left: 24px; background: var(--user-bg);
  border-bottom-right-radius: 3px; white-space: pre-wrap; }
.assistant { background: var(--assistant-bg); border: 1px solid var(--border); border-bottom-left-radius: 3px; }
.tool { color: var(--muted); font-size: 0.85em; font-style: italic; padding: 1px 0;
  padding-inline-start: 8px; border-inline-start: 3px solid var(--border); white-space: pre-wrap; }
.error { color: var(--error); background: var(--error-bg); border: 1px solid var(--error); }
/* the classic look: plain text, a line before each question */
body.plain #chat { gap: 4px; }
body.plain .user { align-self: stretch; margin: 6px 0 0 0; padding: 6px 0 2px 0; background: none;
  color: var(--user); font-weight: bold; border-radius: 0; border-top: 1px solid var(--border); }
body.plain .assistant { background: none; border: none; padding: 0; border-radius: 0; }
body.plain .error { background: none; border: none; padding: 2px 0; font-weight: bold; }
/* markdown inside replies */
.assistant > :first-child { margin-top: 0; }
.assistant > :last-child { margin-bottom: 0; }
p { margin: 0 0 0.6em 0; }
h1, h2, h3, h4, h5, h6 { margin: 0.8em 0 0.3em 0; line-height: 1.25; }
h1 { font-size: 1.3em; } h2 { font-size: 1.2em; } h3 { font-size: 1.1em; } h4, h5, h6 { font-size: 1em; }
ul, ol { margin: 0 0 0.6em 0; padding: 0; padding-inline-start: 1.4em; }
li { margin: 0.15em 0; }
li > p { margin: 0; }
blockquote { margin: 0 0 0.6em 0; padding: 2px 0; padding-inline-start: 10px;
  border-inline-start: 3px solid var(--border); color: var(--muted); }
hr { border: none; border-top: 1px solid var(--border); margin: 0.8em 0; }
a { color: var(--link); }
pre { background: var(--code-bg); padding: 8px; border-radius: 6px; overflow-x: auto; margin: 0 0 0.6em 0;
  font-size: 0.92em; line-height: 1.4; }
code { font-family: Consolas, 'Cascadia Mono', monospace; background: var(--code-bg); padding: 1px 4px;
  border-radius: 3px; font-size: 0.92em; }
pre code { background: none; padding: 0; font-size: 1em; }
table { border-collapse: collapse; margin: 0 0 0.6em 0; }
th, td { border: 1px solid var(--border); padding: 3px 6px; text-align: start; vertical-align: top; }
th { background: var(--code-bg); }
/* the Windows 11 themes: WinUI's radii (8 for the messages, 4 inside them),
   the replies on cards and a thin scrollbar without arrows */
html:has(> body.win11) { scrollbar-gutter: stable; }
body.win11 { padding: 8px 2px 12px 12px; }
body.win11 #chat { gap: 12px; }
body.win11 .user, body.win11 .assistant, body.win11 .error { border-radius: 8px; }
body.win11 .user { background: var(--win11-user-bg); border: 1px solid var(--win11-user-border);
  border-bottom-right-radius: 4px; padding: 8px 12px; margin-left: 32px; line-height: 1.48; }
body.win11 .assistant { background: var(--card-bg); border-color: var(--card-stroke);
  padding: var(--card-pad); box-shadow: 0 1px 2px var(--card-shadow); }
body.win11 .tool { display: inline-flex; align-items: center; gap: 7px; align-self: flex-start; font-style: normal;
  font-size: 0.84em; background: var(--code-bg); border: 1px solid var(--card-stroke);
  border-radius: 4px; padding: 3px 10px 3px 8px; opacity: 0.92; }
body.win11 .tool::before { content: ''; width: 3px; height: 12px; border-radius: 2px;
  background: var(--accent); flex-shrink: 0; }
body.win11 .error { padding: 8px 12px; }
body.win11.plain .user, body.win11.plain .assistant, body.win11.plain .error { border-radius: 0; }
body.win11.plain .user { background: none; border: none; border-top: 1px solid var(--border);
  padding: 6px 0 2px 0; margin: 6px 0 0 0; }
body.win11.plain .assistant { background: none; border: none; box-shadow: none; padding: 0; }
body.win11 h1, body.win11 h2, body.win11 h3, body.win11 h4, body.win11 h5, body.win11 h6 {
  font-weight: 600; margin: 0.9em 0 0.35em 0; }
body.win11 p { margin: 0 0 0.65em 0; }
body.win11 li { margin: 0.2em 0; }
body.win11 blockquote { border-left: 3px solid var(--accent); background: var(--code-bg);
  padding: 6px 10px; border-radius: 0 4px 4px 0; }
body.win11 pre { border-radius: 4px; border: 1px solid var(--card-stroke);
  padding: 10px 12px; margin: 0.4em 0 0.7em 0; }
body.win11 code { border-radius: 4px; padding: 1px 5px; }
body.win11 pre code { padding: 0; }
.table-wrap { overflow-x: auto; margin: 0 0 0.7em 0; }
body.win11 .table-wrap { border: 1px solid var(--card-stroke); border-radius: 4px; }
body.win11 .table-wrap table { margin: 0; font-size: 0.94em; border: none; }
body.win11 th, body.win11 td { border-color: var(--card-stroke); padding: 6px 9px; }
body.win11 .table-wrap tr:first-child th { border-top: none; }
body.win11 .table-wrap tr:last-child td { border-bottom: none; }
body.win11 .table-wrap tr > :first-child { border-left: none; }
body.win11 .table-wrap tr > :last-child { border-right: none; }
body.win11 hr { border-top-color: var(--card-stroke); margin: 0.9em 0; }
.math-display { display: block; overflow-x: auto; text-align: center; padding: 8px 10px;
  margin: 0.5em 0 0.7em 0; }
body.win11 .math-display { background: var(--code-bg); border: 1px solid var(--card-stroke); border-radius: 4px; }
math { font-family: 'Cambria Math', 'STIX Two Math', 'Latin Modern Math', serif; font-size: 1.04em; }
.math-display math { font-size: 1.1em; }
html:has(> body.win11)::-webkit-scrollbar { width: 10px; height: 10px; background: transparent; }
html:has(> body.win11)::-webkit-scrollbar-button { display: none; width: 0; height: 0; }
html:has(> body.win11)::-webkit-scrollbar-track { background: transparent; }
html:has(> body.win11)::-webkit-scrollbar-thumb { background: var(--scroll-thumb); border: 3px solid transparent;
  background-clip: padding-box; border-radius: 10px; min-height: 32px; }
html:has(> body.win11)::-webkit-scrollbar-thumb:hover { background: var(--scroll-thumb-hover); border-width: 2px; }
html:has(> body.win11)::-webkit-scrollbar-corner { background: transparent; }
</style></head><body class='%s'><div id='chat'></div>
<script>
var chatDiv = document.getElementById('chat');
var plain = document.body.classList.contains('plain');
var currentBlock = null;
var currentRaw = '';
// raw HTML stays text; bare URLs become links, like GitHub
var md = typeof markdownit === 'function' ? markdownit({ linkify: true }) : null;
// 'rtl' when a text has more right-to-left words (Arabic, Hebrew, ...) than
// other words, or as many and starts with one. Not the first strong letter, as
// dir='auto' does: an Arabic reply often starts a line with an English term.
// URLs and paths don't count.
var rtlScript = /^[\p{Script=Arabic}\p{Script=Hebrew}\p{Script=Syriac}\p{Script=Thaana}\p{Script=Nko}]/u;
function textDir(text) {
  var words = text.replace(/\S*[\/\\:]\S*/g, ' ').match(/[\p{L}\p{M}]+/gu) || [];
  var rtl = words.filter(function (w) { return rtlScript.test(w); }).length;
  var ltr = words.length - rtl;
  if (rtl === ltr && rtl > 0) return rtlScript.test(words[0]) ? 'rtl' : 'ltr';
  return rtl > ltr ? 'rtl' : 'ltr';
}
// a direction for each paragraph, heading, list and table; list items and
// cells follow their list or table, so the bullets stay on one side
function setTextDirs(root) {
  for (var el of root.querySelectorAll('p, h1, h2, h3, h4, h5, h6, ul, ol, blockquote, table')) {
    if (el.tagName === 'P' && el.closest('li')) continue;
    el.dir = textDir(el.textContent || '');
  }
  for (var pre of root.querySelectorAll('pre')) {
    pre.dir = 'ltr';
  }
}
function addUser(text) {
  flushBlock();
  var d = document.createElement('div');
  d.className = 'user';
  d.textContent = plain ? 'You: ' + text : text;
  d.dir = textDir(text);
  chatDiv.appendChild(d);
  scrollToBottom();
}
function addTool(text) {
  flushBlock();
  var d = document.createElement('div');
  d.className = 'tool';
  d.textContent = text;
  d.dir = textDir(text);
  chatDiv.appendChild(d);
  scrollToBottom();
}
function addError(text) {
  flushBlock();
  var d = document.createElement('div');
  d.className = 'error';
  d.textContent = text;
  d.dir = textDir(text);
  chatDiv.appendChild(d);
  scrollToBottom();
}
)";

static const char* kAIChatMathJs = R"(var MATH_NS = 'http://www.w3.org/1998/Math/MathML';
var TEX_SYMS = {
  alpha:'\u03b1', beta:'\u03b2', gamma:'\u03b3', delta:'\u03b4', epsilon:'\u03f5', varepsilon:'\u03b5',
  zeta:'\u03b6', eta:'\u03b7', theta:'\u03b8', vartheta:'\u03d1', iota:'\u03b9', kappa:'\u03ba',
  lambda:'\u03bb', mu:'\u03bc', nu:'\u03bd', xi:'\u03be', pi:'\u03c0', varpi:'\u03d6', rho:'\u03c1',
  sigma:'\u03c3', tau:'\u03c4', upsilon:'\u03c5', phi:'\u03d5', varphi:'\u03c6', chi:'\u03c7',
  psi:'\u03c8', omega:'\u03c9',
  Gamma:'\u0393', Delta:'\u0394', Theta:'\u0398', Lambda:'\u039b', Xi:'\u039e', Pi:'\u03a0',
  Sigma:'\u03a3', Upsilon:'\u03a5', Phi:'\u03a6', Psi:'\u03a8', Omega:'\u03a9',
  cdot:'\u00b7', times:'\u00d7', div:'\u00f7', pm:'\u00b1', mp:'\u2213', le:'\u2264', leq:'\u2264',
  ge:'\u2265', geq:'\u2265', ne:'\u2260', neq:'\u2260', approx:'\u2248', equiv:'\u2261', sim:'\u223c',
  propto:'\u221d', infty:'\u221e', partial:'\u2202', nabla:'\u2207', sum:'\u2211', prod:'\u220f',
  int:'\u222b', iint:'\u222c', oint:'\u222e', degree:'\u00b0', deg:'deg',
  to:'\u2192', rightarrow:'\u2192', leftarrow:'\u2190', Rightarrow:'\u21d2', Leftarrow:'\u21d0',
  leftrightarrow:'\u2194', Leftrightarrow:'\u21d4', mapsto:'\u21a6',
  forall:'\u2200', exists:'\u2203', in:'\u2208', notin:'\u2209', subset:'\u2282', subseteq:'\u2286',
  cup:'\u222a', cap:'\u2229', land:'\u2227', lor:'\u2228', neg:'\u00ac',
  ldots:'\u2026', cdots:'\u22ef', dots:'\u2026', prime:'\u2032', perp:'\u22a5', parallel:'\u2225',
  angle:'\u2220', triangle:'\u25b3', bullet:'\u2022', star:'\u22c6', circ:'\u2218'
};
var TEX_FUNCS = new Set(['sin','cos','tan','cot','sec','csc','arcsin','arccos','arctan',
  'sinh','cosh','tanh','log','ln','lg','exp','lim','max','min','sup','inf','det','mod']);
function mel(tag, attrs) {
  var el = document.createElementNS(MATH_NS, tag);
  if (attrs) { for (var k in attrs) el.setAttribute(k, attrs[k]); }
  return el;
}
function mtxt(tag, text, attrs) {
  var el = mel(tag, attrs);
  el.textContent = text;
  return el;
}
function texToMathML(src, display) {
  var i = 0, n = src.length;
  function skipWs() { while (i < n && /\s/.test(src[i])) i++; }
  function readGroupText() {
    skipWs();
    if (src[i] === '{') {
      i++;
      var depth = 1, s = '';
      while (i < n && depth > 0) {
        if (src[i] === '{') depth++;
        else if (src[i] === '}') { depth--; if (depth === 0) { i++; break; } }
        s += src[i++];
      }
      return s;
    }
    return i < n ? src[i++] : '';
  }
  function parseAtom() {
    skipWs();
    if (i >= n) return null;
    var ch = src[i];
    if (ch === '{') { i++; var r = parseSeq('}'); if (src[i] === '}') i++; return r; }
    if (ch === '\\') {
      i++;
      if (i >= n) return mtxt('mo', '\\');
      var c = src[i];
      if (c === ' ' || c === ',' || c === ';' || c === ':') { i++; return mel('mspace', { width: c === ',' ? '0.18em' : '0.28em' }); }
      if (c === '!' ) { i++; return mel('mspace', { width: '0' }); }
      if (c === '{' || c === '}' || c === '$' || c === '_' || c === '#' || c === '&') { i++; return mtxt('mo', c); }
      if (c === '\\') { i++; return mtxt('mo', '\u21b5'); }
      var cmd = '';
      while (i < n && /[A-Za-z]/.test(src[i])) cmd += src[i++];
      if (cmd === 'left' || cmd === 'right' || cmd === 'big' || cmd === 'Big' || cmd === 'bigg' || cmd === 'Bigg') {
        skipWs();
        if (src[i] === '.') { i++; return mel('mrow'); }
        if (src[i] === '\\') return parseAtom();
        return i < n ? mtxt('mo', src[i++]) : mel('mrow');
      }
      if (cmd === 'frac' || cmd === 'dfrac' || cmd === 'tfrac') {
        var num = parseAtom() || mel('mrow');
        var den = parseAtom() || mel('mrow');
        var f = mel('mfrac'); f.appendChild(num); f.appendChild(den); return f;
      }
      if (cmd === 'sqrt') {
        skipWs();
        if (src[i] === '[') {
          i++;
          var idx = parseSeq(']');
          if (src[i] === ']') i++;
          var body = parseAtom() || mel('mrow');
          var rt = mel('mroot'); rt.appendChild(body); rt.appendChild(idx); return rt;
        }
        var sq = mel('msqrt'); sq.appendChild(parseAtom() || mel('mrow')); return sq;
      }
      if (cmd === 'text' || cmd === 'textrm' || cmd === 'mathrm' || cmd === 'operatorname' || cmd === 'mbox') {
        return mtxt('mtext', readGroupText());
      }
      if (cmd === 'mathbf' || cmd === 'boldsymbol' || cmd === 'bm') {
        var bf = parseAtom() || mel('mrow'); bf.setAttribute('mathvariant', 'bold'); return bf;
      }
      if (cmd === 'mathit') {
        var it = parseAtom() || mel('mrow'); it.setAttribute('mathvariant', 'italic'); return it;
      }
      if (cmd === 'vec' || cmd === 'overline' || cmd === 'bar' || cmd === 'hat' || cmd === 'tilde') {
        var ov = mel('mover', { accent: 'true' });
        ov.appendChild(parseAtom() || mel('mrow'));
        var acc = cmd === 'vec' ? '\u2192' : cmd === 'hat' ? '\u005e' : cmd === 'tilde' ? '\u007e' : '\u00af';
        ov.appendChild(mtxt('mo', acc));
        return ov;
      }
      if (cmd === 'underline') {
        var un = mel('munder');
        un.appendChild(parseAtom() || mel('mrow'));
        un.appendChild(mtxt('mo', '_'));
        return un;
      }
      if (cmd === 'quad' || cmd === 'qquad') { return mel('mspace', { width: cmd === 'quad' ? '1em' : '2em' }); }
      if (cmd === 'cdotp') return mtxt('mo', '\u00b7');
      if (TEX_SYMS[cmd]) {
        var sym = TEX_SYMS[cmd];
        var isId = /^[A-Za-z\u0370-\u03ff]$/.test(sym);
        return mtxt(isId ? 'mi' : 'mo', sym);
      }
      if (TEX_FUNCS.has(cmd)) return mtxt('mi', cmd, { mathvariant: 'normal' });
      return mtxt('mi', cmd || c);
    }
    if (/[0-9]/.test(ch)) {
      var num = '';
      while (i < n && /[0-9.,]/.test(src[i])) num += src[i++];
      return mtxt('mn', num);
    }
    if (/[A-Za-z]/.test(ch)) { i++; return mtxt('mi', ch); }
    if (ch === '-') { i++; return mtxt('mo', '\u2212'); }
    i++;
    return mtxt('mo', ch);
  }
  function parseFactor() {
    var base = parseAtom();
    if (!base) return null;
    var sub = null, sup = null;
    while (true) {
      skipWs();
      if (src[i] === '_' && !sub) { i++; sub = parseAtom() || mel('mrow'); }
      else if (src[i] === '^' && !sup) { i++; sup = parseAtom() || mel('mrow'); }
      else break;
    }
    if (sub && sup) { var ss = mel('msubsup'); ss.appendChild(base); ss.appendChild(sub); ss.appendChild(sup); return ss; }
    if (sub) { var sb = mel('msub'); sb.appendChild(base); sb.appendChild(sub); return sb; }
    if (sup) { var sp = mel('msup'); sp.appendChild(base); sp.appendChild(sup); return sp; }
    return base;
  }
  function parseSeq(stop) {
    var row = mel('mrow');
    while (i < n) {
      skipWs();
      if (stop && src[i] === stop) break;
      if (src[i] === '_' || src[i] === '^') { row.appendChild(mel('mi')); }
      var node = parseFactor();
      if (!node) break;
      row.appendChild(node);
    }
    return row.childNodes.length === 1 ? row.firstChild : row;
  }
  var m = mel('math', { display: display ? 'block' : 'inline' });
  m.appendChild(parseSeq(null));
  return m;
}
function extractMath(src) {
  var items = [];
  function tok(tex, display) {
    var id = items.length;
    items.push({ tex: tex, display: display });
    return 'SMATHTOK' + id + 'END';
  }
  // protect fenced and inline code spans before matching math delimiters
  var code = [];
  var s = src.replace(/```[\s\S]*?```|`[^`\n]*`/g, function(m) {
    var id = code.length;
    code.push(m);
    return 'SCODETOK' + id + 'END';
  });
  s = s.replace(/\$\$([\s\S]+?)\$\$/g, function(_, t) { return tok(t.trim(), true); });
  s = s.replace(/\\\[([\s\S]+?)\\\]/g, function(_, t) { return tok(t.trim(), true); });
  s = s.replace(/\\\(([\s\S]+?)\\\)/g, function(_, t) { return tok(t.trim(), false); });
  // inline $...$ (pandoc-like): not after a word char, no space or digit after
  // the opening $, no space before the closing one and no word char after it,
  // so prices ("$5-$10") and shell text ("$HOME/$USER") stay plain text
  s = s.replace(/(^|[^\w\\$])\$(?![\s\d$])([^\n$]*?[^\s\\])\$(?![\w$])/g, function(_, pre, t) {
    return pre + tok(t, false);
  });
  s = s.replace(/SCODETOK(\d+)END/g, function(_, id) { return code[Number(id)]; });
  return { text: s, items: items };
}
function restoreMath(root, items) {
  if (!items.length) return;
  var re = /SMATHTOK(\d+)END/g;
  var walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
  var nodes = [];
  var tn;
  while ((tn = walker.nextNode())) {
    if (tn.nodeValue && tn.nodeValue.indexOf('SMATHTOK') !== -1) nodes.push(tn);
  }
  for (var node of nodes) {
    var text = node.nodeValue;
    var frag = document.createDocumentFragment();
    var last = 0, match;
    re.lastIndex = 0;
    while ((match = re.exec(text)) !== null) {
      if (match.index > last) frag.appendChild(document.createTextNode(text.slice(last, match.index)));
      var item = items[Number(match[1])];
      try {
        var mathEl = texToMathML(item.tex, item.display);
        if (item.display) {
          var wrap = document.createElement('div');
          wrap.className = 'math-display';
          wrap.appendChild(mathEl);
          frag.appendChild(wrap);
        } else {
          frag.appendChild(mathEl);
        }
      } catch (_) {
        frag.appendChild(document.createTextNode(item.tex));
      }
      last = match.index + match[0].length;
    }
    if (last < text.length) frag.appendChild(document.createTextNode(text.slice(last)));
    node.replaceWith(frag);
  }
}
function sanitizedMarkdown(markdown) {
  // math and scrollable tables only in the Windows 11 themes; the classic
  // themes render the markdown as before
  var modern = document.body.classList.contains('win11');
  var extracted = modern ? extractMath(markdown) : { text: markdown, items: [] };
  var t = document.createElement('template');
  t.innerHTML = md.render(extracted.text);
  var allowed = new Set(['A', 'BLOCKQUOTE', 'BR', 'CODE', 'DEL', 'S', 'EM', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6',
                         'HR', 'LI', 'OL', 'P', 'PRE', 'STRONG', 'TABLE', 'TBODY', 'TD', 'TH', 'THEAD', 'TR', 'UL']);
  var nodes = Array.from(t.content.querySelectorAll('*'));
  for (var el of nodes) {
    if (!allowed.has(el.tagName)) {
      el.replaceWith(document.createTextNode(el.textContent || ''));
      continue;
    }
    for (var attr of Array.from(el.attributes)) {
      var keep = el.tagName === 'A' && (attr.name === 'href' || attr.name === 'title');
      if (!keep) {
        el.removeAttribute(attr.name);
      }
    }
    if (el.tagName === 'A' && el.hasAttribute('href')) {
      try {
        var u = new URL(el.getAttribute('href'), location.href);
        if (!['http:', 'https:', 'mailto:'].includes(u.protocol)) el.removeAttribute('href');
      } catch (_) {
        el.removeAttribute('href');
      }
    }
  }
  for (var tbl of modern ? Array.from(t.content.querySelectorAll('table')) : []) {
    var tw = document.createElement('div');
    tw.className = 'table-wrap';
    tbl.replaceWith(tw);
    tw.appendChild(tbl);
  }
  restoreMath(t.content, extracted.items);
  return t.content;
})";

static const char* kAIChatHtmlTail = R"(
function appendText(text) {
  if (!currentBlock) {
    currentBlock = document.createElement('div');
    currentBlock.className = 'assistant';
    chatDiv.appendChild(currentBlock);
    currentRaw = '';
  }
  currentRaw += text;
  if (md) {
    var content = sanitizedMarkdown(currentRaw);
    setTextDirs(content);
    currentBlock.replaceChildren(content);
  } else {
    currentBlock.textContent = currentRaw;
    currentBlock.dir = textDir(currentRaw);
  }
  scrollToBottom();
}
function flushBlock() {
  currentBlock = null; currentRaw = '';
}
function clearChat() {
  chatDiv.innerHTML = '';
  flushBlock();
}
function scrollToBottom() {
  window.scrollTo(0, document.body.scrollHeight);
}
</script></body></html>)";

#endif

constexpr int kAIChatDefaultFontSize = 13;
constexpr float kAIChatDefaultLineSpacing = 1.5f;
constexpr int kAIChatDefaultPadding = 8;
constexpr char kAIChatDefaultFont[] = "Segoe UI";

// bgColor is the per-backend BgColor setting; "#ffffff" is its default value
// and means "follow the theme". An explicitly different color keeps the
// classic light chat colors on top of that background.
AIChatLook AIChatGetLook(Str bgColor) {
    AIChatLook res;
    AIChat* s = &gSettings->aiChat;
    // font, size, spacing, padding: the AIChat section, each with its default
    res.fontName = str::IsEmptyOrWhiteSpace(s->fontName) ? Str(kAIChatDefaultFont) : s->fontName;
    res.fontSize = s->fontSize > 0 ? limitValue(s->fontSize, 6, 72) : kAIChatDefaultFontSize;
    res.lineSpacing = s->lineSpacing > 0 ? limitValue(s->lineSpacing, 1.f, 3.f) : kAIChatDefaultLineSpacing;
    res.messagePadding = s->messagePadding >= 0 ? limitValue(s->messagePadding, 0, 64) : kAIChatDefaultPadding;
    res.bubbles = s->bubbles;

    bool followTheme = str::IsEmptyOrWhiteSpace(bgColor) || str::EqI(bgColor, StrL("#ffffff"));
    Color themeBg = ThemeControlBackgroundColor();
    bool dark = followTheme && !IsLightColor(themeBg);
    res.bg = followTheme ? themeBg : ParseColor(bgColor, kColWhite);
    res.fg = dark ? ThemeWindowTextColor() : MkRgb(0x22, 0x22, 0x22);
    res.muted = dark ? MkRgb(0xa0, 0xa0, 0xa0) : MkRgb(0x55, 0x55, 0x55);
    res.user = dark ? MkRgb(0x7f, 0xb3, 0xd5) : MkRgb(0x1a, 0x52, 0x76);
    // the boxes tint whatever the background is, so a custom BgColor still shows through
    res.userBg = dark ? MkRgb(0x2c, 0x4a, 0x6b) : MkRgb(0xdc, 0xe9, 0xf8);
    res.assistantBg = dark ? MkRgba(255, 255, 255, 15) : MkRgba(0, 0, 0, 9);
    res.border = dark ? MkRgba(255, 255, 255, 41) : MkRgba(0, 0, 0, 31);
    res.codeBg = dark ? MkRgba(255, 255, 255, 26) : MkRgba(0, 0, 0, 15);
    res.link = dark ? MkRgb(0x8a, 0xb4, 0xf8) : MkRgb(0x1a, 0x5f, 0xb4);
    if (followTheme && ThemeIsWin11()) {
        res.link = ThemeWindowLinkColor();
    }
    res.error = dark ? MkRgb(0xe7, 0x4c, 0x3c) : MkRgb(0xc0, 0x39, 0x2b);
    res.errorBg = dark ? MkRgba(231, 76, 60, 38) : MkRgba(192, 57, 43, 20);
    return res;
}

#if !defined(SUMATRA_NG)
// a font-family value: the name in quotes, with the characters that could end
// the quote or the declaration removed, then the default font as fallback
static TempStr AIChatCssFontFamilyTemp(Str name) {
    str::Builder b;
    b.Append(StrL("'"));
    for (int i = 0; i < len(name); i++) {
        char c = name.s[i];
        if (c == '\'' || c == '"' || c == ';' || c == '{' || c == '}' || c == '<' || c == '>' || c == '\\') {
            continue;
        }
        b.AppendChar(c);
    }
    b.Append(fmt("', '%s', sans-serif", StrL(kAIChatDefaultFont)));
    return str::DupTemp(ToStr(b));
}

// "#rrggbbaa"; no alpha is opaque
static TempStr AIChatCssColorTemp(Color c) {
    int a = GetAlpha(c);
    return fmt("%s%02x", ColorToCssTemp(c), a == 0 ? 255 : a);
}

TempStr AIChatFormatChatHtmlTemp(Str virtualHost, Str bgColor) {
    Str host = virtualHost ? virtualHost : StrL("");
    AIChatLook l = AIChatGetLook(bgColor);
    TempStr colorVars =
        fmt("--bg:%s; --fg:%s; --muted:%s; --user:%s; --user-bg:%s; --assistant-bg:%s; --border:%s; --code-bg:%s; "
            "--link:%s; --error:%s; --error-bg:%s;",
            AIChatCssColorTemp(l.bg), AIChatCssColorTemp(l.fg), AIChatCssColorTemp(l.muted), AIChatCssColorTemp(l.user),
            AIChatCssColorTemp(l.userBg), AIChatCssColorTemp(l.assistantBg), AIChatCssColorTemp(l.border),
            AIChatCssColorTemp(l.codeBg), AIChatCssColorTemp(l.link), AIChatCssColorTemp(l.error),
            AIChatCssColorTemp(l.errorBg));
    TempStr textVars = fmt("--font:%s; --font-size:%dpx; --line-height:%g; --pad:%dpx;",
                           AIChatCssFontFamilyTemp(l.fontName), l.fontSize, l.lineSpacing, l.messagePadding);
    // card, accent, and scrollbar colors for body.win11 (a custom BgColor keeps light chat colors)
    bool followTheme = str::IsEmptyOrWhiteSpace(bgColor) || str::EqI(bgColor, StrL("#ffffff"));
    bool lightBg = !followTheme || IsLightColor(l.bg);
    Color accentCol = followTheme ? ThemeHotEdgeColor() : MkRgb(0x00, 0x5f, 0xb8);
    Color baseBg = followTheme ? l.bg : MkRgb(0xff, 0xff, 0xff);
    TempStr accentCss = ColorToCssTemp(accentCol);
    TempStr win11UserBg = ColorToCssTemp(BlendOver(accentCol, baseBg, lightBg ? 0x1f : 0x38));
    TempStr win11UserBorder = ColorToCssTemp(BlendOver(accentCol, baseBg, lightBg ? 0x3d : 0x5c));
    Str cardBg = lightBg ? StrL("rgba(255,255,255,0.72)") : StrL("rgba(255,255,255,0.055)");
    Str cardStroke = lightBg ? StrL("rgba(0,0,0,0.06)") : StrL("rgba(255,255,255,0.08)");
    Str cardShadow = lightBg ? StrL("rgba(0,0,0,0.04)") : StrL("rgba(0,0,0,0.18)");
    Str scrollThumb = lightBg ? StrL("rgba(0,0,0,0.32)") : StrL("rgba(255,255,255,0.32)");
    Str scrollThumbHover = lightBg ? StrL("rgba(0,0,0,0.52)") : StrL("rgba(255,255,255,0.52)");
    bool customPad = l.messagePadding != kAIChatDefaultPadding;
    Str cardPad = customPad ? StrL("var(--pad)") : StrL("10px 14px");
    TempStr win11Vars =
        fmt("--accent:%s; --win11-user-bg:%s; --win11-user-border:%s; --card-bg:%s; --card-stroke:%s; "
            "--card-shadow:%s; --card-pad:%s; --scroll-thumb:%s; --scroll-thumb-hover:%s;",
            accentCss, win11UserBg, win11UserBorder, cardBg, cardStroke, cardShadow, cardPad, scrollThumb,
            scrollThumbHover);
    TempStr cssVars = fmt("%s %s %s", colorVars, win11Vars, textVars);
    Str bodyClass = l.bubbles ? StrL("bubbles") : StrL("plain");
    if (ThemeIsWin11()) {
        bodyClass = str::JoinTemp(bodyClass, StrL(" win11"));
    }
    TempStr head = fmt(kAIChatHtmlFmt, host, cssVars, bodyClass);
    return str::JoinTemp(str::JoinTemp(head, Str(kAIChatMathJs)), Str(kAIChatHtmlTail));
}
#endif

// what a change to the chat's look has to rebuild the page for
Str AIChatStyleSnapshot() {
    if (!gSettings) {
        return {};
    }
    AIChat* s = &gSettings->aiChat;
    TempStr res = fmt("%s|%d|%g|%d|%d|%s|%s|%s|%s|%s", s->fontName, s->fontSize, s->lineSpacing, s->messagePadding,
                      s->bubbles ? 1 : 0, gSettings->claudeCode.bgColor.s, gSettings->grokBuild.bgColor.s,
                      gSettings->codexBuild.bgColor.s, gSettings->antiGravity.bgColor.s, gSettings->customAI.bgColor.s);
    return str::Dup(res);
}

#if !defined(SUMATRA_NG)
void AIChatCloseProcess(HANDLE* processHandle, bool terminateIfRunning) {
    if (!processHandle || !*processHandle) {
        return;
    }
    HANDLE h = *processHandle;
    *processHandle = nullptr;
    if (terminateIfRunning && WaitForSingleObject(h, 0) == WAIT_TIMEOUT) {
        TerminateProcess(h, 0);
    }
    CloseHandle(h);
}

bool AIChatLaunchProcessWithStdoutPipe(Str cmdLine, Str cwd, AIChatProcessLaunchResult* out) {
    if (!out || len(cmdLine) == 0) {
        return false;
    }
    *out = {};

    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = nullptr;
    sa.bInheritHandle = TRUE;

    HANDLE hReadPipe;
    HANDLE hWritePipe;
    if (!CreatePipe(&hReadPipe, &hWritePipe, &sa, 0)) {
        return false;
    }
    SetHandleInformation(hReadPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.hStdOutput = hWritePipe;
    si.hStdError = hWritePipe;
    si.dwFlags = STARTF_USESTDHANDLES;

    PROCESS_INFORMATION pi = {};
    WCHAR* cmdLineW = CWStrTemp(cmdLine);
    WCHAR* dirW = cwd ? CWStrTemp(cwd) : nullptr;

    DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
    BOOL ok = CreateProcessW(nullptr, cmdLineW, nullptr, nullptr, TRUE, flags, AIChatChildEnvBlockTemp(),
                             cwd ? dirW : nullptr, &si, &pi);
    CloseHandle(hWritePipe);

    if (!ok) {
        CloseHandle(hReadPipe);
        return false;
    }

    CloseHandle(pi.hThread);
    out->ok = true;
    out->hProcess = pi.hProcess;
    out->hReadPipe = hReadPipe;
    out->processId = pi.dwProcessId;
    return true;
}

constexpr int kAIChatMaxCaptureBytes = 1024 * 1024;

// Run cmdLine and collect its stdout and stderr into out. Stops after
// timeoutMs and kills the process if it's still running.
bool AIChatRunCapture(Str cmdLine, int timeoutMs, str::Builder& out) {
    AIChatProcessLaunchResult launch;
    if (!AIChatLaunchProcessWithStdoutPipe(cmdLine, {}, &launch)) {
        return false;
    }

    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    bool exited = false;
    while (GetTickCount64() < deadline && out.len < kAIChatMaxCaptureBytes) {
        DWORD available = 0;
        if (!PeekNamedPipe(launch.hReadPipe, nullptr, 0, nullptr, &available, nullptr)) {
            break;
        }
        if (available > 0) {
            char buf[4096];
            DWORD nRead = 0;
            DWORD toRead = std::min<DWORD>(available, dimof(buf));
            if (!ReadFile(launch.hReadPipe, buf, toRead, &nRead, nullptr) || nRead == 0) {
                break;
            }
            out.Append(Str(buf, (int)nRead));
            continue;
        }
        if (exited) {
            break;
        }
        // drain what it wrote before exiting
        if (WaitForSingleObject(launch.hProcess, 10) != WAIT_TIMEOUT) {
            exited = true;
            continue;
        }
        Sleep(10);
    }
    CloseHandle(launch.hReadPipe);
    AIChatCloseProcess(&launch.hProcess, true);
    return true;
}

constexpr int kAIChatLabelCloseBtnDx = 16;
constexpr int kAIChatLabelCloseBtnSpaceDx = 8;
constexpr int kAIChatLabelPadX = 2;

int AIChatLabelMaxTextDx(int labelDx) {
    int padX = DpiScale(kAIChatLabelPadX);
    int btnDx = DpiScale(kAIChatLabelCloseBtnDx);
    int spaceDx = DpiScale(kAIChatLabelCloseBtnSpaceDx);
    int maxDx = labelDx - btnDx - spaceDx - (2 * padX);
    return maxDx > 0 ? maxDx : 0;
}

TempStr AIChatFitPanelTitleTemp(PlatformFont* font, Str title, Str docName, int maxDx) {
    TempStr full = AIChatPanelTitleTemp(title, docName);
    if (maxDx <= 0) {
        return full;
    }
    Size sz = PlatformFontMeasureText(font, full);
    if (sz.dx <= maxDx) {
        return full;
    }

    int nRunes = utf8StrLen((u8*)docName.s);
    if (nRunes < 0) {
        return full;
    }

    TempStr best = AIChatPanelTitleTemp(title, ShortenStringUtf8Temp(docName, 1));
    int lo = 1;
    int hi = nRunes;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        TempStr trial = AIChatPanelTitleTemp(title, ShortenStringUtf8Temp(docName, mid));
        sz = PlatformFontMeasureText(font, trial);
        if (sz.dx <= maxDx) {
            best = trial;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return best;
}

#endif

TempStr AIChatGenerateSessionIdTemp() {
#if defined(SUMATRA_NG)
    u8 b[16];
    if (!gpui::shell::SecureRandom(b, sizeof(b))) {
        return {};
    }
    return AIChatFormatSessionIdTemp(b);
#else
    GUID guid;
    if (FAILED(CoCreateGuid(&guid))) {
        return {};
    }
    return fmt("%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", guid.Data1, guid.Data2, guid.Data3, guid.Data4[0],
               guid.Data4[1], guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
#endif
}

static AIChatBackend BackendFromTabStorage(int v) {
    if (v < 0 || v >= kAIChatProviderCount) {
        return AIChatBackend::None;
    }
    return (AIChatBackend)v;
}

static int BackendToTabStorage(AIChatBackend backend) {
    if (backend == AIChatBackend::None) {
        return -1;
    }
    return (int)backend;
}

AIChatBackend AIChatGetTabPanelOpen(WindowTab* tab) {
    if (!tab || tab->IsAboutTab()) {
        return AIChatBackend::None;
    }
    return BackendFromTabStorage(tab->aiChatPanelOpen);
}

void AIChatSetTabPanelOpen(WindowTab* tab, AIChatBackend backend) {
    if (!tab || tab->IsAboutTab()) {
        return;
    }
    tab->aiChatPanelOpen = BackendToTabStorage(backend);
}

// records the desired panel visibility; the shell's frame shows / hides the
// panel from it on the next paint
void AIChatSyncPanelsToCurrentTab(MainWindow* win) {
    if (!win) {
        return;
    }
    AIChatBackend open = AIChatGetTabPanelOpen(win->CurrentTab());
    win->uiState.aiChatVisible = open != AIChatBackend::None;
}

void AIChatApplySavedSidebarDx(MainWindow* win) {
    if (!win) {
        return;
    }
    if (gSettings->aiChatSidebarDx > 0) {
        win->aiChatDx = gSettings->aiChatSidebarDx;
    }
}

void AIChatUpdateSidebarDx(MainWindow* win, int dx, bool persist) {
    if (!win) {
        return;
    }
    win->aiChatDx = dx;
    if (dx > 0) {
        gSettings->aiChatSidebarDx = dx;
    }
    if (persist) {
        ScheduleSaveSettings();
    }
}

void AIChatWaitForTabProcessesToFinish(MainWindow* win, bool (*tabHasRunningProcess)(WindowTab*)) {
    if (!win || !tabHasRunningProcess) {
        return;
    }
    for (int i = 0; i < 20; i++) {
        uitask::DrainQueue();
        bool anyRunning = false;
        for (WindowTab* tab : win->Tabs()) {
            if (tab && tabHasRunningProcess(tab)) {
                anyRunning = true;
            }
        }
        if (!anyRunning) {
            break;
        }
        SleepInMs(10);
    }
    uitask::DrainQueue();
}

#if OS_WIN
// Collects the process's output until it exits and the pipe is drained. A
// child (or a grandchild) can keep the pipe open, so a plain read to the end
// could block forever. false if it's still running after timeoutMs. Closes the pipe.
bool AIChatReadUntilExit(void* hReadPipe, void* hProcess, int timeoutMs, str::Builder& out) {
    HANDLE pipe = (HANDLE)hReadPipe;
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeoutMs;
    bool exited = false;
    bool ok = true;
    for (;;) {
        DWORD available = 0;
        if (pipe && !PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
            // every writer closed its end
            CloseHandle(pipe);
            pipe = nullptr;
        }
        if (available > 0) {
            char buf[4096];
            DWORD nRead = 0;
            DWORD toRead = available < sizeof(buf) ? available : (DWORD)sizeof(buf);
            if (ReadFile(pipe, buf, toRead, &nRead, nullptr) && nRead > 0) {
                out.Append(Str(buf, (int)nRead));
                continue;
            }
        }
        // one more pass after the exit drains what it wrote before exiting
        if (exited) {
            break;
        }
        if (GetTickCount64() >= deadline) {
            ok = false;
            break;
        }
        exited = WaitForSingleObject((HANDLE)hProcess, 10) == WAIT_OBJECT_0;
    }
    if (pipe) {
        CloseHandle(pipe);
    }
    return ok;
}
#endif
