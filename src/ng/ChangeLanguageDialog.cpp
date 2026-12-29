/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's ChangeLanguageDialog.cpp is a WS_POPUPWINDOW with a search Edit
// and a VirtListBox. Here it is the same column of gpui elements: the search,
// the filtered language list with the current language selected, and
// Cancel / OK.

#include "gui/GpuiBridge.h"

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
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "SumatraDialogs.h"
#include "TextViewWnd.h"
#include "shared/PdfToolsCommon.h"

#include "SumatraLog.h"

static constexpr float kLangDlgDx = 320;
static constexpr int kLangListLines = 16;
enum class LanguagePurpose {
    Interface,
    Ocr,
    OcrEngine,
};

struct ChangeLanguageDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    int sel = -1;
    Vec<int> langIdxByListIdx;
    LanguagePurpose purpose = LanguagePurpose::Interface;
    StrVec ocrCodes;
    StrVec ocrLabels;
    gpui::InputState* editSearch = nullptr;
    bool wantFocus = false;
    float scrollY = 0;
};

static ChangeLanguageDlg gChangeLanguage;

struct ChangeLanguageView {
    static void OnOk(ChangeLanguageView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(ChangeLanguageView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSetup(ChangeLanguageView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnInput(ChangeLanguageView* self, gp::Ctx* cx, const gp::InputEvent* ev);
    static void OnRowClick(ChangeLanguageView* self, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx);
    static void OnScroll(ChangeLanguageView* self, gp::Ctx* cx, const gp::ScrollEvent* ev);
};

static gp::Entity<ChangeLanguageView> gChangeLanguageView;

// orig's modal window, where the platform can have one (DlgWindowOpen); null: a
// dialog in the frame
static ToolWindow* gChangeLanguageTw = nullptr;

// the dialog in the frame; a window of its own is not the frame's business
bool IsChangeLanguageDialogVisible() {
    return gChangeLanguage.visible && !gChangeLanguageTw;
}

void CloseChangeLanguageDialog() {
    if (!gChangeLanguage.visible) {
        return;
    }
    gChangeLanguage.visible = false;
    DlgWindowClose(&gChangeLanguageTw);
    MainWindow* win = gChangeLanguage.win;
    if (win && win->gpuiWin && gChangeLanguage.editSearch) {
        InputBlurWhereFocused(gChangeLanguage.editSearch, win->gpuiWin);
    }
    delete gChangeLanguage.editSearch;
    gChangeLanguage.editSearch = nullptr;
    VecReset(gChangeLanguage.langIdxByListIdx);
    gChangeLanguage.ocrCodes.Reset();
    gChangeLanguage.ocrLabels.Reset();
    AppShellInvalidate(win);
}

// what orig's ListBox does when its selection changes
static void ScrollSelIntoView() {
    int n = len(gChangeLanguage.langIdxByListIdx);
    float viewDy = kLangListLines * kDlgListRowDy;
    gChangeLanguage.scrollY = DialogScrollToRow(gChangeLanguage.scrollY, gChangeLanguage.sel, n, kDlgListRowDy, viewDy);
}

// orig's ChangeLanguageWnd::FilterList: rebuild from the search box, keeping
// the current UI language selected while it still matches
static void FilterList() {
    TempStr filter;
    if (gChangeLanguage.editSearch) {
        filter = str::DupTemp(FromGpui(gp::InputValue(gChangeLanguage.editSearch)));
    }
    VecReset(gChangeLanguage.langIdxByListIdx);
    int itemToSelect = 0;
    const auto& dlg = gChangeLanguage;
    bool ocr = dlg.purpose != LanguagePurpose::Interface;
    Str current = trans::GetCurrentLangCode();
    if (ocr) {
        current = dlg.purpose == LanguagePurpose::OcrEngine ? SelectedOcrEngine() : DefaultOcrLanguage();
    }
    int count = ocr ? len(dlg.ocrCodes) : trans::GetLangsCount();
    for (int i = 0; i < count; i++) {
        Str name = ocr ? dlg.ocrLabels[i] : trans::GetLangNameByIdx(i);
        if (len(filter) > 0 && !str::ContainsI(name, filter)) {
            continue;
        }
        Str code = ocr ? dlg.ocrCodes[i] : trans::GetLangCodeByIdx(i);
        if (str::EqI(code, current)) {
            itemToSelect = len(gChangeLanguage.langIdxByListIdx);
        }
        VecAppend(gChangeLanguage.langIdxByListIdx, i);
    }
    gChangeLanguage.sel = len(gChangeLanguage.langIdxByListIdx) > 0 ? itemToSelect : -1;
    gChangeLanguage.scrollY = 0;
    ScrollSelIntoView();
}

static Str ChangeLanguageDlgTitle() {
    if (gChangeLanguage.purpose == LanguagePurpose::OcrEngine) {
        return Tr("Choose OCR Engine");
    }
    if (gChangeLanguage.purpose == LanguagePurpose::Ocr) {
        return Tr("Choose OCR Language");
    }
    return Tr("Change Language");
}

// Up / Down from the search box move the list
static bool ChangeLanguageDlgOnArrow(int dir, bool editFocused) {
    return editFocused && ChangeLanguageMoveSelection(dir);
}

void RefreshLanguagePickerHint() {
    auto* edit = gChangeLanguage.editSearch;
    if (edit) gp::InputSetPlaceholder(edit, ToGpui(Tr("Search")));
}

static void ShowLanguageDialog(MainWindow* win, LanguagePurpose purpose) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    CloseChangeLanguageDialog();
    gChangeLanguage.purpose = purpose;
    if (purpose == LanguagePurpose::OcrEngine) {
        ListOcrEngines(gChangeLanguage.ocrCodes, gChangeLanguage.ocrLabels);
    } else if (purpose == LanguagePurpose::Ocr) {
        ListOcrLanguages(gChangeLanguage.ocrCodes, gChangeLanguage.ocrLabels);
        if (gChangeLanguage.ocrCodes.IsEmpty()) {
            ShowOcrLanguageSetup(win, {});
            return;
        }
    }
    gChangeLanguage.win = win;
    auto* s = new gp::InputState();
    s->focus = gp::FocusHandleNew(win->gpuiWin ? win->gpuiWin->app : nullptr);
    gChangeLanguage.editSearch = s;
    RefreshLanguagePickerHint();
    FilterList();
    gChangeLanguage.visible = true;
    DialogsTrackFrameDialog(
        IsChangeLanguageDialogVisible, [] { return gChangeLanguage.win; }, CloseChangeLanguageDialog);
    DlgWindowSpec spec;
    spec.name = "changelanguage";
    if (purpose == LanguagePurpose::OcrEngine) {
        spec.name = "ocrengine";
    } else if (purpose == LanguagePurpose::Ocr) {
        spec.name = "ocrlanguage";
    }
    spec.title = ChangeLanguageDlgTitle;
    spec.modal = true;
    spec.build = ChangeLanguageDialogBuild;
    spec.close = CloseChangeLanguageDialog;
    spec.onArrow = ChangeLanguageDlgOnArrow;
    spec.clientDx = kLangDlgDx;
    gChangeLanguageTw = DlgWindowOpen(spec, win);
    // the window's rows are not the frame dialog's
    ScrollSelIntoView();
    gChangeLanguage.wantFocus = true;
    AppShellInvalidate(win);
}

void ShowChangeLanguageDialog(MainWindow* win) {
    ShowLanguageDialog(win, LanguagePurpose::Interface);
}

void ShowOcrLanguageDialog(MainWindow* win) {
    ShowLanguageDialog(win, LanguagePurpose::Ocr);
}

void ShowOcrEngineDialog(MainWindow* win) {
    ShowLanguageDialog(win, LanguagePurpose::OcrEngine);
}

void ShowOcrLanguageSetup(MainWindow* win, Str language) {
    if (!OS_WASM) {
        ShowTextInWindow(win, TrN("OCR Language Setup"), OcrLanguageSetupTemp(language));
    }
}

// orig's ChangeLanguageWnd::OnOk
void ChangeLanguageOk() {
    int idx = gChangeLanguage.sel;
    auto purpose = gChangeLanguage.purpose;
    bool ocr = purpose != LanguagePurpose::Interface;
    TempStr code;
    if (idx >= 0 && idx < len(gChangeLanguage.langIdxByListIdx)) {
        int langIdx = gChangeLanguage.langIdxByListIdx[idx];
        code = ocr ? str::DupTemp(gChangeLanguage.ocrCodes[langIdx]) : trans::GetLangCodeByIdx(langIdx);
    }
    CloseChangeLanguageDialog();
    if (len(code) == 0) {
        return;
    }
    if (purpose == LanguagePurpose::OcrEngine) {
        SetOcrEngine(code);
        return;
    }
    if (ocr) {
        SetDefaultOcrLanguage(code);
        return;
    }
    logf("ChangeLanguageDialog: language '%s'\n", code);
    SetCurrentLanguageAndRefreshUI(code);
}

// orig's OnKeyDown: Up / Down from the search box move the list (wrapping)
bool ChangeLanguageMoveSelection(int dir) {
    if (!gChangeLanguage.visible) {
        return false;
    }
    int n = len(gChangeLanguage.langIdxByListIdx);
    if (n == 0) {
        return false;
    }
    int sel = gChangeLanguage.sel;
    if (dir < 0) {
        sel = sel <= 0 ? n - 1 : sel - 1;
    } else {
        sel = (sel < 0 || sel >= n - 1) ? 0 : sel + 1;
    }
    gChangeLanguage.sel = sel;
    ScrollSelIntoView();
    AppShellInvalidate(gChangeLanguage.win);
    return true;
}

void ChangeLanguageView::OnOk(ChangeLanguageView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ChangeLanguageOk();
    gp::Notify(cx);
}

void ChangeLanguageView::OnCancel(ChangeLanguageView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseChangeLanguageDialog();
    gp::Notify(cx);
}

void ChangeLanguageView::OnSetup(ChangeLanguageView*, gp::Ctx* cx, const gp::ClickEvent*) {
    auto* win = gChangeLanguage.win;
    CloseChangeLanguageDialog();
    ShowOcrLanguageSetup(win, {});
    gp::Notify(cx);
}

void ChangeLanguageView::OnInput(ChangeLanguageView*, gp::Ctx* cx, const gp::InputEvent* ev) {
    if (ev->kind == gp::InputEventKind::PressEnter) {
        ChangeLanguageOk();
        gp::Notify(cx);
        return;
    }
    if (ev->kind != gp::InputEventKind::Change) {
        return;
    }
    FilterList();
    gp::Notify(cx);
}

void ChangeLanguageView::OnRowClick(ChangeLanguageView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    gChangeLanguage.sel = (int)idx;
    if (ev->clickCount >= 2) {
        ChangeLanguageOk();
    }
    gp::Notify(cx);
}

void ChangeLanguageView::OnScroll(ChangeLanguageView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    gChangeLanguage.scrollY = ev->offsetY;
    gp::Notify(cx);
    AppShellInvalidate(gChangeLanguage.win);
}

// orig's layout: the search, the languages, Cancel / OK
gp::El* ChangeLanguageDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gChangeLanguage.visible || gChangeLanguage.win != win) {
        return nullptr;
    }
    if (gChangeLanguageTw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gChangeLanguageView.IsValid()) {
        gChangeLanguageView = gp::EntityNewState<ChangeLanguageView>(cx->app);
    }
    gChangeLanguage.editSearch->onChange = gp::ListenTo(gChangeLanguageView, &ChangeLanguageView::OnInput);
    gp::Listener onOk = gp::ListenTo(gChangeLanguageView, &ChangeLanguageView::OnOk);
    gp::Listener onCancel = gp::ListenTo(gChangeLanguageView, &ChangeLanguageView::OnCancel);
    DlgSetDefault(cx, onOk);

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(DlgLine(cx, {}, 0, StrL("language-search"), gChangeLanguage.editSearch, DlgField::Plain));
    col->Child(DlgHairline(cx));
    gp::El* list = gp::Div(cx->a)
                       ->Id(GStrL("language-list"))
                       ->Role(gp::AccessibilityRole::List)
                       ->FlexCol()
                       ->W(gp::kFill)
                       ->H(kLangListLines * kDlgListRowDy)
                       ->Shrink0()
                       ->ScrollY(gChangeLanguage.scrollY)
                       ->ScrollFromPath()
                       ->OnScroll(gp::ListenTo(gChangeLanguageView, &ChangeLanguageView::OnScroll));
    for (int i = 0; i < len(gChangeLanguage.langIdxByListIdx); i++) {
        int index = gChangeLanguage.langIdxByListIdx[i];
        Str name = gChangeLanguage.purpose == LanguagePurpose::Interface ? trans::GetLangNameByIdx(index)
                                                                         : gChangeLanguage.ocrLabels[index];
        bool selected = i == gChangeLanguage.sel;
        auto* row = DlgListRow(cx, fmt("language-row-%d", i), name, selected,
                               gp::ListenTo(gChangeLanguageView, &ChangeLanguageView::OnRowClick, (intptr_t)i));
        list->Child(
            row->Role(gp::AccessibilityRole::ListItem)->AriaLabel(GpuiDup(cx->a, name))->AriaSelected(selected));
    }
    col->Child(DlgListBox(cx, list));
    gp::El* setup = nullptr;
    if (gChangeLanguage.purpose == LanguagePurpose::Ocr) {
        setup = DlgGhostButton(cx, GStrL("ocr-language-setup"), Tr("Language setup..."),
                               gp::ListenTo(gChangeLanguageView, &ChangeLanguageView::OnSetup));
    }
    col->Child(DlgFooter(cx, Tr("OK"), onOk, onCancel, setup));
    gp::El* content = DlgToolContent(cx, col, ChangeLanguageDlgTitle(), kLangDlgDx, onCancel);

    if (gChangeLanguage.wantFocus) {
        gp::InputFocus(gChangeLanguage.editSearch, cx->app, cx->win);
        gChangeLanguage.wantFocus = cx->win->input != gChangeLanguage.editSearch;
    }
    return content;
}
