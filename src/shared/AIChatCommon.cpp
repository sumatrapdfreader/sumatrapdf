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

static const Str kAIChatFilePrefix = StrL("The user is currently reading the file: ");
const Str kAIChatCitations = StrL(
    "When citing this document, use Markdown links like [p. 7](#page=7). "
    "Use 1-based document page numbers, not printed labels. Only cite pages you used.");

TempStr AIChatFilePromptTemp(Str filePath) {
    return fmt("%s%s\n%s", kAIChatFilePrefix, filePath, kAIChatCitations);
}

// splits our "<kAIChatFilePrefix><path>\n[<citation instructions>]\n<message>" prompt
bool AIChatSplitPrompt(Str prompt, Str* filePath, Str* message) {
    if (!str::StartsWith(prompt, kAIChatFilePrefix)) {
        return false;
    }
    Str rest = Str(prompt.s + len(kAIChatFilePrefix), len(prompt) - len(kAIChatFilePrefix));
    Str path;
    Str msg;
    if (!str::Cut(rest, StrL("\n"), &path, &msg)) {
        path = rest;
    }
    str::TrimWsBoth(path);
    str::TrimWsBoth(msg);
    if (str::TrimPrefix(msg, kAIChatCitations)) {
        str::TrimWsBoth(msg);
    }
    if (filePath) {
        *filePath = path;
    }
    if (message) {
        *message = msg;
    }
    return len(path) > 0;
}

// Markdown links from an agent are untrusted. Decode once, before checking
// the scheme, path and extension. Don't probe the file system while rendering.
TempStr AIChatLocalPathTemp(Str href) {
    int pos = str::IndexOfChar(href, '#');
    if (pos >= 0) {
        href = Str(href.s, pos);
    }
    TempStr path = url::DecodeTemp(href);
    if (!len(path)) {
        return {};
    }
    for (int i = 0; i < len(path); i++) {
        char c = path.s[i];
        if ((u8)c < 32 || c == '?' || c == '*' || c == '"') {
            return {};
        }
        if (c == '\\') {
            path.s[i] = '/';
        }
    }
    Str name = path;
    if (str::TrimPrefixI(name, StrL("file:"))) {
        if (str::StartsWith(name, StrL("///"))) {
            str::TrimPrefix(name, StrL("//"));
        } else {
            str::TrimPrefixI(name, StrL("//localhost"));
        }
        if (!str::StartsWith(name, StrL("/"))) {
            return {};
        }
    }
    if (str::StartsWith(name, StrL("//"))) {
        return {}; // UNC, device paths and protocol-relative URLs
    }
#if OS_WIN
    // Codex emits both C:/dir/file and /C:/dir/file.
    bool rooted = str::TrimPrefix(name, StrL("/")) != 0;
    bool drive =
        len(name) >= 3 && (name.s[0] | 32) >= 'a' && (name.s[0] | 32) <= 'z' && name.s[1] == ':' && name.s[2] == '/';
    if (rooted && !drive) {
        return {};
    }
    Str rest = drive ? Str(name.s + 2, len(name) - 2) : name;
#else
    Str rest = name;
#endif
    // Reject other URI schemes and NTFS alternate data streams.
    if (str::IndexOfChar(rest, ':') >= 0) {
        return {};
    }
    static SeqStrings documents =
        ".pdf\0.xps\0.epub\0.txt\0.md\0.rtf\0.csv\0.tsv\0.json\0.html\0.htm\0"
        ".docx\0.xlsx\0.pptx\0.odt\0.ods\0.odp\0.png\0.jpg\0.jpeg\0.gif\0"
        ".webp\0.bmp\0.tif\0.tiff\0";
    if (SeqStrIndexI(documents, path::GetExtTemp(name)) < 0) {
        return {};
    }
    return path::ToOSTemp(name);
}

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
<link rel='stylesheet' href='temml.css'>
<script src='temml.min.js'></script>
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
.math-inline, .math-display { direction: ltr; unicode-bidi: isolate; }
.math-display { display: block; overflow-x: auto; padding: 0.3em 0; margin: 0.4em 0; }
.math-display math { margin-inline: auto; }
table { border-collapse: collapse; margin: 0 0 0.6em 0; }
th, td { border: 1px solid var(--border); padding: 3px 6px; text-align: start; vertical-align: top; }
th { background: var(--code-bg); }
</style></head><body class='%s'><div id='chat'></div>
<script>
var chatDiv = document.getElementById('chat');
var plain = document.body.classList.contains('plain');
var currentBlock = null;
var currentRaw = '';
// raw HTML stays text; bare URLs become links, like GitHub
var md = typeof markdownit === 'function' ? markdownit({ linkify: true }) : null;
// Let markdown-it parse file: links. Only a user click is handed to
// the app, which checks the local path and file type before opening it.
if (md) {
  var validateLink = md.validateLink;
  md.validateLink = function(url) { return /^file:/i.test(url) || validateLink(url); };
}
chatDiv.addEventListener('click', function(e) {
  var a = e.target.closest('a[href]');
  if (!a) return;
  e.preventDefault();
  if (e.isTrusted) window.chrome.webview.postMessage('chatLink:' + a.getAttribute('href'));
});
// Tokenize before markdown-it consumes \( and \[ as punctuation escapes.
// The Markdown parser handles code spans, fences and link destinations itself.
function inlineMath(state, silent) {
  var s = state.src, start = state.pos, end = state.posMax;
  var opener = s.slice(start, start + 2);
  var close = opener === '\\(' ? '\\)' : opener === '\\[' ? '\\]' : opener === '$$' ? '$$' : '';
  if (!close) {
    if (s[start] !== '$' || start + 1 >= end || /\s/.test(s[start + 1]) ||
        (start && /[\w$]/.test(s[start - 1]))) return false;
    close = '$';
  }
  var from = start + close.length;
  for (var i = from; i < end; i++) {
    if (s[i] === '`' || (s[i] === '\n' && close === '$')) break;
    if (s[i] === '\\' && s.startsWith(opener, i)) break;
    if (s.startsWith(close, i) && i + close.length <= end) {
      // Do not pair prices ($5-$10) or shell variables ($HOME/$USER).
      if (close === '$' && (/\s/.test(s[i - 1]) || /[\w$]/.test(s[i + 1] || ''))) break;
      if (i === from || !s.slice(from, i).trim()) break;
      if (!silent) {
        var token = state.push('tex', '', 0);
        token.content = s.slice(start, i + close.length);
        token.block = close === '$$' || close === '\\]';
      }
      state.pos = i + close.length;
      return true;
    }
    if (s[i] === '\\') i++;
  }
  // Keep the opening backslash visible while a reply is still arriving.
  if (s[start] !== '\\') return false;
  if (!silent) state.pending += opener;
  state.pos += 2;
  return true;
}
// A display equation can have blank lines or lines starting with Markdown
// list markers. Consume it as a block only when both delimiters stand alone.
function blockMath(state, start, end, silent) {
  if (state.sCount[start] - state.blkIndent >= 4) return false;
  function line(n) { return state.src.slice(state.bMarks[n] + state.tShift[n], state.eMarks[n]).trimEnd(); }
  var open = line(start);
  if (open !== '$$' && open !== '\\[') return false;
  var close = open === '$$' ? '$$' : '\\]';
  var next = start + 1;
  while (next < end && line(next) !== close) {
    if (line(next) === open) return false;
    next++;
  }
  if (next >= end || next === start + 1) return false;
  if (silent) return true;
  var token = state.push('tex', '', 0);
  token.content = open + '\n' + state.getLines(start + 1, next, state.blkIndent, true) + close;
  token.block = true;
  token.map = [start, next + 1];
  state.line = next + 1;
  return true;
}
if (md && typeof temml !== 'undefined') {
  md.inline.ruler.before('escape', 'tex', inlineMath);
  md.block.ruler.before('paragraph', 'tex', blockMath, { alt: ['paragraph'] });
  md.renderer.rules.tex = function(tokens, idx) {
    var token = tokens[idx];
    var cls = token.block ? 'math-display' : 'math-inline';
    return '<span class="' + cls + '">' + md.utils.escapeHtml(token.content) + '</span>';
  };
}
// Reuse completed equations while the surrounding Markdown is streaming.
var mathCache = new Map();
function renderMath(el) {
  var raw = el.textContent;
  var cached = mathCache.get(raw);
  if (cached) {
    el.replaceWith(cached.cloneNode(true));
    return;
  }
  var width = raw.startsWith('$$') || raw.startsWith('\\') ? 2 : 1;
  try {
    temml.render(raw.slice(width, -width), el, {
      displayMode: el.className === 'math-display', trust: false, throwOnError: true
    });
    mathCache.set(raw, el.cloneNode(true));
  } catch (_) {
    el.textContent = raw;
  }
}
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
function sanitizedMarkdown(markdown) {
  var t = document.createElement('template');
  t.innerHTML = md.render(markdown);
  var allowed = new Set(['A', 'BLOCKQUOTE', 'BR', 'CODE', 'DEL', 'S', 'EM', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6',
                         'HR', 'LI', 'OL', 'P', 'PRE', 'STRONG', 'TABLE', 'TBODY', 'TD', 'TH', 'THEAD', 'TR', 'UL']);
  var nodes = Array.from(t.content.querySelectorAll('*'));
  var equations = [];
  for (var el of nodes) {
    // Raw HTML is disabled. Only our renderer emits these spans. Hand
    // their text to Temml after sanitizing, without allowing raw MathML.
    if (el.tagName === 'SPAN' && (el.className === 'math-inline' || el.className === 'math-display')) {
      equations.push(el);
      continue;
    }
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
        var href = el.getAttribute('href');
        var u = new URL(href, location.href);
        if (!['http:', 'https:', 'mailto:', 'file:'].includes(u.protocol) && !/^[a-z]:/i.test(href)) {
          el.removeAttribute('href');
        }
      } catch (_) {
        el.removeAttribute('href');
      }
    }
  }
  equations.forEach(renderMath);
  return t.content;
}
var renderTimer = null;
function appendText(text) {
  if (!currentBlock) {
    currentBlock = document.createElement('div');
    currentBlock.className = 'assistant';
    chatDiv.appendChild(currentBlock);
    currentRaw = '';
  }
  currentRaw += text;
  if (renderTimer === null) renderTimer = setTimeout(renderReply, 50);
}
function renderReply() {
  renderTimer = null;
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
  if (renderTimer !== null) {
    clearTimeout(renderTimer);
    renderReply();
  }
  mathCache.clear();
  currentBlock = null; currentRaw = '';
}
function clearChat() {
  clearTimeout(renderTimer);
  renderTimer = null;
  flushBlock();
  chatDiv.replaceChildren();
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
    TempStr cssVars = fmt("%s %s", colorVars, textVars);
    return fmt(kAIChatHtmlFmt, host, cssVars, l.bubbles ? StrL("bubbles") : StrL("plain"));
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

void AIChatTabState::CloseProcess(bool terminate) {
#if OS_WIN
    if (processJob) {
        if (terminate) {
            TerminateJobObject(processJob, 0);
        }
        CloseHandle(processJob);
        processJob = nullptr;
    }
#endif
    AIChatCloseProcess(&process, terminate);
}

#if OS_WIN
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

bool AIChatLaunchProcessWithStdoutPipe(Str cmdLine, Str cwd, AIChatProcessLaunchResult* out, AIChatTabState* turn) {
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
    if (turn) {
        flags |= CREATE_SUSPENDED;
    }
    BOOL ok = CreateProcessW(nullptr, cmdLineW, nullptr, nullptr, TRUE, flags, AIChatChildEnvBlockTemp(),
                             cwd ? dirW : nullptr, &si, &pi);
    CloseHandle(hWritePipe);

    if (!ok) {
        CloseHandle(hReadPipe);
        return false;
    }

    // A tool spawned by the CLI can keep running and hold the pipe open
    // after Stop. Put each interactive turn in its own job before it runs.
    if (turn) {
        HANDLE job = CreateJobObjectW(nullptr, nullptr);
        if (job && !AssignProcessToJobObject(job, pi.hProcess)) {
            CloseHandle(job);
            job = nullptr; // enclosing job disallows nesting; still stop the CLI
        }
        if (ResumeThread(pi.hThread) == (DWORD)-1) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            CloseHandle(hReadPipe);
            if (job) {
                CloseHandle(job);
            }
            return false;
        }
        turn->processJob = job;
    }
    CloseHandle(pi.hThread);
    out->ok = true;
    out->hProcess = pi.hProcess;
    out->hReadPipe = hReadPipe;
    out->processId = pi.dwProcessId;
    return true;
}

#endif

#if !defined(SUMATRA_NG)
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
