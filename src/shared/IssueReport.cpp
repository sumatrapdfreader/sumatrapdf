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
    return fmt("%s %s\nBuild date: %s\nCommit: %s\n%s", app, GetAppVersionTemp(), BuiltOnDate(),
               gitCommitId ? gitCommitId : StrL("unknown"), os);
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
};

struct IssueReportJob {
    Arena* arena = ArenaNew();
    Str subject;
    Str body;
    Str info;
    Str server;
    Str key;
    Vec<IssueAttachment> files;
    IssueReportResult result;
    Func1<const IssueReportResult*> done;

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

static TempStr UploadIssueFilesTemp(IssueReportJob* job, Str& link) {
    if (len(job->files) == 0) {
        return {};
    }
    u8 random[16];
#if defined(SUMATRA_NG)
    if (!gpui::shell::SecureRandom(random, sizeof(random))) {
        return Tr("Could not start the upload.");
    }
#else
    GUID guid;
    if (FAILED(CoCreateGuid(&guid))) {
        return Tr("Could not start the upload.");
    }
    memcpy(random, &guid, sizeof(random));
#endif
    u32 seed;
    memcpy(&seed, random, sizeof(seed));
    constexpr u32 firstGroup = 10000000;
    constexpr u32 groupCount = 90000000;
    u32 group = firstGroup + seed % groupCount;
    TempStr operation = str::MemToHexTemp(Str((char*)random, sizeofi(random)));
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
        TempStr headers =
            fmt("Authorization: Bearer %s\r\nX-Group-Id: %u\r\nIdempotency-Key: %s-%d", job->key, group, operation, i);
        TempStr url = fmt("%s/api/upload?name=%s", job->server, URLEncodeMayTruncateTemp(f.name));
        HttpRsp response;
        if (!HttpPostUrlNoRedirect(url, StrL("application/octet-stream"), headers, data, &response,
                                   HttpPostTarget::ConfiguredServer)) {
            Str error = ResultField(ToStr(response.data), StrL("error: "));
            if (error) {
                return str::Dup(job->arena, fmt(Tr("Could not upload %s: %s").s, f.name, UnescapeResultTemp(error)));
            }
            return str::Dup(job->arena, fmt(Tr("Could not upload %s. Check your connection and try again.").s, f.name));
        }
        Str id = ResultField(ToStr(response.data), StrL("uploadId: "));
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
    } else {
        job->result.url = str::Dup(job->arena, IssueUrlTemp(job->subject, job->body, job->info, link));
        if (len(job->result.url) == 0) {
            job->result.error = Tr("The report is too long to open in GitHub.");
        }
    }
    if (!uitask::Post(MkFunc0(FinishIssueJob, job))) {
        delete job;
    }
}

TempStr StartIssueReport(const IssueReportForm& form, Str subject, Str body,
                         const Func1<const IssueReportResult*>& done) {
    if (!CanReportIssue()) {
        return Tr("Report submission is unavailable.");
    }
    if (str::IsEmptyOrWhiteSpace(subject) || str::IsEmptyOrWhiteSpace(body)) {
        return Tr("Enter a subject and a description.");
    }
    bool haveFiles = form.attachLog || form.attachSettings;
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
    ThreadHandle worker = StartThread(MkFunc0(RunIssueJob, job), StrL("IssueReport"));
    if (!worker) {
        delete job;
        return Tr("Could not start the report.");
    }
    SafeCloseThreadHandle(&worker);
    return {};
}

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
