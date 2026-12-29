/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "base/Pixmap.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "SumatraDialogs.h"
#include "PdfToolsCommon.h"
#include "FindInFilesCommon.h"
#include "FilterHighlightDraw.h"

struct FileResultsModel : ListBoxModel {
    FileSearch* search = nullptr;
    int ItemsCount() override { return len(search->rows); }
    Str Item(int i) override { return search->rows[i].label; }
};

struct FindFilesWnd : WindowBase {
    MainWindow* win = nullptr;
    FileSearch search;
    Edit* query = nullptr;
    Edit* folder = nullptr;
    Checkbox* tabs = nullptr;
    Checkbox* recursive = nullptr;
    Checkbox* regex = nullptr;
    Checkbox* matchCase = nullptr;
    VirtText* status = nullptr;
    VirtButton* browse = nullptr;
    VirtButton* action = nullptr;
    VirtListBox* list = nullptr;

    bool Create(MainWindow*);
    void OnDestroy(DestroyEvent*);
    void OnLanguageChanged() override { Refresh(); }
    void Refresh();
    void ChangeScope();
    void Browse(VirtMouseEvent*);
    void Run(VirtMouseEvent*);
    void Selected();
    void DrawRow(VirtListBox::DrawItemEvent*);
};

static FindFilesWnd* gFindFiles = nullptr;

void FindFilesWnd::OnDestroy(DestroyEvent*) {
    search.Stop();
    gFindFiles = nullptr;
    ScheduleDelete();
}

void FindFilesWnd::Refresh() {
    status->SetText(search.StatusTemp());
    action->SetText(search.job ? Tr("Stop") : Tr("Search"));
    list->RemeasureItems();
    list->Invalidate();
    DoLayout();
}

void FindFilesWnd::ChangeScope() {
    bool enabled = !tabs->IsChecked();
    folder->SetIsEnabled(enabled);
    browse->SetIsEnabled(enabled);
    recursive->SetIsEnabled(enabled);
}

void FindFilesWnd::Browse(VirtMouseEvent*) {
    Str dir = AskForFolderTemp(hwnd, Tr("Find in Files"), folder->GetTextTemp());
    if (len(dir)) {
        folder->SetText(dir);
    }
}

void FindFilesWnd::Run(VirtMouseEvent*) {
    if (search.job) {
        search.Stop();
        search.SetStatus(TrN("Stopped"));
        return;
    }
    list->SetModel(list->model);
    search.Start(query->GetTextTemp(), folder->GetTextTemp(), tabs->IsChecked(), recursive->IsChecked(),
                 regex->IsChecked(), matchCase->IsChecked());
}

void FindFilesWnd::DrawRow(VirtListBox::DrawItemEvent* ev) {
    const auto& hit = search.rows[ev->itemIndex];
    Gfx* gfx = ev->gfx;
    Rect rc = ev->itemRect;
    DrawDlgListItem(list, gfx, rc, ev->selected, {}, {});
    int pad = DpiScaleByDpi(list->dpi, 8);
    rc.x += pad;
    rc.dx -= pad * 2;
    gfx->PushClip(rc);
    DrawTreeItemFilterHighlight(gfx, rc, hit.label, {}, list->GetColor(kColListBg), list->GetColor(kColListText),
                                list->font, false, hit.boldStart, hit.boldLen);
    gfx->PopClip();
}

void FindFilesWnd::Selected() {
    search.Open(win, list->GetCurrentSelection());
}

bool FindFilesWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    Color muted = ThemeWindowDarkerTextColor();
    SetFont(fontText);
    if (!CreateToolDialog(this, win->hwndFrame, TrD("Find in Files"), fontText, ThemeWindowTextColor(),
                          ThemeWindowControlBackgroundColor())) {
        return false;
    }
    closeOnEsc = closeOnCtrlW = true;
    onDestroy = MkMethod1<FindFilesWnd, DestroyEvent*, &FindFilesWnd::OnDestroy>(this);
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;

    HBox* row = NewDlgFieldRow();
    row->AddChild(NewDlgLabel(TrD("Find:"), fontText, muted, kToolDlgRowDy));
    query = NewDlgEdit(hwnd, DlgUiFont(kToolDlgQueryFontPx), {}, 0);
    row->AddChild(NewDlgUnderlined(query), 1);
    action = NewDlgButton(hwnd, TrD("Search"), fontText, DlgButtonStyle::Filled, true);
    action->onClick = MkMethod1<FindFilesWnd, VirtMouseEvent*, &FindFilesWnd::Run>(this);
    row->AddChild(action);
    col->AddChild(NewDlgSection(row));

    row = NewDlgFieldRow();
    row->AddChild(NewDlgLabel(TrD("Folder:"), fontText, muted, kToolDlgRowDy));
    folder = NewDlgEdit(hwnd, fontText, FileSearchFolderTemp(win), 0);
    row->AddChild(NewDlgUnderlined(folder), 1);
    browse = NewDlgButton(hwnd, TrD("Browse..."), fontText, DlgButtonStyle::Ghost, false);
    browse->onClick = MkMethod1<FindFilesWnd, VirtMouseEvent*, &FindFilesWnd::Browse>(this);
    row->AddChild(browse);
    col->AddChild(NewDlgSection(row));

    row = NewDlgRow();
    tabs = NewDlgCheckbox(hwnd, TrD("Open tabs only"), fontText, false);
    tabs->onStateChanged = MkMethod0<FindFilesWnd, &FindFilesWnd::ChangeScope>(this);
    recursive = NewDlgCheckbox(hwnd, TrD("Include subfolders"), fontText, true);
    matchCase = NewDlgCheckbox(hwnd, TrD("Match case"), fontText, false);
    regex = NewDlgCheckbox(hwnd, TrD("Regular expression"), fontText, false);
    row->AddChild(tabs);
    row->AddChild(recursive);
    row->AddChild(matchCase);
    row->AddChild(regex);
    col->AddChild(NewDlgSection(row));

    auto* model = new FileResultsModel();
    model->search = &search;
    list = NewDlgList(GetDpi(), fontText);
    list->idealSizeLines = 14;
    list->onDrawItem = MkMethod1<FindFilesWnd, VirtListBox::DrawItemEvent*, &FindFilesWnd::DrawRow>(this);
    list->onSelectionChanged = MkMethod0<FindFilesWnd, &FindFilesWnd::Selected>(this);
    list->SetModel(model);
    col->AddChild(NewDlgSection(NewDlgListBox(list)), 1);
    status = NewDlgLabel(search.StatusTemp(), fontText, muted, kToolDlgRowDy);
    col->AddChild(NewDlgSection(status));
    layout = col;
    search.updated = MkMethod0<FindFilesWnd, &FindFilesWnd::Refresh>(this);
    SizeToLayout(this, layout, DpiScale(680), 0, win->hwndFrame);
    UpdateTheme();
    SetIsVisible(true);
    EditSetFocus(query);
    return true;
}

FileSearch* FileSearchForTest(MainWindow** owner) {
    if (!gFindFiles) {
        return nullptr;
    }
    *owner = gFindFiles->win;
    return &gFindFiles->search;
}

void ShowFindInFiles(MainWindow* win) {
    if (gFindFiles) {
        HwndSetFocus(gFindFiles->hwnd);
        EditSetFocus(gFindFiles->query);
        return;
    }
    auto* wnd = new FindFilesWnd();
    if (!wnd->Create(win)) {
        delete wnd;
        return;
    }
    gFindFiles = wnd;
}
