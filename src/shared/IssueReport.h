/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;

enum class IssueReportKind {
    Bug,
    Feature
};
constexpr int kIssueReportDocLimit = 5;

struct IssueReportForm {
    IssueReportKind kind = IssueReportKind::Bug;
    Str info;
    StrVec docs;
    bool attachLog = true;
    bool attachSettings = true;
    bool attachDoc[kIssueReportDocLimit]{};

    ~IssueReportForm();
    void Init(MainWindow*, IssueReportKind);
    Str Title() const;
    Str Prompt() const;
    static Str EmailPrompt();
};

struct IssueReportResult {
    Str url;
    Str error;
};

bool CanReportIssue();
// email is optional: where to send a response. It goes only to the upload server, never to the public issue.
TempStr StartIssueReport(const IssueReportForm&, Str subject, Str body, Str email,
                         const Func1<const IssueReportResult*>&);
bool OpenIssueReportUrl(Str url);
Str LastIssueReportUrlForTest();

#if OS_WIN && !defined(SUMATRA_NG)
struct CrashFileUpload {
    Str dumpPath;
    Str crashId;
    StrVec files;
    u8 seed[16]{};

    ~CrashFileUpload();
    bool Load(Str manifest);
};

bool CanUploadCrashFiles();
TempStr StartCrashFileUpload(const CrashFileUpload&, const Vec<int>& selected,
                             const Func1<const IssueReportResult*>& done);
int RunCrashFileDialog(Str manifest);
#endif

// Implemented by each app.
void ShowIssueReportDialog(MainWindow*, IssueReportKind);
TempStr IssueReportDialogTestTemp(Str action, Str arg1, Str arg2, Str arg3);
