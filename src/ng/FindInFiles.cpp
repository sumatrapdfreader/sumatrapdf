/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"

#include "gui/Dpi.h"
#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "Commands.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "shared/PdfToolsCommon.h"
#include "SumatraDialogs.h"
#include "FindInFilesCommon.h"
#include "FilterHighlightDraw.h"

constexpr float kFilesWidth = 680;
constexpr float kFilesListHeight = 14 * kDlgListRowDy;

struct FilesDialog {
    MainWindow* win = nullptr;
    ToolWindow* tw = nullptr;
    gp::InputState query;
    gp::InputState folder;
    FileSearch search;
    bool wantFocus = true;
    bool tabs = false;
    bool recursive = true;
    bool matchCase = false;
    bool regex = false;
    float scrollY = 0;
    int selected = -1;
};

static FilesDialog* gFiles = nullptr;

static void RefreshFiles() {
    if (gFiles->tw) {
        ToolWindowInvalidate(gFiles->tw);
    } else {
        AppShellInvalidate(gFiles->win);
    }
}

bool IsFindInFilesVisible() {
    return gFiles && !gFiles->tw;
}

void CloseFindInFiles() {
    if (!gFiles) {
        return;
    }
    FilesDialog* d = gFiles;
    gFiles = nullptr;
    gp::Window* host = d->tw ? ToolWindowGpui(d->tw) : d->win->gpuiWin;
    if (host) {
        gp::InputBlur(&d->query, host->app, host);
        gp::InputBlur(&d->folder, host->app, host);
    }
    DlgWindowClose(&d->tw);
    AppShellInvalidate(d->win);
    delete d;
}

static Str FilesTitle() {
    return Tr("Find in Files");
}

FileSearch* FileSearchForTest(MainWindow** owner) {
    if (!gFiles) {
        return nullptr;
    }
    *owner = gFiles->win;
    return &gFiles->search;
}

void ShowFindInFiles(MainWindow* win) {
    if (gFiles) {
        if (gFiles->tw) {
            ToolWindowActivate(gFiles->tw);
        }
        gFiles->wantFocus = true;
        RefreshFiles();
        return;
    }
    gFiles = new FilesDialog();
    auto* d = gFiles;
    d->win = win;
    d->query.focus = gp::FocusHandleNew(win->gpuiWin->app);
    d->folder.focus = gp::FocusHandleNew(win->gpuiWin->app);
    gp::InputSetValue(&d->folder, ToGpui(FileSearchFolderTemp(win)));
    d->search.updated = MkFunc0Void(RefreshFiles);
    DialogsTrackFrameDialog(IsFindInFilesVisible, [] { return gFiles ? gFiles->win : nullptr; }, CloseFindInFiles);
    DlgWindowSpec spec;
    spec.name = "findinfiles";
    spec.title = FilesTitle;
    spec.modal = false;
    spec.owned = true;
    spec.build = FindInFilesBuild;
    spec.close = CloseFindInFiles;
    spec.clientDx = kFilesWidth;
    d->tw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

struct FilesView {
    static void Close(FilesView*, gp::Ctx*, const gp::ClickEvent*) { CloseFindInFiles(); }

    static void Run(FilesView*, gp::Ctx*, const gp::ClickEvent*) {
        auto* d = gFiles;
        if (d->search.job) {
            d->search.Stop();
            d->search.SetStatus(Tr("Stopped"));
            return;
        }
        d->scrollY = 0;
        d->selected = -1;
        d->search.Start(InputTextTemp(&d->query), InputTextTemp(&d->folder), d->tabs, d->recursive, d->regex,
                        d->matchCase);
    }

    static void Browse(FilesView*, gp::Ctx* cx, const gp::ClickEvent*) {
        Str dir = AppShellPromptForFolderTemp(gFiles->win, FilesTitle());
        if (gFiles && len(dir)) {
            gp::InputSetValue(&gFiles->folder, ToGpui(dir));
            gp::Notify(cx);
        }
    }

    static void Toggle(FilesView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t key) {
        auto* d = gFiles;
        bool* options[] = {&d->tabs, &d->recursive, &d->matchCase, &d->regex};
        *options[key] = !*options[key];
        gp::Notify(cx);
    }

    static void Select(FilesView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t index) {
        gFiles->selected = (int)index;
        gp::Notify(cx);
        gFiles->search.Open(gFiles->win, (int)index);
    }

    static void Scroll(FilesView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
        gFiles->scrollY = ev->offsetY;
        gp::Notify(cx);
    }
};

static gp::Entity<FilesView> gFilesView;

static gp::El* FileResultRow(void*, gp::Ctx* cx, int i) {
    if (!gFiles || i < 0 || i >= len(gFiles->search.rows)) {
        return nullptr;
    }
    const auto& hit = gFiles->search.rows[i];
    const auto& theme = gp::ThemeNow(cx->app);
    auto* row = gp::Div(cx->a)
                    ->FlexRowDir(cx->app)
                    ->W(gp::kFill)
                    ->H(kDlgListRowDy)
                    ->ItemsCenter()
                    ->PadX(8)
                    ->Cursor(gp::CursorKind::Pointer)
                    ->PathClick(GpuiDup(cx->a, fmt("file-hit-%d", i)))
                    ->OnClick(gp::ListenTo(gFilesView, &FilesView::Select, (intptr_t)i));
    if (i == gFiles->selected) {
        row->Bg(theme.selection);
    } else {
        row->HoverBg(theme.tokens.muted);
    }
    return row->Child(
        FilterHighlightText(cx, hit.label, {}, theme.foreground, kToolDlgTextFontPx, hit.boldStart, hit.boldLen)
            ->Flex1()
            ->MinW(0)
            ->ClipX());
}

gp::El* FindInFilesBuild(MainWindow* win, gp::Ctx* cx) {
    auto* d = gFiles;
    if (!d || d->win != win || (d->tw && !DlgWindowIsHost(cx))) {
        return nullptr;
    }
    if (!gFilesView.IsValid()) {
        gFilesView = gp::EntityNewState<FilesView>(cx->app);
    }
    gp::Listener run = gp::ListenTo(gFilesView, &FilesView::Run);
    DlgSetDefault(cx, run, true);
    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    gp::El* row = DlgFieldRow(cx);
    row->Child(DlgFieldLabel(cx, Tr("Find:"), 0));
    row->Child(DlgUnderlineInput(cx, GStrL("files-query"), &d->query, kToolDlgQueryFontPx, ThemeEdgeColor())
                   ->Flex1()
                   ->MinW(0));
    row->Child(DlgFilledButton(cx, GStrL("files-run"), d->search.job ? Tr("Stop") : Tr("Search"), run));
    col->Child(DlgSection(cx)->Child(row));
    row = DlgFieldRow(cx);
    row->Child(DlgFieldLabel(cx, Tr("Folder:"), 0));
    row->Child(
        DlgUnderlineInput(cx, GStrL("files-folder"), &d->folder, kToolDlgTextFontPx, ThemeEdgeColor(), false, d->tabs)
            ->Flex1()
            ->MinW(0));
    row->Child(DlgGhostButton(cx, GStrL("files-browse"), Tr("Browse..."), gp::ListenTo(gFilesView, &FilesView::Browse),
                              d->tabs));
    col->Child(DlgSection(cx)->Child(row));

    row = DlgFieldRow(cx);
    auto check = [&](int key, Str label, bool checked, bool disabled = false) {
        row->Child(DlgCheck(cx, fmt("files-check-%d", key), label, checked,
                            gp::ListenTo(gFilesView, &FilesView::Toggle, (intptr_t)key), DlgCheckKind::Checkbox,
                            disabled));
    };
    check(0, Tr("Open tabs only"), d->tabs);
    check(1, Tr("Include subfolders"), d->recursive, d->tabs);
    check(2, Tr("Match case"), d->matchCase);
    check(3, Tr("Regular expression"), d->regex);
    col->Child(DlgSection(cx)->Child(row));

    gp::El* list = VirtualRows(cx, GStrL("file-results"), len(d->search.rows), kDlgListRowDy, kFilesListHeight,
                               d->scrollY, FileResultRow, nullptr)
                       ->W(gp::kFill)
                       ->H(kFilesListHeight)
                       ->Shrink0()
                       ->OnScroll(gp::ListenTo(gFilesView, &FilesView::Scroll));
    col->Child(DlgSection(cx)->Child(DlgListBox(cx, list)));
    Str status = len(d->search.status) ? d->search.status : Tr("Search text in PDF files");
    col->Child(DlgSection(cx)->Child(DlgFieldLabel(cx, status, 0)));
    gp::El* content = DlgToolContent(cx, col, FilesTitle(), kFilesWidth, gp::ListenTo(gFilesView, &FilesView::Close));
    if (d->wantFocus) {
        gp::InputFocus(&d->query, cx->app, cx->win);
        d->wantFocus = cx->win->input != &d->query;
    }
    return content;
}
