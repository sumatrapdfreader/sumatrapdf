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
    DlgEditArgs args;
    args.parent = hwnd;
    args.font = font;
    args.withBorder = true;
    args.isMultiLine = lines > 1;
    args.idealSizeLines = lines;
    args.text = initial;
    Edit* edit = NewDlgEditWithArgs(args);
    if (ThemeIsWin11()) {
        col->AddChild(edit);
    } else {
        col->AddChild(new Padding(edit, DpiScaledInsets(4, kToolDlgPadDx, 4, kToolDlgPadDx)));
    }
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
    bool win11 = ThemeIsWin11();
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    VBox* descBox = col;
    if (win11) {
        descBox = new VBox();
        descBox->alignCross = CrossAxisAlign::Stretch;
        descBox->gap = DpiScale(8);
    }
    Edit* info = AddEdit(descBox, font, 4, str::ReplaceTemp(form.info, StrL("\n"), StrL("\r\n")));
    SendMessageW(info->hwnd, EM_SETREADONLY, TRUE, 0);
    VirtText* promptCap = NewDlgCaption(form.Prompt(), font, textColor);
    if (win11) {
        promptCap->padding = Insets{};
    }
    descBox->AddChild(promptCap);
    subject = AddEdit(descBox, font, 1);
    body = AddEdit(descBox, font, kIssueDescriptionLines);
    if (win11) {
        col->AddChild(NewDlgSection(descBox));
    }

    logFile = NewDlgCheckbox(hwnd, Tr("Log file"), font, true);
    settings = NewDlgCheckbox(hwnd, Tr("Settings"), font, true);
    auto* row = new HBox();
    row->AddChild(logFile);
    row->AddChild(new Padding(settings, DpiScaledInsets(0, 0, 0, kToolDlgGapDx)));
    VBox* attachTarget = col;
    if (win11) {
        attachTarget = new VBox();
        attachTarget->alignCross = CrossAxisAlign::Stretch;
        attachTarget->gap = DpiScale(4);
        attachTarget->AddChild(row);
    } else {
        col->AddChild(new Padding(row, DpiScaledInsets(4, kToolDlgPadDx, 4, kToolDlgPadDx)));
    }
    for (int i = 0; i < len(form.docs); i++) {
        auto label = str::ReplaceTemp(path::GetBaseNameTemp(form.docs[i]), StrL("&"), StrL("&&"));
        docs[i] = NewDlgCheckbox(hwnd, label, font, false);
        if (win11) {
            attachTarget->AddChild(docs[i]);
        } else {
            col->AddChild(new Padding(docs[i], DpiScaledInsets(2, kToolDlgPadDx, 2, kToolDlgPadDx)));
        }
    }
    VirtText* priv = NewDlgCaption(Tr("The files are not public, only visible by SumatraPDF developer"), font,
                                   ThemeWindowDarkerTextColor());
    if (win11) {
        priv->padding = Insets{};
        attachTarget->AddChild(priv);
        col->AddChild(NewDlgSection(attachTarget));
    } else {
        col->AddChild(priv);
    }
    status = NewDlgCaption(StrL(" "), font, ThemeWindowDarkerTextColor());
    col->AddChild(status);
    submit = NewDlgButton(hwnd, Tr("Create issue on GitHub"), font, DlgButtonStyle::Filled, false);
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

struct CrashFileList : ControlBase {
    int rows = 0;

    Size GetIdealSize() override {
        constexpr int maxVisibleRows = 10;
        int visibleRows = rows < maxVisibleRows ? rows : maxVisibleRows;
        return {DpiScale(390), DpiScale(visibleRows * 24 + 8)};
    }

    void SetBounds(Rect bounds) override {
        ControlBase::SetBounds(bounds);
        ListView_SetColumnWidth(hwnd, 0, HwndClientRect(hwnd).dx - DpiScale(4));
    }
};

struct CrashFileWnd : WindowBase {
    CrashFileUpload request;
    CrashFileList* files = nullptr;
    VirtButton* cancel = nullptr;
    VirtButton* upload = nullptr;
    VirtText* status = nullptr;
    bool uploading = false;

    bool Create();
    void UpdateButtons();
    void OnFileChanged(ControlBase::NotifyReflectEvent*);
    void OnClose(CloseEvent*);
    void Cancel(VirtMouseEvent*);
    void Upload(VirtMouseEvent*);
    void UploadDone(const IssueReportResult*);
};

void CrashFileWnd::UpdateButtons() {
    bool any = false;
    for (int i = 0; i < len(request.files) && !any; i++) {
        any = ListView_GetCheckState(files->hwnd, i) != 0;
    }
    files->SetIsEnabled(!uploading);
    SetDlgButtonEnabled(cancel, DlgButtonStyle::Outline, !uploading);
    SetDlgButtonEnabled(upload, DlgButtonStyle::Filled, !uploading && any);
}

void CrashFileWnd::OnFileChanged(ControlBase::NotifyReflectEvent* ev) {
    auto* hdr = (NMHDR*)ev->lparam;
    if (hdr->code == LVN_ITEMCHANGED) {
        UpdateButtons();
    }
}

void CrashFileWnd::OnClose(CloseEvent*) {
    Cancel(nullptr);
}

void CrashFileWnd::Cancel(VirtMouseEvent*) {
    if (!uploading) {
        ScheduleDelete();
    }
}

void CrashFileWnd::UploadDone(const IssueReportResult* result) {
    uploading = false;
    if (len(result->error) == 0) {
        ScheduleDelete();
        return;
    }
    status->SetText(result->error);
    UpdateButtons();
    DoLayout();
    HwndInvalidate(hwnd);
}

void CrashFileWnd::Upload(VirtMouseEvent*) {
    if (uploading) {
        return;
    }
    Vec<int> selected;
    for (int i = 0; i < len(request.files); i++) {
        if (ListView_GetCheckState(files->hwnd, i)) {
            VecAppend(selected, i);
        }
    }
    if (len(selected) == 0) {
        return;
    }
    TempStr error = StartCrashFileUpload(
        request, selected, MkMethod1<CrashFileWnd, const IssueReportResult*, &CrashFileWnd::UploadDone>(this));
    uploading = len(error) == 0;
    status->SetText(uploading ? Tr("Uploading files...") : error);
    UpdateButtons();
    DoLayout();
    HwndInvalidate(hwnd);
}

bool CrashFileWnd::Create() {
    PlatformFont* font = DlgUiFont(kToolDlgTextFontPx);
    SetFont(font);
    Color textColor = ThemeWindowTextColor();
    Color bg = ThemeWindowControlBackgroundColor();
    if (!CreateToolDialog(this, nullptr, Tr("SumatraPDF crashed"), font, textColor, bg)) {
        return false;
    }
    closeOnEsc = true;
    onClose = MkMethod1<CrashFileWnd, WindowBase::CloseEvent*, &CrashFileWnd::OnClose>(this);
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    layout = col;

    Edit::CreateArgs introArgs;
    introArgs.parent = hwnd;
    introArgs.font = font;
    introArgs.isMultiLine = true;
    introArgs.idealSizeLines = 4;
    introArgs.text =
        Tr("SumatraPDF may have crashed while processing one of these files. If you send the file to the "
           "SumatraPDF developer, we might be able to fix the crash. Only the SumatraPDF developer can "
           "access the files.");
    auto* intro = new Edit();
    col->AddChild(new Padding(intro, DpiScaledInsets(8, kToolDlgPadDx)));
    intro->SetColors(textColor, bg);
    if (!intro->Create(introArgs)) {
        return false;
    }
    SendMessageW(intro->hwnd, EM_SETREADONLY, TRUE, 0);

    files = new CrashFileList();
    files->rows = len(request.files);
    col->AddChild(new Padding(files, DpiScaledInsets(4, kToolDlgPadDx)));
    CreateControlArgs listArgs;
    listArgs.parent = hwnd;
    listArgs.font = font;
    listArgs.className = WStrL(WC_LISTVIEWW);
    listArgs.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_NOCOLUMNHEADER;
    if (!files->CreateControl(listArgs)) {
        return false;
    }
    ListView_SetExtendedListViewStyle(files->hwnd, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    ListView_SetBkColor(files->hwnd, bg);
    ListView_SetTextBkColor(files->hwnd, bg);
    ListView_SetTextColor(files->hwnd, textColor);
    LVCOLUMNW column{};
    column.mask = LVCF_WIDTH;
    column.cx = DpiScale(390);
    ListView_InsertColumn(files->hwnd, 0, &column);
    for (int i = 0; i < len(request.files); i++) {
        LVITEMW row{};
        row.mask = LVIF_TEXT;
        row.iItem = i;
        row.pszText = CWStrTemp(path::GetBaseNameTemp(request.files[i]));
        ListView_InsertItem(files->hwnd, &row);
    }

    status = NewDlgCaption(StrL(" "), font, textColor);
    col->AddChild(status);
    cancel = NewDlgButton(hwnd, Tr("Cancel"), font, DlgButtonStyle::Outline, false);
    cancel->onClick = MkMethod1<CrashFileWnd, VirtMouseEvent*, &CrashFileWnd::Cancel>(this);
    upload = NewDlgButton(hwnd, Tr("Upload"), font, DlgButtonStyle::Filled, true);
    upload->onClick = MkMethod1<CrashFileWnd, VirtMouseEvent*, &CrashFileWnd::Upload>(this);
    col->AddChild(NewDlgFooter(cancel, upload));
    files->onNotifyReflect =
        MkMethod1<CrashFileWnd, ControlBase::NotifyReflectEvent*, &CrashFileWnd::OnFileChanged>(this);
    UpdateButtons();
    SizeToLayout(this, layout, DpiScale(kIssueDialogWidth), 0, nullptr);
    UpdateTheme();
    return true;
}

int RunCrashFileDialog(Str manifest) {
    auto* wnd = new CrashFileWnd();
    if (!wnd->request.Load(manifest) || !CanUploadCrashFiles() || !wnd->Create()) {
        log(StrL("RunCrashFileDialog: could not open attachment dialog\n"));
        delete wnd;
        return 1;
    }
    HWND hwnd = wnd->hwnd;
    wnd->SetIsVisible(true);
    HwndSetFocus(wnd->files->hwnd);
    RunModalWindow(hwnd, nullptr);
    return 0;
}
