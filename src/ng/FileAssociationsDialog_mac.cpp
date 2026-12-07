/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's FileAssociationsWnd (SettingsDialog.cpp) lists the extensions
// whose default app is not SumatraPDF, each a button that opens Windows' own
// picker. macOS lets the app register itself, so here each type is a
// checkbox and "Make Default" sets the checked ones through Launch Services.

#include "gui/GpuiBridge.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "SumatraDialogs.h"
#include "FileAssociations.h"

#include "SumatraLog.h"

struct FileAssocType {
    const char* ext;
    // documents start checked; images and rtf have other good viewers
    bool document;
};

// keep in sync with docTypes in cmd/helper/ng-mac-bundle.ts
static const FileAssocType kFileAssocTypes[] = {
    {"pdf", true},   {"epub", true},  {"mobi", true},  {"azw", true},   {"azw3", true},  {"fb2", true},  {"fb2z", true},
    {"pdb", true},   {"prc", true},   {"cbz", true},   {"cbr", true},   {"cb7", true},   {"cbt", true},  {"djvu", true},
    {"djv", true},   {"xps", true},   {"oxps", true},  {"chm", true},   {"ps", true},    {"eps", true},  {"rtf", false},
    {"png", false},  {"jpg", false},  {"jpeg", false}, {"tif", false},  {"tiff", false}, {"gif", false}, {"bmp", false},
    {"webp", false}, {"avif", false}, {"heic", false}, {"heif", false}, {"jxl", false},
};
constexpr int kFileAssocCount = (int)dimof(kFileAssocTypes);

struct FileAssocDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    // waiting for Launch Services
    bool busy = false;
    bool isDefault[kFileAssocCount] = {};
    bool checked[kFileAssocCount] = {};
};

static FileAssocDlg gFileAssoc;

constexpr float kFileAssocCellDx = 76;
constexpr float kFileAssocDlgDx = 420;

struct FileAssocView {
    static void OnOk(FileAssocView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(FileAssocView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnToggle(FileAssocView* self, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx);
    static void OnAll(FileAssocView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

static gp::Entity<FileAssocView> gFileAssocView;
static ToolWindow* gFileAssocTw = nullptr;

bool IsFileAssociationsDialogVisible() {
    return gFileAssoc.visible && !gFileAssocTw;
}

void CloseFileAssociationsDialog() {
    if (!gFileAssoc.visible) {
        return;
    }
    gFileAssoc.visible = false;
    DlgWindowClose(&gFileAssocTw);
    AppShellInvalidate(gFileAssoc.win);
}

static Str FileAssocDlgTitle() {
    return Tr("File Associations");
}

static void RefreshDefaults() {
    for (int i = 0; i < kFileAssocCount; i++) {
        bool was = gFileAssoc.isDefault[i];
        gFileAssoc.isDefault[i] = IsDefaultAppForExt(Str(kFileAssocTypes[i].ext));
        if (gFileAssoc.isDefault[i] && !was) {
            gFileAssoc.checked[i] = false;
        }
    }
}

static int CountPending() {
    int n = 0;
    for (int i = 0; i < kFileAssocCount; i++) {
        if (!gFileAssoc.isDefault[i] && gFileAssoc.checked[i]) {
            n++;
        }
    }
    return n;
}

void ShowFileAssociationsDialog(MainWindow* win) {
    if (!CanConfigureFileAssociations() || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    CloseFileAssociationsDialog();
    gFileAssoc.win = win;
    gFileAssoc.busy = false;
    for (int i = 0; i < kFileAssocCount; i++) {
        gFileAssoc.isDefault[i] = IsDefaultAppForExt(Str(kFileAssocTypes[i].ext));
        gFileAssoc.checked[i] = !gFileAssoc.isDefault[i] && kFileAssocTypes[i].document;
    }
    gFileAssoc.visible = true;
    DialogsTrackFrameDialog(
        IsFileAssociationsDialogVisible, [] { return gFileAssoc.win; }, CloseFileAssociationsDialog);
    DlgWindowSpec spec;
    spec.name = "fileassociations";
    spec.title = FileAssocDlgTitle;
    spec.modal = true;
    spec.build = FileAssociationsDialogBuild;
    spec.close = CloseFileAssociationsDialog;
    spec.clientDx = kFileAssocDlgDx;
    gFileAssocTw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

static void OnSetDefaultDone() {
    gFileAssoc.busy = false;
    if (!gFileAssoc.visible) {
        return;
    }
    RefreshDefaults();
    AppShellInvalidate(gFileAssoc.win);
    if (gFileAssocTw) {
        ToolWindowInvalidate(gFileAssocTw);
    }
}

void FileAssociationsOk() {
    if (gFileAssoc.busy || !gFileAssoc.visible) {
        return;
    }
    StrVec exts;
    for (int i = 0; i < kFileAssocCount; i++) {
        if (!gFileAssoc.isDefault[i] && gFileAssoc.checked[i]) {
            exts.Append(Str(kFileAssocTypes[i].ext));
        }
    }
    if (len(exts) == 0) {
        return;
    }
    logf("FileAssociations: making SumatraPDF the default for %d types\n", len(exts));
    gFileAssoc.busy = true;
    SetDefaultAppForExts(exts, MkFunc0Void(OnSetDefaultDone));
}

void FileAssocView::OnOk(FileAssocView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FileAssociationsOk();
    gp::Notify(cx);
}

void FileAssocView::OnCancel(FileAssocView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseFileAssociationsDialog();
    gp::Notify(cx);
}

void FileAssocView::OnToggle(FileAssocView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    if (idx >= 0 && idx < kFileAssocCount && !gFileAssoc.isDefault[idx]) {
        gFileAssoc.checked[idx] = !gFileAssoc.checked[idx];
    }
    gp::Notify(cx);
}

// checks all, or unchecks all when all are checked
void FileAssocView::OnAll(FileAssocView*, gp::Ctx* cx, const gp::ClickEvent*) {
    bool all = true;
    for (int i = 0; i < kFileAssocCount; i++) {
        all &= gFileAssoc.isDefault[i] || gFileAssoc.checked[i];
    }
    for (int i = 0; i < kFileAssocCount; i++) {
        if (!gFileAssoc.isDefault[i]) {
            gFileAssoc.checked[i] = !all;
        }
    }
    gp::Notify(cx);
}

gp::El* FileAssociationsDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gFileAssoc.visible || gFileAssoc.win != win) {
        return nullptr;
    }
    if (gFileAssocTw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gFileAssocView.IsValid()) {
        gFileAssocView = gp::EntityNewState<FileAssocView>(cx->app);
    }
    gp::Listener onOk = gp::ListenTo(gFileAssocView, &FileAssocView::OnOk);
    gp::Listener onCancel = gp::ListenTo(gFileAssocView, &FileAssocView::OnCancel);
    DlgSetDefault(cx, onOk);

    int nPending = CountPending();
    bool anyLeft = false;
    for (int i = 0; i < kFileAssocCount; i++) {
        anyLeft |= !gFileAssoc.isDefault[i];
    }

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    Str caption = anyLeft ? Tr("Make SumatraPDF default app for:")
                          : Tr("SumatraPDF is already the default for its registered file types.");
    col->Child(DlgCaption(cx, caption));

    // explicit rows: the dialog is as wide as its content, so a wrapping row would not wrap
    constexpr int kPerRow = 5;
    gp::El* grid = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Gap(4);
    gp::El* row = nullptr;
    for (int i = 0; i < kFileAssocCount; i++) {
        if (i % kPerRow == 0) {
            row = gp::Div(cx->a)->FlexRow()->W(gp::kFill);
            grid->Child(row);
        }
        bool def = gFileAssoc.isDefault[i];
        Str ext = Str(kFileAssocTypes[i].ext);
        gp::El* check = DlgCheck(cx, fmt("fileassoc-%s", ext), fmt(".%s", ext), def || gFileAssoc.checked[i],
                                 gp::ListenTo(gFileAssocView, &FileAssocView::OnToggle, (intptr_t)i),
                                 DlgCheckKind::Checkbox, def || gFileAssoc.busy);
        row->Child(gp::Div(cx->a)->W(kFileAssocCellDx)->Shrink0()->Child(check));
    }
    gp::El* section = DlgSection(cx);
    section->Child(grid);
    col->Child(section);

    gp::El* all = DlgGhostButton(cx, GStrL("fileassoc-all"), Tr("Select all"),
                                 gp::ListenTo(gFileAssocView, &FileAssocView::OnAll), !anyLeft || gFileAssoc.busy);
    col->Child(DlgFooter(cx, Tr("Make Default"), onOk, onCancel, all, nPending == 0 || gFileAssoc.busy));
    return DlgToolContent(cx, col, FileAssocDlgTitle(), kFileAssocDlgDx, onCancel);
}
