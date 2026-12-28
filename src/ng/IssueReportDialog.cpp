/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"
#include "base/File.h"
#include "gui/UIModels.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "Theme.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"
#include "IssueReport.h"

constexpr float kIssueDialogWidth = 540;
constexpr float kIssueLineHeight = 18;

struct IssueReportDialog {
    MainWindow* win = nullptr;
    ToolWindow* tool = nullptr;
    IssueReportForm form;
    gp::InputState info;
    gp::InputState subject;
    gp::InputState body;
    gp::InputState email;
    Str status;
    u64 session = 0;
    bool uploading = false;
    bool wantFocus = true;

    ~IssueReportDialog() { str::Free(status); }

    void Refresh() {
        if (tool) {
            ToolWindowInvalidate(tool);
        }
        AppShellInvalidate(win);
    }
};

static IssueReportDialog* gIssueDialog;
static u64 gIssueSession;

static Str IssueDialogTitle() {
    return gIssueDialog ? gIssueDialog->form.Title() : Str{};
}

static bool IssueDialogInFrame() {
    return gIssueDialog && !gIssueDialog->tool;
}

static void CloseIssueDialog() {
    auto* dlg = gIssueDialog;
    if (!dlg) {
        return;
    }
    gIssueDialog = nullptr;
    gp::Window* host = dlg->tool ? ToolWindowGpui(dlg->tool) : dlg->win->gpuiWin;
    if (host && (host->input == &dlg->subject || host->input == &dlg->body || host->input == &dlg->email ||
                 host->input == &dlg->info)) {
        gp::InputBlur(host->input, host->app, host);
    }
    DlgWindowClose(&dlg->tool);
    if (IsMainWindowValid(dlg->win)) {
        AppShellInvalidate(dlg->win);
    }
    delete dlg;
}

static void IssueSubmitDone(u64* serial, const IssueReportResult* result) {
    u64 expected = *serial;
    delete serial;
    auto* dlg = gIssueDialog;
    if (!dlg || dlg->session != expected) {
        return;
    }
    dlg->uploading = false;
    if (result->error) {
        str::ReplaceWithCopy(&dlg->status, result->error);
    } else if (OpenIssueReportUrl(result->url)) {
        CloseIssueDialog();
        return;
    } else {
        str::ReplaceWithCopy(&dlg->status, Tr("Could not open GitHub in your browser."));
    }
    dlg->Refresh();
}

static void SubmitIssueDialog() {
    auto* dlg = gIssueDialog;
    if (!dlg || dlg->uploading) {
        return;
    }
    auto* serial = new u64(dlg->session);
    TempStr error =
        StartIssueReport(dlg->form, FromGpui(gp::InputValue(&dlg->subject)), FromGpui(gp::InputValue(&dlg->body)),
                         FromGpui(gp::InputValue(&dlg->email)), MkFunc1(IssueSubmitDone, serial));
    if (error) {
        delete serial;
        str::ReplaceWithCopy(&dlg->status, error);
    } else {
        dlg->uploading = true;
        str::ReplaceWithCopy(&dlg->status, Tr("Preparing issue…"));
    }
    dlg->Refresh();
}

struct IssueReportView {
    static void Submit(IssueReportView*, gp::Ctx*, const gp::ClickEvent*) { SubmitIssueDialog(); }
    static void Close(IssueReportView*, gp::Ctx*, const gp::ClickEvent*) { CloseIssueDialog(); }
    static void Toggle(IssueReportView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t index) {
        auto& form = gIssueDialog->form;
        bool& value = index == -2 ? form.attachLog : index == -1 ? form.attachSettings : form.attachDoc[index];
        value = !value;
        gp::Notify(cx);
    }
};

static gp::Entity<IssueReportView> gIssueView;

gp::El* IssueReportDialogBuild(MainWindow* win, gp::Ctx* cx) {
    auto* dlg = gIssueDialog;
    if (!dlg || dlg->win != win || (dlg->tool && !DlgWindowIsHost(cx))) {
        return nullptr;
    }
    if (!gIssueView.IsValid()) {
        gIssueView = gp::EntityNewState<IssueReportView>(cx->app);
    }
    auto onClose = gp::ListenTo(gIssueView, &IssueReportView::Close);
    auto onSubmit = gp::ListenTo(gIssueView, &IssueReportView::Submit);
    auto* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    auto field = [&](gp::El* el) {
        col->Child(gp::Div(cx->a)->W(gp::kFill)->Shrink0()->PadX(kToolDlgPadDx)->PadY(4)->Child(el));
    };
    field(gpc::Textarea::New(cx, GStrL("issue-info"), &dlg->info)
              ->Readonly()
              ->SoftWrap(false)
              ->H(4 * kIssueLineHeight + 8)
              ->IntoEl());
    col->Child(DlgCaption(cx, dlg->form.Prompt()));
    field(DlgUnderlineInput(cx, GStrL("issue-subject"), &dlg->subject, kToolDlgTextFontPx, ThemeEdgeColor(), false,
                            dlg->uploading));
    field(gpc::Textarea::New(cx, GStrL("issue-description"), &dlg->body)->H(7 * kIssueLineHeight + 8)->IntoEl());
    col->Child(DlgCaption(cx, dlg->form.EmailPrompt()));
    field(DlgUnderlineInput(cx, GStrL("issue-email"), &dlg->email, kToolDlgTextFontPx, ThemeEdgeColor(), false,
                            dlg->uploading));

    auto check = [&](Str id, Str text, bool checked, int64_t index) {
        return DlgCheck(cx, id, text, checked, gp::ListenTo(gIssueView, &IssueReportView::Toggle, index),
                        DlgCheckKind::Checkbox, dlg->uploading);
    };
    field(gp::Div(cx->a)
              ->FlexRow()
              ->Gap(kToolDlgGapDx)
              ->Child(check(StrL("issue-log"), Tr("Log file"), dlg->form.attachLog, -2))
              ->Child(check(StrL("issue-settings"), Tr("Settings"), dlg->form.attachSettings, -1)));
    for (int i = 0; i < len(dlg->form.docs); i++) {
        Str label = str::ReplaceTemp(path::GetBaseNameTemp(dlg->form.docs[i]), StrL("&"), StrL("&&"));
        field(check(fmt("issue-file-%d", i), label, dlg->form.attachDoc[i], i));
    }
    col->Child(DlgCaption(cx, Tr("The files are not public, only visible by SumatraPDF developer")));
    col->Child(DlgCaption(cx, dlg->status ? dlg->status : StrL(" ")));
    col->Child(DlgFooter(cx, Tr("Create issue on GitHub"), onSubmit, onClose, nullptr, dlg->uploading));
    if (dlg->wantFocus) {
        gp::InputFocus(&dlg->subject, cx->app, cx->win);
        dlg->wantFocus = cx->win->input != &dlg->subject;
    }
    return DlgToolContent(cx, col, dlg->form.Title(), kIssueDialogWidth, onClose);
}

void ShowIssueReportDialog(MainWindow* win, IssueReportKind kind) {
    if (!CanReportIssue() || !IsMainWindowValidAndNotClosing(win) || !win->gpuiWin || gIssueDialog) {
        return;
    }
    auto* dlg = new IssueReportDialog();
    dlg->win = win;
    dlg->form.Init(win, kind);
    dlg->session = ++gIssueSession;
    gp::App* app = win->gpuiWin->app;
    dlg->info.kind = gp::InputKind::Textarea;
    dlg->info.readonly = true;
    dlg->info.focus = gp::FocusHandleNew(app);
    gp::InputSetValue(&dlg->info, ToGpui(dlg->form.info));
    dlg->subject.kind = gp::InputKind::Input;
    dlg->subject.focus = gp::FocusHandleNew(app);
    dlg->body.kind = gp::InputKind::Textarea;
    dlg->body.focus = gp::FocusHandleNew(app);
    dlg->email.kind = gp::InputKind::Input;
    dlg->email.focus = gp::FocusHandleNew(app);
    gIssueDialog = dlg;
    DialogsTrackFrameDialog(IssueDialogInFrame, [] { return gIssueDialog->win; }, CloseIssueDialog);
    DlgWindowSpec spec;
    spec.name = "issue-report";
    spec.title = IssueDialogTitle;
    spec.modal = true;
    spec.build = IssueReportDialogBuild;
    spec.close = CloseIssueDialog;
    spec.clientDx = kIssueDialogWidth;
    dlg->tool = DlgWindowOpen(spec, win);
    dlg->Refresh();
}

TempStr IssueReportDialogTestTemp(Str action, Str arg1, Str arg2, Str arg3) {
    if (str::Eq(action, StrL("result"))) {
        return LastIssueReportUrlForTest();
    }
    auto* dlg = gIssueDialog;
    if (!dlg) {
        return {};
    }
    if (str::Eq(action, StrL("submit"))) {
        gp::InputSetValue(&dlg->subject, ToGpui(arg1));
        gp::InputSetValue(&dlg->body, ToGpui(arg2));
        if (len(arg3) == 1) {
            int idx = arg3.s[0] - '0';
            if (idx >= 0 && idx < len(dlg->form.docs)) {
                dlg->form.attachDoc[idx] = true;
            }
        }
        SubmitIssueDialog();
    } else if (str::Eq(action, StrL("email"))) {
        gp::InputSetValue(&dlg->email, ToGpui(arg1));
    } else if (str::Eq(action, StrL("no-files"))) {
        dlg->form.attachLog = false;
        dlg->form.attachSettings = false;
    } else if (str::Eq(action, StrL("close"))) {
        CloseIssueDialog();
    } else if (str::Eq(action, StrL("state"))) {
        str::Builder b(GetTempArena());
        b.Append(fmt("%s\n%d %d\n", dlg->form.Title(), (int)dlg->form.attachLog, (int)dlg->form.attachSettings));
        for (int i = 0; i < len(dlg->form.docs); i++) {
            b.Append(fmt("%d %s\n", (int)dlg->form.attachDoc[i], dlg->form.docs[i]));
        }
        return ToStr(b);
    } else if (str::Eq(action, StrL("status"))) {
        return dlg->status;
    }
    return {};
}
