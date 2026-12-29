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
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "DarkMode.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

//   Search
//   ---------------------------------------------- hairline
//   English
//   Deutsch                       languages, the current one selected
//                                    [Cancel] [OK]
constexpr int kLangDlgDx = 320;
constexpr int kLangListLines = 16;
enum class LanguagePurpose {
    Interface,
    Ocr,
    OcrEngine,
};

struct ChangeLanguageWnd : WindowBase {
    void OnLanguageChanged() override { Edit_SetCueBannerTextFocused(editSearch->hwnd, CWStrTemp(Tr("Search")), TRUE); }
    ~ChangeLanguageWnd() override = default;

    MainWindow* win = nullptr;
    Edit* editSearch = nullptr;
    VirtListBox* listBox = nullptr;
    ListBoxModelStrings* model = nullptr; // owned by listBox
    VirtButton* btnCancel = nullptr;
    VirtButton* btnOk = nullptr;
    Vec<int> langIdxByListIdx;
    LanguagePurpose purpose = LanguagePurpose::Interface;
    StrVec ocrCodes;
    StrVec ocrLabels;

    bool Create(MainWindow* win);
    void OnKeyDown(KeyEvent* ev);

    void FilterList();
    void OnCancel(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
    void OnSetup(VirtMouseEvent* ev);
    void OnListDoubleClick(Point);
};

static ChangeLanguageWnd* gChangeLanguageWnd = nullptr;

static void ClearChangeLanguageWnd() {
    gChangeLanguageWnd = nullptr;
}

// Rebuild the list from the search box; keep the current UI language selected
// when it still matches the filter.
void ChangeLanguageWnd::FilterList() {
    if (!listBox || !model) {
        return;
    }
    TempStr filter = editSearch ? editSearch->GetTextTemp() : Str{};
    model->strings.Reset();
    VecReset(langIdxByListIdx);
    int itemToSelect = 0;
    bool ocr = purpose != LanguagePurpose::Interface;
    Str current = trans::GetCurrentLangCode();
    if (ocr) {
        current = purpose == LanguagePurpose::OcrEngine ? SelectedOcrEngine() : DefaultOcrLanguage();
    }
    int count = ocr ? len(ocrCodes) : trans::GetLangsCount();
    for (int i = 0; i < count; i++) {
        Str name = ocr ? ocrLabels[i] : trans::GetLangNameByIdx(i);
        if (len(filter) && !str::ContainsI(name, filter)) {
            continue;
        }
        model->strings.Append(name);
        Str code = ocr ? ocrCodes[i] : trans::GetLangCodeByIdx(i);
        if (str::EqI(code, current)) {
            itemToSelect = len(langIdxByListIdx);
        }
        VecAppend(langIdxByListIdx, i);
    }
    listBox->SetModel(model);
    if (len(langIdxByListIdx) > 0) {
        listBox->SetCurrentSelection(itemToSelect);
    }
}

void ChangeLanguageWnd::OnCancel(VirtMouseEvent*) {
    ScheduleDelete();
}

void ChangeLanguageWnd::OnSetup(VirtMouseEvent*) {
    auto* owner = win;
    ScheduleDelete();
    ShowOcrLanguageSetup(owner, {});
}

void ChangeLanguageWnd::OnListDoubleClick(Point) {
    OnOk();
}

void ChangeLanguageWnd::OnOk(VirtMouseEvent*) {
    int idx = listBox ? listBox->GetCurrentSelection() : -1;
    if (idx >= 0 && idx < len(langIdxByListIdx)) {
        int langIdx = langIdxByListIdx[idx];
        if (purpose == LanguagePurpose::OcrEngine) {
            SetOcrEngine(ocrCodes[langIdx]);
        } else if (purpose == LanguagePurpose::Ocr) {
            SetDefaultOcrLanguage(ocrCodes[langIdx]);
        } else {
            SetCurrentLanguageAndRefreshUI(trans::GetLangCodeByIdx(langIdx));
        }
    }
    ScheduleDelete();
}

void ChangeLanguageWnd::OnKeyDown(KeyEvent* ev) {
    // Up/Down from the search box move the list, like the command palette
    bool fromSearch = editSearch && ev->hwnd == editSearch->hwnd;
    if (fromSearch && listBox && (ev->vkey == VK_UP || ev->vkey == VK_DOWN)) {
        int n = listBox->ItemsCount();
        if (n > 0) {
            int sel = listBox->GetCurrentSelection();
            if (ev->vkey == VK_UP) {
                sel = sel <= 0 ? n - 1 : sel - 1;
            } else {
                sel = sel < 0 || sel >= n - 1 ? 0 : sel + 1;
            }
            listBox->SetCurrentSelection(sel);
        }
        ev->didHandle = true;
        return;
    }
}

static void OnClose(WindowBase::CloseEvent* /*ev*/) {
    if (gChangeLanguageWnd) {
        gChangeLanguageWnd->OnCancel();
    }
}

static void OnDestroy(WindowBase::DestroyEvent* /*ev*/) {
    if (gChangeLanguageWnd) {
        gChangeLanguageWnd->ScheduleDelete();
    }
}

bool ChangeLanguageWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    SetFont(fontText);
    bool isRtl = IsUIRtl();
    DlgText title = TrD("Change Language");
    if (purpose == LanguagePurpose::OcrEngine) {
        title = TrD("Choose OCR Engine");
    } else if (purpose == LanguagePurpose::Ocr) {
        title = TrD("Choose OCR Language");
    }
    if (!CreateToolDialog(this, win ? win->hwndFrame : nullptr, title, fontText, colTxt, colBg)) {
        return false;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;

    // the search, in the larger font, as the palette has it
    {
        Edit::CreateArgs args;
        args.parent = hwnd;
        args.font = DlgUiFont(kToolDlgQueryFontPx);
        args.withBorder = false;
        args.isRtl = isRtl;
        editSearch = new Edit();
        editSearch->SetColors(colTxt, colBg);
        editSearch->Create(args);
        // the hint stays while the empty field has the focus, as it always does here
        Edit_SetCueBannerTextFocused(editSearch->hwnd, CWStrTemp(Tr("Search")), TRUE);
        editSearch->onTextChanged = MkMethod0<ChangeLanguageWnd, &ChangeLanguageWnd::FilterList>(this);
        HBox* row = NewDlgRow();
        row->AddChild(new Spacer(0, DpiScale(kToolDlgLineDy)));
        row->AddChild(editSearch, 1);
        vbox->AddChild(new Padding(row, DpiScaledInsets(0, kToolDlgPadDx)));
    }
    vbox->AddChild(new VirtLine());

    listBox = NewDlgList(GetDpi(), fontText);
    listBox->idealSizeLines = kLangListLines;
    model = new ListBoxModelStrings();
    listBox->onDoubleClick = MkMethod1<ChangeLanguageWnd, Point, &ChangeLanguageWnd::OnListDoubleClick>(this);
    vbox->AddChild(NewDlgListBox(listBox));
    FilterList();

    btnCancel = NewDlgButton(hwnd, TrD("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<ChangeLanguageWnd, VirtMouseEvent*, &ChangeLanguageWnd::OnCancel>(this);
    btnOk = NewDlgButton(hwnd, TrD("OK"), fontText, DlgButtonStyle::Filled, true);
    btnOk->onClick = MkMethod1<ChangeLanguageWnd, VirtMouseEvent*, &ChangeLanguageWnd::OnOk>(this);
    VirtButton* setup = nullptr;
    if (purpose == LanguagePurpose::Ocr) {
        setup = NewDlgButton(hwnd, TrD("Language setup..."), fontText, DlgButtonStyle::Outline, false);
        setup->onClick = MkMethod1<ChangeLanguageWnd, VirtMouseEvent*, &ChangeLanguageWnd::OnSetup>(this);
    }
    vbox->AddChild(NewDlgFooter(btnCancel, btnOk, setup));
    layout = vbox;

    SizeToLayout(this, layout, DpiScale(kLangDlgDx), 0, win ? win->hwndFrame : nullptr);
    UpdateTheme();

    SetIsVisible(true);
    EditSetFocus(editSearch);
    return true;
}

static void ShowLanguageDialog(MainWindow* win, LanguagePurpose purpose) {
    if (gChangeLanguageWnd) {
        HwndSetFocus(gChangeLanguageWnd->hwnd);
        return;
    }
    auto* wnd = new ChangeLanguageWnd();
    wnd->purpose = purpose;
    if (purpose == LanguagePurpose::OcrEngine) {
        ListOcrEngines(wnd->ocrCodes, wnd->ocrLabels);
    } else if (purpose == LanguagePurpose::Ocr) {
        ListOcrLanguages(wnd->ocrCodes, wnd->ocrLabels);
        if (wnd->ocrCodes.IsEmpty()) {
            delete wnd;
            ShowOcrLanguageSetup(win, {});
            return;
        }
    }
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(ClearChangeLanguageWnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->onKeyDown = MkMethod1<ChangeLanguageWnd, KeyEvent*, &ChangeLanguageWnd::OnKeyDown>(wnd);
    wnd->SetFont(GetAppFont());
    bool ok = wnd->Create(win);
    if (!ok) {
        delete wnd;
        return;
    }
    gChangeLanguageWnd = wnd;
    RunModalWindow(wnd->hwnd, win ? win->hwndFrame : nullptr);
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

void ShowOcrLanguageSetup(MainWindow*, Str language) {
    ShowTextInWindow(TrN("OCR Language Setup"), OcrLanguageSetupTemp(language));
}
