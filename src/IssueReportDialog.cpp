/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/File.h"
#include "base/Win.h"
#include "gui/Dpi.h"
#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "SumatraConfig.h"
#include "Theme.h"
#include "Translations.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"
#include "IssueReport.h"

constexpr int kIssueDialogWidth = 540;
constexpr int kIssueDescriptionLines = 7;

struct IssueReportWnd : WindowBase {
    IssueReportForm form;
    Edit* subject = nullptr;
    Edit* body = nullptr;
    Checkbox* logFile = nullptr;
    Checkbox* settings = nullptr;
    Checkbox* docs[kIssueReportDocLimit]{};
    VirtText* status = nullptr;
    VirtButton* submit = nullptr;
    u64 session = 0;
    bool uploading = false;

    bool Create(MainWindow*, IssueReportKind);
    Edit* AddEdit(VBox*, PlatformFont*, int lines, Str initial = {});
    void SetStatus(Str);
    void Submit(VirtMouseEvent* = nullptr);
    void Cancel(VirtMouseEvent* = nullptr);
    TempStr TestState();
};

static IssueReportWnd* gIssueWnd;
static u64 gIssueSession;

static void IssueDialogClosed() {
    gIssueWnd = nullptr;
}

void IssueReportWnd::Cancel(VirtMouseEvent*) {
    ScheduleDelete();
}

void IssueReportWnd::SetStatus(Str text) {
    status->SetText(text ? text : StrL(" "));
    Rect bounds = HwndClientRect(hwnd);
    LayoutToSize(layout, Size(bounds.dx, bounds.dy));
    InvalidateRect(hwnd, nullptr, FALSE);
}

static void IssueSubmitDone(u64* session, const IssueReportResult* result) {
    u64 expected = *session;
    delete session;
    auto* wnd = gIssueWnd;
    if (!wnd || wnd->session != expected) {
        return;
    }
    wnd->uploading = false;
    SetDlgButtonEnabled(wnd->submit, DlgButtonStyle::Filled, true);
    if (result->error) {
        wnd->SetStatus(result->error);
    } else if (OpenIssueReportUrl(result->url)) {
        wnd->ScheduleDelete();
    } else {
        wnd->SetStatus(Tr("Could not open GitHub in your browser."));
    }
}

void IssueReportWnd::Submit(VirtMouseEvent*) {
    if (uploading) {
        return;
    }
    form.attachLog = logFile->IsChecked();
    form.attachSettings = settings->IsChecked();
    for (int i = 0; i < len(form.docs); i++) {
        form.attachDoc[i] = docs[i]->IsChecked();
    }
    auto* serial = new u64(session);
    TempStr description = str::ReplaceTemp(body->GetTextTemp(), StrL("\r\n"), StrL("\n"));
    TempStr error = StartIssueReport(form, subject->GetTextTemp(), description, MkFunc1(IssueSubmitDone, serial));
    if (error) {
        delete serial;
        SetStatus(error);
        return;
    }
    uploading = true;
    SetDlgButtonEnabled(submit, DlgButtonStyle::Filled, false);
    SetStatus(Tr("Preparing issue…"));
}

Edit* IssueReportWnd::AddEdit(VBox* col, PlatformFont* font, int lines, Str initial) {
    Edit::CreateArgs args;
    args.parent = hwnd;
    args.font = font;
    args.withBorder = true;
    args.isMultiLine = lines > 1;
    args.idealSizeLines = lines;
    args.text = initial;
    auto* edit = new Edit();
    edit->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
    edit->Create(args);
    col->AddChild(new Padding(edit, DpiScaledInsets(4, kToolDlgPadDx, 4, kToolDlgPadDx)));
    return edit;
}

bool IssueReportWnd::Create(MainWindow* win, IssueReportKind kind) {
    form.Init(win, kind);
    session = ++gIssueSession;
    PlatformFont* font = DlgUiFont(kToolDlgTextFontPx);
    SetFont(font);
    Color textColor = ThemeWindowTextColor();
    if (!CreateToolDialog(this, win->hwndFrame, form.Title(), font, textColor, ThemeWindowControlBackgroundColor())) {
        return false;
    }
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    Edit* info = AddEdit(col, font, 4, str::ReplaceTemp(form.info, StrL("\n"), StrL("\r\n")));
    SendMessageW(info->hwnd, EM_SETREADONLY, TRUE, 0);
    col->AddChild(NewDlgCaption(form.Prompt(), font, textColor));
    subject = AddEdit(col, font, 1);
    body = AddEdit(col, font, kIssueDescriptionLines);

    logFile = NewDlgCheckbox(hwnd, Tr("Log file"), font, true);
    settings = NewDlgCheckbox(hwnd, Tr("Settings"), font, true);
    auto* row = new HBox();
    row->AddChild(logFile);
    row->AddChild(new Padding(settings, DpiScaledInsets(0, 0, 0, kToolDlgGapDx)));
    col->AddChild(new Padding(row, DpiScaledInsets(4, kToolDlgPadDx, 4, kToolDlgPadDx)));
    for (int i = 0; i < len(form.docs); i++) {
        auto label = str::ReplaceTemp(path::GetBaseNameTemp(form.docs[i]), StrL("&"), StrL("&&"));
        docs[i] = NewDlgCheckbox(hwnd, label, font, false);
        col->AddChild(new Padding(docs[i], DpiScaledInsets(2, kToolDlgPadDx, 2, kToolDlgPadDx)));
    }
    col->AddChild(NewDlgCaption(Tr("The files are not public, only visible by SumatraPDF developer"), font,
                                ThemeWindowDarkerTextColor()));
    status = NewDlgCaption(StrL(" "), font, ThemeWindowDarkerTextColor());
    col->AddChild(status);
    submit = NewDlgButton(hwnd, Tr("Upload and create issue"), font, DlgButtonStyle::Filled, false);
    submit->onClick = MkMethod1<IssueReportWnd, VirtMouseEvent*, &IssueReportWnd::Submit>(this);
    auto* cancel = NewDlgButton(hwnd, Tr("Cancel"), font, DlgButtonStyle::Outline, false);
    cancel->onClick = MkMethod1<IssueReportWnd, VirtMouseEvent*, &IssueReportWnd::Cancel>(this);
    col->AddChild(NewDlgFooter(cancel, submit, nullptr));
    layout = col;
    SizeToLayout(this, layout, DpiScale(kIssueDialogWidth), 0, win->hwndFrame);
    UpdateTheme();
    SetIsVisible(true);
    HwndSetFocus(subject->hwnd);
    return true;
}

static void CloseIssueDialog(WindowBase::CloseEvent*) {
    if (gIssueWnd) {
        gIssueWnd->ScheduleDelete();
    }
}

void ShowIssueReportDialog(MainWindow* win, IssueReportKind kind) {
    if (!CanReportIssue() || !IsMainWindowValidAndNotClosing(win) || gIssueWnd) {
        return;
    }
    auto* wnd = new IssueReportWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(IssueDialogClosed);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(CloseIssueDialog);
    if (!wnd->Create(win, kind)) {
        delete wnd;
        return;
    }
    gIssueWnd = wnd;
    // Test control requests run on the UI thread and need to return before the modal loop starts.
    if (!gForTesting) {
        RunModalWindow(wnd->hwnd, win->hwndFrame);
    }
}

TempStr IssueReportWnd::TestState() {
    str::Builder b(GetTempArena());
    b.Append(fmt("%s\n%d %d\n", form.Title(), (int)logFile->IsChecked(), (int)settings->IsChecked()));
    for (int i = 0; i < len(form.docs); i++) {
        b.Append(fmt("%d %s\n", (int)docs[i]->IsChecked(), form.docs[i]));
    }
    return ToStr(b);
}

TempStr IssueReportDialogTestTemp(Str action, Str arg1, Str arg2, Str arg3) {
    if (str::Eq(action, StrL("result"))) {
        return LastIssueReportUrlForTest();
    }
    if (!gIssueWnd) {
        return {};
    }
    if (str::Eq(action, StrL("submit"))) {
        gIssueWnd->subject->SetText(arg1);
        gIssueWnd->body->SetText(str::ReplaceTemp(arg2, StrL("\n"), StrL("\r\n")));
        if (len(arg3) == 1) {
            int idx = arg3.s[0] - '0';
            if (idx >= 0 && idx < len(gIssueWnd->form.docs)) {
                gIssueWnd->docs[idx]->SetIsChecked(true);
            }
        }
        gIssueWnd->Submit();
    } else if (str::Eq(action, StrL("close"))) {
        gIssueWnd->ScheduleDelete();
    } else if (str::Eq(action, StrL("state"))) {
        return gIssueWnd->TestState();
    } else if (str::Eq(action, StrL("status"))) {
        return gIssueWnd->status->s;
    }
    return {};
}
