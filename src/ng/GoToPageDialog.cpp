/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's GoToPageDialog.cpp is a modal WS_POPUPWINDOW: the chapter line
// (only for a chaptered document), the page line, each with its "(of %d)",
// and Cancel / Go to page. Here it is the same column of gpui elements, in a
// window of its own where the platform has one, else in a card over the frame.

#include "gui/GpuiBridge.h"
#include "VirtKeys.h"
#if OS_WIN
#include "base/Win.h"
#endif

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "EngineBase.h"
#include "DocController.h"
#include "PagePosition.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/PlatformFont.h"
#include "gui/ToolWindow.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

struct GoToPageDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    int pageCount = 0;
    int chapterCount = 0;
    bool hasChapters = false;
    bool bookmark = false;
    Func1<Str> onTextDone;
    Str promptTitle;
    Str promptLabel;
    gpui::InputState* editPage = nullptr;
    gpui::InputState* editChapter = nullptr;
    bool wantFocus = false;
    // opened by typing a digit: the field holds it, nothing to select
    bool keepText = false;
    // orig's modal window, where the platform can have one; null: a dialog in
    // the frame
    ToolWindow* tw = nullptr;
};

constexpr float kGoToDlgDx = 340;

static GoToPageDlg gGoToPage;

struct GoToPageView {
    static void OnCase(GoToPageView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t mode);
    static void OnOk(GoToPageView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(GoToPageView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnInput(GoToPageView* self, gp::Ctx* cx, const gp::InputEvent* ev);
};

static gp::Entity<GoToPageView> gGoToPageView;

static gp::InputState* NewNumberInput(gp::App* app, Str text) {
    auto* s = new gp::InputState();
    s->focus = gp::FocusHandleNew(app);
    gp::InputSetValue(s, ToGpui(text));
    return s;
}

static void FreeInputs() {
    delete gGoToPage.editPage;
    gGoToPage.editPage = nullptr;
    delete gGoToPage.editChapter;
    gGoToPage.editChapter = nullptr;
}

// the dialog in the frame; a window of its own is not the frame's business
bool IsGoToPageDialogVisible() {
    return gGoToPage.visible && !gGoToPage.tw;
}

void CloseGoToPageDialog() {
    if (!gGoToPage.visible) {
        return;
    }
    gGoToPage.visible = false;
    gGoToPage.bookmark = false;
    MainWindow* win = gGoToPage.win;
    if (gGoToPage.tw) {
        DlgWindowClose(&gGoToPage.tw);
    } else if (win && win->gpuiWin && gGoToPage.editPage) {
        InputBlurWhereFocused(gGoToPage.editPage, win->gpuiWin);
        if (gGoToPage.editChapter) {
            InputBlurWhereFocused(gGoToPage.editChapter, win->gpuiWin);
        }
    }
    FreeInputs();
    auto done = gGoToPage.onTextDone;
    gGoToPage.onTextDone = {};
    str::Free(gGoToPage.promptTitle);
    str::Free(gGoToPage.promptLabel);
    gGoToPage.promptTitle = {};
    gGoToPage.promptLabel = {};
    AppShellInvalidate(win);
    if (done.IsValid()) {
        done.Call({});
    }
}

// orig's GoToPageWnd::OnOk
static void GoToPageOk(MainWindow* win) {
    if (gGoToPage.onTextDone.IsValid()) {
        TempStr text = InputTextTemp(gGoToPage.editPage);
        auto done = gGoToPage.onTextDone;
        gGoToPage.onTextDone = {};
        CloseGoToPageDialog();
        // A null string signals Cancel. OK can submit an empty name.
        done.Call(text.s ? text : StrL(""));
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded() || !win->ctrl) {
        CloseGoToPageDialog();
        return;
    }
    if (gGoToPage.hasChapters) {
        int chapter = gGoToPage.editChapter ? ParseInt(InputTextTemp(gGoToPage.editChapter)) : 1;
        int page = gGoToPage.editPage ? ParseInt(InputTextTemp(gGoToPage.editPage)) : 1;
        Location loc = win->ctrl->ClampLocation({chapter, page});
        win->ctrl->GoToLocation(loc, true);
        CloseGoToPageDialog();
        return;
    }
    TempStr pageLabel = InputTextTemp(gGoToPage.editPage);
    int newPageNo = win->ctrl->GetPageByLabel(pageLabel);
    logf("GoToPageDialog: '%s' -> page %d\n", pageLabel, newPageNo);
    if (win->ctrl->ValidPageNo(newPageNo)) {
        win->ctrl->GoToPage(newPageNo, true);
    }
    CloseGoToPageDialog();
}

void GoToPageView::OnCase(GoToPageView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t mode) {
    auto* edit = gGoToPage.editPage;
    Str name = InputTextTemp(edit);
    TempStr changed = BookmarkNameCaseTemp(name, (BookmarkCase)mode);
    gp::InputFocus(edit, cx->app, cx->win);
    if (!str::Eq(name, changed)) {
        gp::InputSelectAll(edit, cx->app, cx->win);
        gp::InputReplace(edit, cx->app, cx->win, ToGpui(changed));
    }
    gp::Notify(cx);
}

void GoToPageView::OnOk(GoToPageView*, gp::Ctx* cx, const gp::ClickEvent*) {
    GoToPageOk(gGoToPage.win);
    gp::Notify(cx);
}

void GoToPageView::OnCancel(GoToPageView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseGoToPageDialog();
    gp::Notify(cx);
}

void GoToPageView::OnInput(GoToPageView*, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind != gp::InputEventKind::PressEnter) {
        return;
    }
    GoToPageOk(gGoToPage.win);
    gp::Notify(cx);
}

static Str GoToPageTitle() {
    return gGoToPage.promptTitle ? gGoToPage.promptTitle : Tr("Go to page");
}

static void OpenGoToPageDialog(MainWindow* win) {
    gGoToPage.visible = true;
    DialogsTrackFrameDialog(IsGoToPageDialogVisible, [] { return gGoToPage.win; }, CloseGoToPageDialog);
    gGoToPage.wantFocus = true;
    DlgWindowSpec spec;
    spec.name = "gotopage";
    spec.title = GoToPageTitle;
    spec.build = GoToPageDialogBuild;
    spec.close = CloseGoToPageDialog;
    spec.clientDx = gGoToPage.bookmark ? kToolDlgMinDx : kGoToDlgDx;
    gGoToPage.tw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

// typed: the digit that opened the dialog, entered into its first field
void ShowGoToPageDialog(MainWindow* win, Str typed) {
    if (!IsMainWindowValidAndNotClosing(win) || !win->IsDocLoaded() || !win->ctrl) {
        return;
    }
    DocController* ctrl = win->ctrl;
    if (gGoToPage.visible) {
        CloseGoToPageDialog();
    }
    FreeInputs();
    gGoToPage.win = win;
    gGoToPage.hasChapters = ShowChapterUi(ctrl);
    gp::App* app = win->gpuiWin ? win->gpuiWin->app : nullptr;
    if (gGoToPage.hasChapters) {
        Location cur = ctrl->CurrentLocation();
        gGoToPage.chapterCount = ctrl->ChapterCount();
        gGoToPage.pageCount = ctrl->ChapterPageCount(cur.chapter);
        gGoToPage.editChapter = NewNumberInput(app, fmt("%d", cur.chapter));
        gGoToPage.editPage = NewNumberInput(app, fmt("%d", cur.page));
    } else {
        gGoToPage.chapterCount = 0;
        gGoToPage.pageCount = ctrl->PageCount();
        gGoToPage.editPage = NewNumberInput(app, ctrl->GetPageLabelTemp(ctrl->CurrentPageNo()));
    }
    gGoToPage.keepText = len(typed) > 0;
    if (gGoToPage.keepText) {
        gp::InputSetValue(gGoToPage.hasChapters ? gGoToPage.editChapter : gGoToPage.editPage, ToGpui(typed));
    }
    OpenGoToPageDialog(win);
}

void ShowDocumentTextDialog(MainWindow* win, Str title, Str label, Str initial, Func1<Str> onDone, bool bookmark) {
    Str test;
    if (TakeTestDocumentText(test)) {
        onDone.Call(test);
        return;
    }
    if (!IsMainWindowValidAndNotClosing(win) || !win->gpuiWin) {
        onDone.Call({});
        return;
    }
    CloseGoToPageDialog();
    gGoToPage.win = win;
    gGoToPage.hasChapters = false;
    gGoToPage.bookmark = bookmark;
    gGoToPage.onTextDone = onDone;
    gGoToPage.keepText = false;
    gGoToPage.promptTitle = str::Dup(title);
    gGoToPage.promptLabel = str::Dup(label);
    gGoToPage.editPage = NewNumberInput(win->gpuiWin->app, initial);
    OpenGoToPageDialog(win);
}

// a line: the label, the field and "(of N)" muted at the end
static gp::El* GoToLine(gp::Ctx* cx, Str label, float labelDx, gp::InputState* edit, Str id, int ofCount) {
    edit->onChange = gp::ListenTo(gGoToPageView, &GoToPageView::OnInput);
    gp::El* row = DlgLine(cx, label, labelDx, id, edit, DlgField::Plain);
    Color colMuted = ThemeWindowTextDisabledColor();
    TempStr of = fmt(Tr("(of %d)").s, ofCount);
    row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, of))->Font(kToolDlgMetaFontPx)->Fg(ToGpui(colMuted))->Shrink0());
    return row;
}

gp::El* GoToPageDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gGoToPage.visible || gGoToPage.win != win) {
        return nullptr;
    }
    if (gGoToPage.tw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gGoToPageView.IsValid()) {
        gGoToPageView = gp::EntityNewState<GoToPageView>(cx->app);
    }
    gp::Listener onOk = gp::ListenTo(gGoToPageView, &GoToPageView::OnOk);
    gp::Listener onCancel = gp::ListenTo(gGoToPageView, &GoToPageView::OnCancel);
    DlgSetDefault(cx, onOk);

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    bool prompt = gGoToPage.onTextDone.IsValid();
    if (prompt) {
        auto* edit = gGoToPage.editPage;
        edit->onChange = gp::ListenTo(gGoToPageView, &GoToPageView::OnInput);
        col->Child(DlgLine(cx, gGoToPage.promptLabel, 0, StrL("document-text"), edit, DlgField::Plain));
    } else if (gGoToPage.hasChapters) {
        // the fields start in one column; the labels are in the app font's
        // family, a size up
        float labelDx = std::max(DlgWinTextDx(cx, Tr("&Chapter:"), (float)kToolDlgTextFontPx),
                                 DlgWinTextDx(cx, Tr("&Page:"), (float)kToolDlgTextFontPx));
        col->Child(GoToLine(cx, Tr("&Chapter:"), labelDx, gGoToPage.editChapter, StrL("goto-chapter"),
                            gGoToPage.chapterCount));
        col->Child(DlgHairline(cx));
        col->Child(GoToLine(cx, Tr("&Page:"), labelDx, gGoToPage.editPage, StrL("goto-page"), gGoToPage.pageCount));
    } else {
        col->Child(GoToLine(cx, Tr("&Go to page:"), 0, gGoToPage.editPage, StrL("goto-page"), gGoToPage.pageCount));
    }
    gp::El* cases = nullptr;
    if (gGoToPage.bookmark) {
        auto change = [](BookmarkCase mode) {
            return gp::ListenTo(gGoToPageView, &GoToPageView::OnCase, (int64_t)mode);
        };
        cases = gp::Div(cx->a)->FlexRow()->Gap(kToolDlgGapDx);
        cases->Child(DlgGhostButton(cx, GStrL("bookmark-title-case"), Tr("Title Case"), change(BookmarkCase::Title)));
        cases->Child(
            DlgGhostButton(cx, GStrL("bookmark-sentence-case"), Tr("Sentence case"), change(BookmarkCase::Sentence)));
    }
    col->Child(DlgFooter(cx, prompt ? Tr("OK") : Tr("Go to page"), onOk, onCancel, cases));
    float width = gGoToPage.bookmark ? kToolDlgMinDx : kGoToDlgDx;
    gp::El* content = DlgToolContent(cx, col, GoToPageTitle(), width, onCancel);

    if (gGoToPage.wantFocus) {
        gp::InputState* focusTarget =
            (gGoToPage.hasChapters && gGoToPage.editChapter) ? gGoToPage.editChapter : gGoToPage.editPage;
        gp::InputFocus(focusTarget, cx->app, cx->win);
        if (!gGoToPage.keepText) {
            gp::InputSelectAll(focusTarget, cx->app, cx->win);
        }
        gGoToPage.wantFocus = cx->win->input != focusTarget;
    }
    return content;
}
