/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#if defined(SUMATRA_NG)
#include "gui/GpuiBridge.h"
#else
#include "base/Base.h"
#endif

#include "base/CrashHandler.h"
#include "base/File.h"
#include "base/Http.h"
#include "base/SettingsUtil.h"
#include "base/UITask.h"
#include "base/WinDynCalls.h"

#include "gui/UIModels.h"
#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "AppSettings.h"
#include "HomePageCommon.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "IssueReport.h"
#include "SumatraLog.h"

#if OS_LINUX
#include <sys/utsname.h>
#endif

IssueReportForm::~IssueReportForm() {
    str::Free(info);
}

Str IssueReportForm::Title() const {
    return kind == IssueReportKind::Bug ? Tr("Report Bug") : Tr("Request Feature");
}

Str IssueReportForm::Prompt() const {
    return kind == IssueReportKind::Bug ? Tr("Describe bug:") : Tr("Describe feature:");
}

Str IssueReportForm::EmailPrompt() {
    return Tr("Email (optional, if you want a response):");
}

#if OS_WIN
static BOOL CALLBACK AppendDisplayInfo(HMONITOR hmon, HDC, LPRECT, LPARAM data) {
    TempStr* out = (TempStr*)data;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, &mi)) {
        return TRUE;
    }
    int dx = mi.rcMonitor.right - mi.rcMonitor.left;
    int dy = mi.rcMonitor.bottom - mi.rcMonitor.top;
    TempStr scale = StrL("");
    UINT dpiX = 0, dpiY = 0;
    // 0 is MDT_EFFECTIVE_DPI: the scale set in Display settings
    if (DynGetDpiForMonitor && SUCCEEDED(DynGetDpiForMonitor(hmon, 0, &dpiX, &dpiY)) && dpiX > 0) {
        scale = fmt(", %d%%", (int)(dpiX * 100 / 96));
    }
    Str primary = (mi.dwFlags & MONITORINFOF_PRIMARY) ? StrL(" (primary)") : StrL("");
    *out = str::JoinTemp(*out, fmt("  %d x %d%s%s\n", dx, dy, scale, primary));
    return TRUE;
}

// one line per monitor: its resolution in pixels and its scale
static TempStr DisplaysInfoTemp() {
    TempStr lines = StrL("");
    EnumDisplayMonitors(nullptr, nullptr, AppendDisplayInfo, (LPARAM)&lines);
    if (len(lines) == 0) {
        return lines;
    }
    return str::JoinTemp(StrL("Displays:\n"), lines);
}
#else
static TempStr DisplaysInfoTemp() {
    return StrL("");
}
#endif

static TempStr ProgramInfoTemp() {
#if defined(SUMATRA_NG)
    Str app = StrL("SumatraPDF ng");
#else
    Str app = StrL("SumatraPDF");
#endif
    Str os = CrashHandlerSystemInfo();
#if OS_LINUX
    utsname machine{};
    if (uname(&machine) == 0) {
        os = fmt("OS: %s %s\nArchitecture: %s\n", Str(machine.sysname), Str(machine.release), Str(machine.machine));
    }
#endif
    return fmt("%s %s\nBuild date: %s\nCommit: %s\n%s%s", app, GetAppVersionTemp(), BuiltOnDate(),
               gitCommitId ? gitCommitId : StrL("unknown"), os, DisplaysInfoTemp());
}

void IssueReportForm::Init(MainWindow* win, IssueReportKind reportKind) {
    kind = reportKind;
    info = str::Dup(ProgramInfoTemp());
    auto addTab = [&](WindowTab* tab) {
        if (len(docs) >= kIssueReportDocLimit || !tab || tab->IsAboutTab() || len(tab->filePath) == 0 ||
            docs.FindI(tab->filePath) >= 0) {
            return;
        }
        docs.Append(tab->filePath);
    };
    addTab(win->currentTabTemp);
    for (WindowTab* tab : win->Tabs()) {
        addTab(tab);
    }
    for (MainWindow* other : gWindows) {
        if (other != win && len(docs) < kIssueReportDocLimit) {
            for (WindowTab* tab : other->Tabs()) {
                addTab(tab);
            }
        }
    }
}

bool CanReportIssue() {
    return !OS_WASM && !gPluginMode && HasPermission(Perm::InternetAccess | Perm::DiskAccess | Perm::CrashReports);
}

struct IssueAttachment {
    Str name;
    Str data;
    Str path;
    int slot = -1;
};

struct IssueReportJob {
    Arena* arena = ArenaNew();
    Str subject;
    Str body;
    Str info;
    Str server;
    Str key;
    // Shown by the upload server for the whole group of files.
    Str groupNote;
    // Optional, for responding to the report.
    Str email;
    Vec<IssueAttachment> files;
    IssueReportResult result;
    Func1<const IssueReportResult*> done;
    bool crashFiles = false;
    u8 seed[16]{};

    ~IssueReportJob() { ArenaDelete(arena); }
};

static TempStr IssueUrlTemp(Str subject, Str body, Str info, Str attachments) {
    constexpr Str base = StrL("https://github.com/sumatrapdfreader/sumatrapdf/issues/new?title=");
    constexpr Str bodyParam = StrL("&body=");
    TempStr issue =
        fmt("<details>\n<summary>Program and machine information</summary>\n\n"
            "```text\n%s\n```\n\n</details>\n\n%s",
            info, body);
    if (attachments) {
        issue = str::JoinTemp(issue, fmt("\n\n[Private attachments](%s)\n", attachments));
    }
    bool truncated = false;
    int budget = kMaxUrlEncodedLen - len(base) - len(bodyParam);
    TempStr titleEncoded = URLEncodeMayTruncateTemp(subject, budget, &truncated);
    budget -= len(titleEncoded);
    if (truncated || budget <= 0) {
        return {};
    }
    TempStr bodyEncoded = URLEncodeMayTruncateTemp(issue, budget, &truncated);
    if (truncated) {
        return {};
    }
    return str::JoinTemp(base, titleEncoded, bodyParam, bodyEncoded);
}

static TempStr ReportServerTemp() {
    Str url = SendMeAFileUrl();
    while (str::EndsWith(url, StrL("/"))) {
        url.len--;
    }
    bool https = str::StartsWithI(url, StrL("https://"));
    int prefix = https ? LenL("https://") : LenL("http://");
    if (len(url) <= prefix || (!https && !str::StartsWithI(url, StrL("http://")))) {
        return {};
    }
    Str authority(url.s + prefix, len(url) - prefix);
    int port = -1;
    Str host = authority;
    if (str::StartsWithI(authority, StrL("[::1]"))) {
        host.len = LenL("[::1]");
    } else {
        int colon = str::IndexOfChar(authority, ':');
        if (colon >= 0) {
            host.len = colon;
        }
        if (len(host) == 0) {
            return {};
        }
        for (int i = 0; i < len(host); i++) {
            char c = host.s[i];
            if (!str::IsAlNum(c) && c != '.' && c != '-') {
                return {};
            }
        }
    }
    if (len(authority) > len(host) &&
        str::IsNull(str::Parse(Str(authority.s + len(host), len(authority) - len(host)), ":%d%$", &port))) {
        return {};
    }
    if (port != -1 && (port < 1 || port > 65535)) {
        return {};
    }
    bool loopback =
        str::EqI(host, StrL("localhost")) || str::Eq(host, StrL("127.0.0.1")) || str::Eq(host, StrL("[::1]"));
    return (https || loopback) && (!gForTesting || loopback) ? str::DupTemp(url) : Str{};
}

static bool SafeToken(Str token) {
    if (len(token) == 0 || len(token) > 160) {
        return false;
    }
    for (int i = 0; i < len(token); i++) {
        char c = token.s[i];
        if (!str::IsAlNum(c) && c != '.' && c != '-' && c != '_') {
            return false;
        }
    }
    return true;
}

static Str ResultField(Str data, Str prefix) {
    Str line;
    while (str::NextLine(data, line, data)) {
        if (str::StartsWith(line, prefix)) {
            return Str(line.s + len(prefix), len(line) - len(prefix));
        }
    }
    return {};
}

static TempStr UnescapeResultTemp(Str value) {
    str::Builder result(GetTempArena());
    for (int i = 0; i < len(value); i++) {
        char c = value.s[i];
        if (c == '\\' && i + 1 < len(value)) {
            char next = value.s[i + 1];
            if (next == 'n' || next == 'r' || next == 't' || next == '\\') {
                i++;
                c = next == 'n' ? '\n' : next == 'r' ? '\r' : next == 't' ? '\t' : '\\';
            }
        }
        result.AppendChar(c);
    }
    return ToStr(result);
}

// The server keeps 512 bytes of a group note; encoded, a byte takes up to 3 characters.
constexpr int kMaxGroupNoteEncodedLen = 3 * 512;
// It keeps 254 bytes of an email.
constexpr int kMaxEmailEncodedLen = 3 * 254;

static Str IssueGroupNote(Arena* arena, IssueReportKind kind, Str description) {
    Str label = kind == IssueReportKind::Bug ? StrL("Bug report") : StrL("Feature request");
    str::TrimWsBoth(description);
    if (len(description) == 0) {
        return label;
    }
    return str::Format(arena, "%s: %s", label, description);
}

static bool NewUploadSeed(u8 (&seed)[16]) {
#if defined(SUMATRA_NG)
    return gpui::shell::SecureRandom(seed, sizeof(seed));
#else
    GUID guid;
    if (FAILED(CoCreateGuid(&guid))) {
        return false;
    }
    memcpy(seed, &guid, sizeof(seed));
    return true;
#endif
}

static TempStr UploadIssueFilesTemp(IssueReportJob* job, Str& link) {
    if (len(job->files) == 0) {
        return {};
    }
    if (!job->crashFiles && !NewUploadSeed(job->seed)) {
        return Tr("Could not start the upload.");
    }
    u32 seed;
    memcpy(&seed, job->seed, sizeof(seed));
    constexpr u32 firstGroup = 10000000;
    constexpr u32 groupCount = 90000000;
    u32 group = firstGroup + seed % groupCount;
    TempStr operation = str::MemToHexTemp(Str((char*)job->seed, sizeofi(job->seed)));
    Str receipt;
    for (int i = 0; i < len(job->files); i++) {
        AutoArenaSavepoint scratch;
        const IssueAttachment& f = job->files[i];
        file::Mapping mapped;
        defer {
            file::MemoryUnmap(&mapped);
        };
        Str data = f.data;
        if (f.path) {
            if (!file::MemoryMap(f.path, &mapped) || mapped.size > INT_MAX) {
                return str::Dup(job->arena, fmt(Tr("Could not read attachment: %s").s, f.name));
            }
            data = Str((char*)mapped.data, (int)mapped.size);
        }
        int slot = f.slot >= 0 ? f.slot : i;
        TempStr headers = fmt("Authorization: Bearer %s\r\nX-Group-Id: %u\r\nIdempotency-Key: %s-%d", job->key, group,
                              operation, slot);
        TempStr url = fmt("%s/api/upload?name=%s&groupNote=%s", job->server, URLEncodeMayTruncateTemp(f.name),
                          URLEncodeMayTruncateTemp(job->groupNote, kMaxGroupNoteEncodedLen));
        if (job->email) {
            url = str::JoinTemp(url, StrL("&email="), URLEncodeMayTruncateTemp(job->email, kMaxEmailEncodedLen));
        }
        HttpRsp* response = HttpPostUrlNoRedirect(url, StrL("application/octet-stream"), headers, data,
                                                  HttpPostTarget::ConfiguredServer);
        defer {
            delete response;
        };
        if (!response->ok) {
            Str error = ResultField(ToStr(response->data), StrL("error: "));
            if (error) {
                return str::Dup(job->arena, fmt(Tr("Could not upload %s: %s").s, f.name, UnescapeResultTemp(error)));
            }
            return str::Dup(job->arena, fmt(Tr("Could not upload %s. Check your connection and try again.").s, f.name));
        }
        Str id = ResultField(ToStr(response->data), StrL("uploadId: "));
        if (!SafeToken(id) || (receipt && !str::Eq(id, receipt))) {
            return Tr("The upload server returned an invalid response.");
        }
        receipt = str::Dup(job->arena, id);
    }
    link = fmt("%s/uploads/%s", job->server, receipt);
    return {};
}

static void FinishIssueJob(IssueReportJob* job) {
    job->done.Call(&job->result);
    delete job;
}

static void RunIssueJob(IssueReportJob* job) {
    Str link;
    Str error = UploadIssueFilesTemp(job, link);
    if (error) {
        job->result.error = str::Dup(job->arena, error);
    } else if (!job->crashFiles) {
        job->result.url = str::Dup(job->arena, IssueUrlTemp(job->subject, job->body, job->info, link));
        if (len(job->result.url) == 0) {
            job->result.error = Tr("The report is too long to open in GitHub.");
        }
    }
    if (!uitask::Post(MkFunc0(FinishIssueJob, job))) {
        delete job;
    }
}

static bool LaunchIssueUpload(IssueReportJob* job) {
    ThreadHandle worker = StartThread(MkFunc0(RunIssueJob, job), StrL("IssueReport"));
    if (!worker) {
        delete job;
        return false;
    }
    SafeCloseThreadHandle(&worker);
    return true;
}

TempStr StartIssueReport(const IssueReportForm& form, Str subject, Str body, Str email,
                         const Func1<const IssueReportResult*>& done) {
    if (!CanReportIssue()) {
        return Tr("Report submission is unavailable.");
    }
    if (str::IsEmptyOrWhiteSpace(subject) || str::IsEmptyOrWhiteSpace(body)) {
        return Tr("Enter a subject and a description.");
    }
    str::TrimWsBoth(email);
    // the email is sent with an upload, so it needs one (report.txt) even with no files selected
    bool haveFiles = len(email) > 0 || form.attachLog || form.attachSettings;
    for (int i = 0; i < len(form.docs); i++) {
        haveFiles |= form.attachDoc[i];
    }
    Str server;
    Str key;
    Str linkPreview;
    if (haveFiles) {
        server = ReportServerTemp();
        key = SendMeAFileUploadKeyTemp();
        if (len(server) == 0 || !SafeToken(key)) {
            if (len(email) > 0) {
                return Tr("Uploads are unavailable. Uncheck the files and clear the email to continue.");
            }
            return Tr("Attachment uploads are unavailable. Uncheck the files to continue.");
        }
        char* token = AllocArrayTemp<char>(160);
        memset(token, 'x', 160);
        linkPreview = fmt("%s/uploads/%s", server, Str(token, 160));
    }
    if (len(IssueUrlTemp(subject, body, form.info, linkPreview)) == 0) {
        return Tr("The report is too long to open in GitHub. Shorten the subject or description.");
    }
    auto* job = new IssueReportJob();
    job->done = done;
    job->subject = str::Dup(job->arena, subject);
    job->body = str::Dup(job->arena, body);
    job->info = str::Dup(job->arena, form.info);
    job->server = str::Dup(job->arena, server);
    job->key = str::Dup(job->arena, key);
    job->groupNote = IssueGroupNote(job->arena, form.kind, body);
    job->email = str::Dup(job->arena, email);
    if (haveFiles) {
        // first, so the description arrives even if the user never posts the issue
        Str report = str::Format(job->arena, "%s\n\n%s", subject, body);
        VecAppend(job->files, IssueAttachment{StrL("report.txt"), report, {}});
    }
    if (form.attachLog) {
        VecAppend(job->files, IssueAttachment{StrL("SumatraPDF-log.txt"), CopyCurrentLog(job->arena), {}});
    }
    if (form.attachSettings) {
        Str settings = SerializeSettings(gSettings, {}, SerializeOpt::NoSecrets);
        VecAppend(job->files, IssueAttachment{StrL("SumatraPDF-settings.txt"), str::Dup(job->arena, settings), {}});
        str::Free(settings);
    }
    for (int i = 0; i < len(form.docs); i++) {
        if (!form.attachDoc[i]) {
            continue;
        }
        Str path = str::Dup(job->arena, form.docs[i]);
        VecAppend(job->files, IssueAttachment{str::Dup(job->arena, path::GetBaseNameTemp(path)), {}, path});
    }
    return LaunchIssueUpload(job) ? Str{} : Tr("Could not start the report.");
}

#if OS_WIN && !defined(SUMATRA_NG)
CrashFileUpload::~CrashFileUpload() {
    str::Free(dumpPath);
    str::Free(crashId);
}

bool CrashFileUpload::Load(Str manifest) {
    constexpr Str suffix = StrL(".attachments");
    if (!path::IsAbsolute(manifest) || !str::EndsWithI(manifest, StrL(".dmp.attachments"))) {
        log(StrL("CrashFileUpload: invalid manifest path\n"));
        return false;
    }
    Str data = file::ReadFile(manifest);
    defer {
        str::Free(data);
    };
    Str expectedDump(manifest.s, len(manifest) - len(suffix));
    Str id, dump, paths;
    if (!str::NextLine(data, id, paths) || !str::NextLine(paths, dump, paths) || !SafeToken(id) ||
        !str::EqI(dump, expectedDump)) {
        logf("CrashFileUpload: invalid manifest (%d bytes, id valid=%d, dump matches=%d)\n", len(data),
             (int)SafeToken(id), (int)str::EqI(dump, expectedDump));
        return false;
    }
    file::Delete(manifest);
    Str path;
    while (str::NextLine(paths, path, paths)) {
        if (path::IsAbsolute(path) && files.FindI(path) < 0) {
            files.Append(path);
        }
    }
    dumpPath = str::Dup(dump);
    crashId = str::Dup(id);
    return len(files) > 0 && NewUploadSeed(seed);
}

bool CanUploadCrashFiles() {
    return CanReportIssue() && len(ReportServerTemp()) > 0 && SafeToken(SendMeAFileUploadKeyTemp());
}

TempStr StartCrashFileUpload(const CrashFileUpload& request, const Vec<int>& selected,
                             const Func1<const IssueReportResult*>& done) {
    if (!CanUploadCrashFiles() || len(selected) == 0) {
        return Tr("Attachment uploads are unavailable.");
    }
    auto* job = new IssueReportJob();
    job->crashFiles = true;
    memcpy(job->seed, request.seed, sizeof(job->seed));
    job->server = str::Dup(job->arena, ReportServerTemp());
    job->key = str::Dup(job->arena, SendMeAFileUploadKeyTemp());
    job->groupNote = StrL("crash");
    job->done = done;
    // Keep a copy of the already submitted dump with the selected documents.
    // Its collector ID in the filename links the group back to the crash report.
    Str dumpName = str::Format(job->arena, "crash-%s.dmp", request.crashId);
    VecAppend(job->files, IssueAttachment{dumpName, {}, str::Dup(job->arena, request.dumpPath), 0});
    for (int i : selected) {
        Str path = str::Dup(job->arena, request.files[i]);
        Str name = str::Dup(job->arena, path::GetBaseNameTemp(path));
        VecAppend(job->files, IssueAttachment{name, {}, path, i + 1});
    }
    return LaunchIssueUpload(job) ? Str{} : Tr("Could not start the upload.");
}
#endif

static Str gLastIssueReportUrl;

bool OpenIssueReportUrl(Str url) {
    if (gForTesting) {
        str::ReplaceWithCopy(&gLastIssueReportUrl, url);
        return true;
    }
    return SumatraLaunchBrowser(url);
}

Str LastIssueReportUrlForTest() {
    return gForTesting ? gLastIssueReportUrl : Str{};
}
