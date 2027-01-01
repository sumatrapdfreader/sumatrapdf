/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "EngineBase.h"
#include "DocController.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "DarkMode.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"
#include "PagePosition.h"

//   Go to page:   12                   (of 300)
//                          [Cancel] [Go to page]
// A chaptered document gets a Chapter line over the Page line.
constexpr int kGoToDlgDx = 340;
constexpr int kGoToEditChars = 6;
struct GoToPageWnd : WindowBase {
    ~GoToPageWnd() override {
        if (onTextDone.IsValid()) {
            onTextDone.Call({});
        }
        str::Free(promptTitle);
        str::Free(promptLabel);
        str::Free(promptInitial);
    }

    MainWindow* win = nullptr;
    int pageCount = 0;
    int chapterCount = 0;
    void OnLanguageChanged() override {
        if (labelOf) labelOf->SetText(fmt(Tr("(of %d)").s, pageCount));
        if (chapterLabelOf) chapterLabelOf->SetText(fmt(Tr("(of %d)").s, chapterCount));
    }
    bool onlyNumeric = true;
    bool hasChapters = false;
    bool bookmark = false;
    Func1<Str> onTextDone;
    Str promptTitle;
    Str promptLabel;
    Str promptInitial;
    Edit* editPage = nullptr;
    VirtText* labelOf = nullptr;
    // chapter row; only built when hasChapters was true at Create() time
    Edit* editChapter = nullptr;
    VirtText* chapterLabelOf = nullptr;
    VirtButton* btnCancel = nullptr;
    VirtButton* btnGo = nullptr;
    PlatformFont* fontText = nullptr;
    PlatformFont* fontQuery = nullptr;
    PlatformFont* fontMeta = nullptr;
    Color colTxt = kColorUnset;
    Color colBg = kColorUnset;
    Color colMuted = kColorUnset;
    Vec<VirtText*> labels;
    WCHAR typed = 0;

    bool Create(MainWindow* win);
    Edit* AddLine(VBox* vbox, DlgText label, VirtText** ofOut);
    void SetTarget(MainWindow* win);

    void OnCancel(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
    void ChangeCase(BookmarkCase mode);
};

static GoToPageWnd* gGoToPageWnd = nullptr;

// a replaced dialog is deleted later, when the global points at its successor
static void ClearGoToPageWnd(GoToPageWnd* wnd) {
    if (gGoToPageWnd == wnd) {
        gGoToPageWnd = nullptr;
    }
}

// caller (ShowGoToPageDialog) only reuses this window when hasChapters still
// matches, so the row layout built in Create() stays valid here
void GoToPageWnd::SetTarget(MainWindow* mainWin) {
    win = mainWin;
    pageCount = 0;
    onlyNumeric = true;
    Str pageLabel;
    chapterCount = 0;
    int chapterCur = 0;
    if (IsMainWindowValidAndNotClosing(win) && win->IsDocLoaded() && win->ctrl) {
        DocController* ctrl = win->ctrl;
        if (hasChapters) {
            Location cur = ctrl->CurrentLocation();
            chapterCount = ctrl->ChapterCount();
            chapterCur = cur.chapter;
            pageCount = ctrl->ChapterPageCount(cur.chapter);
            pageLabel = fmt("%d", cur.page);
        } else {
            pageCount = ctrl->PageCount();
            onlyNumeric = !ctrl->HasPageLabels();
            pageLabel = ctrl->GetPageLabelTemp(ctrl->CurrentPageNo());
        }
    }
    if (labelOf) {
        labelOf->SetText(fmt(Tr("(of %d)").s, pageCount));
    }
    if (editPage) {
        EditSetNumbersOnly(editPage, onlyNumeric);
        editPage->SetText(pageLabel);
        EditSelectAll(editPage);
    }
    if (chapterLabelOf) {
        chapterLabelOf->SetText(fmt(Tr("(of %d)").s, chapterCount));
    }
    if (editChapter) {
        editChapter->SetText(fmt("%d", chapterCur));
    }
}

void GoToPageWnd::OnCancel(VirtMouseEvent*) {
    ScheduleDelete();
}

void GoToPageWnd::ChangeCase(BookmarkCase mode) {
    Str name = editPage->GetTextTemp();
    TempStr changed = BookmarkNameCaseTemp(name, mode);
    EditSetFocus(editPage);
    if (!str::Eq(name, changed)) {
        // Keep the original text available to Ctrl+Z.
        EditSelectAll(editPage);
        SendMessageW(editPage->hwnd, EM_REPLACESEL, TRUE, (LPARAM)CWStrTemp(changed));
    }
}

void GoToPageWnd::OnOk(VirtMouseEvent*) {
    if (onTextDone.IsValid()) {
        auto done = onTextDone;
        onTextDone = {};
        TempStr text = editPage->GetTextTemp();
        ScheduleDelete();
        // A null string signals Cancel. OK can submit an empty name.
        done.Call(text.s ? text : StrL(""));
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded() || !win->ctrl) {
        ScheduleDelete();
        return;
    }
    if (hasChapters) {
        int chapter = editChapter ? ParseInt(editChapter->GetTextTemp()) : 1;
        int page = editPage ? ParseInt(editPage->GetTextTemp()) : 1;
        Location loc = win->ctrl->ClampLocation({chapter, page});
        win->ctrl->GoToLocation(loc, true);
        ScheduleDelete();
        return;
    }
    TempStr pageLabel = editPage ? editPage->GetTextTemp() : Str{};
    int newPageNo = win->ctrl->GetPageByLabel(pageLabel);
    if (win->ctrl->ValidPageNo(newPageNo)) {
        win->ctrl->GoToPage(newPageNo, true);
    }
    ScheduleDelete();
}

static void OnClose(WindowBase::CloseEvent* /*ev*/) {
    if (gGoToPageWnd) {
        gGoToPageWnd->OnCancel();
    }
}

static void OnDestroy(WindowBase::DestroyEvent* /*ev*/) {
    if (gGoToPageWnd) {
        gGoToPageWnd->ScheduleDelete();
    }
}

// a line: the label muted, the field in the larger font, "(of N)" at the end;
// SetTarget() fills in the values
Edit* GoToPageWnd::AddLine(VBox* vbox, DlgText label, VirtText** ofOut) {
    HBox* row = NewDlgRow();
    VirtText* t = NewDlgLabel(label, fontText, colMuted, kToolDlgLineDy, true);
    VecAppend(labels, t);
    row->AddChild(t);

    Edit::CreateArgs args;
    args.parent = hwnd;
    args.font = fontQuery;
    args.withBorder = false;
    args.selectAllOnFocus = true;
    args.isRtl = IsUIRtl();
    args.idealWidthChars = kGoToEditChars;
    args.numbersOnly = !onTextDone.IsValid();
    auto* e = new Edit();
    e->SetColors(colTxt, colBg);
    e->Create(args);
    row->AddChild(e, 1);

    if (ofOut) {
        *ofOut =
            NewVirtText({.s = fmt(Tr("(of %d)").s, 0), .font = fontMeta, .textColor = colMuted, .isRtl = IsUIRtl()});
        row->AddChild(*ofOut);
    }
    vbox->AddChild(new Padding(row, DpiScaledInsets(0, kToolDlgPadDx)));
    return e;
}

bool GoToPageWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    bool prompt = onTextDone.IsValid();
    if (!prompt && IsMainWindowValidAndNotClosing(win) && win->IsDocLoaded() && win->ctrl) {
        hasChapters = ShowChapterUi(win->ctrl);
    }

    colTxt = ThemeWindowTextColor();
    colBg = ThemeWindowControlBackgroundColor();
    colMuted = ThemeWindowDarkerTextColor();
    fontText = DlgUiFont(kToolDlgTextFontPx);
    fontQuery = DlgUiFont(kToolDlgQueryFontPx);
    fontMeta = DlgUiFont(kToolDlgMetaFontPx);
    SetFont(fontText);
    DlgText title = prompt ? DlgText(promptTitle) : TrD("Go to page");
    if (!CreateToolDialog(this, win ? win->hwndFrame : nullptr, title, fontText, colTxt, colBg)) {
        return false;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    if (hasChapters) {
        editChapter = AddLine(vbox, TrD("&Chapter:"), &chapterLabelOf);
        vbox->AddChild(new VirtLine());
    }
    DlgText label = hasChapters ? TrD("&Page:") : TrD("&Go to page:");
    editPage = AddLine(vbox, prompt ? promptLabel : label, prompt ? nullptr : &labelOf);
    // before sizing: "(of N)" widths depend on the values
    if (prompt) {
        editPage->SetText(promptInitial);
    } else {
        SetTarget(mainWin);
    }

    // the fields start in one column
    AlignDlgLabels(labels);

    btnCancel = NewDlgButton(hwnd, TrD("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<GoToPageWnd, VirtMouseEvent*, &GoToPageWnd::OnCancel>(this);
    btnGo = NewDlgButton(hwnd, prompt ? TrD("OK") : TrD("Go to page"), fontText, DlgButtonStyle::Filled, true);
    btnGo->onClick = MkMethod1<GoToPageWnd, VirtMouseEvent*, &GoToPageWnd::OnOk>(this);
    HBox* cases = nullptr;
    if (bookmark) {
        cases = NewDlgRow();
        auto* titleCase = NewDlgButton(hwnd, TrD("Title Case"), fontText, DlgButtonStyle::Ghost, false);
        titleCase->onClick =
            MkFunc1(+[](GoToPageWnd* w, VirtMouseEvent*) { w->ChangeCase(BookmarkCase::Title); }, this);
        cases->AddChild(titleCase);
        auto* sentence = NewDlgButton(hwnd, TrD("Sentence case"), fontText, DlgButtonStyle::Ghost, false);
        sentence->onClick =
            MkFunc1(+[](GoToPageWnd* w, VirtMouseEvent*) { w->ChangeCase(BookmarkCase::Sentence); }, this);
        cases->AddChild(sentence);
    }
    vbox->AddChild(NewDlgFooter(btnCancel, btnGo, cases));
    layout = vbox;

    SizeToLayout(this, layout, DpiScale(bookmark ? kToolDlgMinDx : kGoToDlgDx), 0, win ? win->hwndFrame : nullptr);
    UpdateTheme();

    SetIsVisible(true);
    Edit* focusTarget = hasChapters && editChapter ? editChapter : editPage;
    EditSelectAll(focusTarget);
    EditSetFocus(focusTarget);
    if (typed) {
        // after the select all that focusing the edit posted
        PostMessageW(focusTarget->hwnd, WM_CHAR, typed, 0);
    }
    return true;
}

static void OpenGoToPageWnd(MainWindow* win, GoToPageWnd* wnd) {
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0<GoToPageWnd>(ClearGoToPageWnd, wnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->SetFont(GetAppFont());
    if (!wnd->Create(win)) {
        delete wnd;
        return;
    }
    gGoToPageWnd = wnd;
    RunModalWindow(wnd->hwnd, win ? win->hwndFrame : nullptr);
}

// typed: the digit that opened the dialog, entered into its first field
void ShowGoToPageDialog(MainWindow* win, WCHAR typed) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded()) {
        return;
    }
    // the chapter row is only built in Create(); rebuild if the doc kind changed
    bool hasChapters = ShowChapterUi(win->ctrl);
    if (gGoToPageWnd && (gGoToPageWnd->onTextDone.IsValid() || gGoToPageWnd->hasChapters != hasChapters)) {
        gGoToPageWnd->ScheduleDelete();
        gGoToPageWnd = nullptr;
    }
    if (gGoToPageWnd) {
        gGoToPageWnd->SetTarget(win);
        if (gGoToPageWnd->hwnd) {
            gGoToPageWnd->DoLayout();
            HwndInvalidate(gGoToPageWnd->hwnd);
        }
        HwndSetFocus(gGoToPageWnd->hwnd);
        Edit* focusTarget =
            gGoToPageWnd->hasChapters && gGoToPageWnd->editChapter ? gGoToPageWnd->editChapter : gGoToPageWnd->editPage;
        EditSetFocus(focusTarget);
        return;
    }
    auto* wnd = new GoToPageWnd();
    wnd->typed = typed;
    OpenGoToPageWnd(win, wnd);
}

void ShowDocumentTextDialog(MainWindow* win, Str title, Str label, Str initial, Func1<Str> onDone, bool bookmark) {
    Str test;
    if (TakeTestDocumentText(test)) {
        onDone.Call(test);
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win)) {
        onDone.Call({});
        return;
    }
    if (gGoToPageWnd) {
        gGoToPageWnd->ScheduleDelete();
        gGoToPageWnd = nullptr;
    }
    auto* wnd = new GoToPageWnd();
    wnd->bookmark = bookmark;
    wnd->onTextDone = onDone;
    wnd->promptTitle = str::Dup(title);
    wnd->promptLabel = str::Dup(label);
    wnd->promptInitial = str::Dup(initial);
    OpenGoToPageWnd(win, wnd);
}
