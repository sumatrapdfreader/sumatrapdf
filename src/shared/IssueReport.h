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
};

struct IssueReportResult {
    Str url;
    Str error;
};

bool CanReportIssue();
TempStr StartIssueReport(const IssueReportForm&, Str subject, Str body, const Func1<const IssueReportResult*>&);
bool OpenIssueReportUrl(Str url);
Str LastIssueReportUrlForTest();

// Implemented by each app.
void ShowIssueReportDialog(MainWindow*, IssueReportKind);
TempStr IssueReportDialogTestTemp(Str action, Str arg1, Str arg2, Str arg3);
