/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/win/WinGui.h"

#include "Theme.h"
#include "Translations.h"
#include "DarkMode.h"
#include "SumatraConfig.h"
#include "base/Win.h"
#include "Settings.h"
#include "EngineBase.h"
#include "SumatraPDF.h"

struct TextViewWnd : WindowBase {
    Edit* edit = nullptr;
    PlatformFont* monoFont = nullptr;
    HWND* hwndPtr = nullptr;
    Checkbox* optionCheck = nullptr;
    void (*onOptionChanged)(bool checked) = nullptr;

    bool Create(Str titleKey, Str text, const TextWindowOption* option);
    void OnLanguageChanged() override { HwndSetRtl(edit->hwnd, false); }
    void UpdateTheme() override;
    void ApplyDarkMode() override;
    static Str FormatTextForEdit(Str text);
};

void TextViewWnd::ApplyDarkMode() {
    DarkModeApplyToWindowAndEraseBg(hwnd);
}

void TextViewWnd::UpdateTheme() {
    WindowBase::UpdateTheme();
    ReapplyEditFont(edit, monoFont);
}

// Returns a temp-arena string: ToStr() would be a view into the local Builder
// and dangle as soon as this function returns (crash in HwndSetText/CWStrTemp).
Str TextViewWnd::FormatTextForEdit(Str text) {
    str::Builder crlfText;
    for (int i = 0; i < text.len; i++) {
        char c = text.s[i];
        if (c == '\n' && (i == 0 || text.s[i - 1] != '\r')) {
            crlfText.AppendChar('\r');
        }
        crlfText.AppendChar(c);
    }
    return ToStrTemp(crlfText);
}

static void OnTextViewOptionChanged(TextViewWnd* w) {
    if (w->onOptionChanged) {
        w->onOptionChanged(w->optionCheck->GetState() == Checkbox::State::Checked);
    }
}

bool TextViewWnd::Create(Str titleKey, Str text, const TextWindowOption* option) {
    {
        CreateCustomArgs args;
        translationKey = titleKey;
        args.title = Tr(titleKey);
        args.visible = false;
        args.style = WS_OVERLAPPEDWINDOW;
        args.isRtl = IsUIRtl();
        CreateCustom(args);
    }
    if (!hwnd) {
        return false;
    }
    // the text isn't in the UI language, so it doesn't follow its direction
    HwndSetRtl(hwnd, IsUIRtl());

    Edit::CreateArgs args;
    args.parent = hwnd;
    args.isMultiLine = true;
    args.withBorder = true;
    edit = new Edit();
    edit->Create(args);
    SendMessageW(edit->hwnd, EM_SETREADONLY, TRUE, 0);
    SendMessageW(edit->hwnd, EM_SETLIMITTEXT, 0, 0);

    HDC hdc = GetDC(hwnd);
    monoFont = HdcCreateSimpleFont(hdc, StrL("Consolas"), 14);
    ReleaseDC(hwnd, hdc);
    if (monoFont) {
        edit->SetFont(monoFont);
    }

    // set tab stop to 4 spaces (16 dialog units; default is 32 = 8 spaces)
    DWORD tabStop = 16;
    SendMessageW(edit->hwnd, EM_SETTABSTOPS, 1, (LPARAM)&tabStop);

    edit->SetText(FormatTextForEdit(text));
    SendMessageW(edit->hwnd, EM_SETSEL, 0, 0);
    layout = edit;
    if (option) {
        // the text takes the space, the checkbox row sits under it
        auto* vbox = new VBox();
        vbox->alignCross = CrossAxisAlign::Stretch;
        vbox->AddChild(edit, 1);
        Checkbox::CreateArgs cbArgs;
        cbArgs.parent = hwnd;
        cbArgs.text = Tr(option->labelKey);
        cbArgs.font = GetDefaultGuiFont();
        cbArgs.isRtl = IsUIRtl();
        cbArgs.initialState = option->checked ? Checkbox::State::Checked : Checkbox::State::Unchecked;
        optionCheck = new Checkbox();
        optionCheck->translationKey = option->labelKey;
        optionCheck->Create(cbArgs);
        optionCheck->SetColors(ThemeWindowTextColor(), ThemeWindowControlBackgroundColor());
        optionCheck->onStateChanged = MkFunc0(OnTextViewOptionChanged, this);
        onOptionChanged = option->onChanged;
        vbox->AddChild(new Padding(optionCheck, DpiScaledInsets(6, 8)));
        layout = vbox;
    }

    int winW = DpiScale(800);
    int winH = DpiScale(600);
    SetWindowPos(hwnd, nullptr, 0, 0, winW, winH, SWP_NOMOVE | SWP_NOZORDER);
    DoLayout();
    UpdateTheme();
    SetIsVisible(true);
    return true;
}

// the Show Selected Text window: one, updated by the next Show Selected Text
static TextViewWnd* gSelectedTextWnd = nullptr;

static void TeardownTextViewWnd(TextViewWnd* w) {
    if (!w) {
        return;
    }
    if (w == gSelectedTextWnd) {
        gSelectedTextWnd = nullptr;
    }
    if (w->hwndPtr) {
        *w->hwndPtr = nullptr;
    }
    w->ScheduleDelete();
}

static void OnTextViewClose(WindowBase::CloseEvent* ev) {
    TeardownTextViewWnd((TextViewWnd*)ev->e->self);
}

static void OnTextViewDestroy(WindowBase::DestroyEvent* ev) {
    TeardownTextViewWnd((TextViewWnd*)ev->e->self);
}

HWND ShowTextInWindow(Str titleKey, Str text, HWND* hwndPtr, const TextWindowOption* option) {
    auto* wnd = new TextViewWnd();
    wnd->hwndPtr = hwndPtr;
    wnd->closeOnEsc = true;
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnTextViewClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnTextViewDestroy);
    if (!wnd->Create(titleKey, text, option)) {
        delete wnd;
        return nullptr;
    }
    return wnd->hwnd;
}

struct MainWindow;

void ShowSelectedTextWindow(MainWindow*, Str titleKey, Str text) {
    if (gSelectedTextWnd) {
        // the same window shows selected and recognized text
        gSelectedTextWnd->translationKey = titleKey;
        HwndSetText(gSelectedTextWnd->hwnd, Tr(titleKey));
        gSelectedTextWnd->edit->SetText(TextViewWnd::FormatTextForEdit(text));
        SendMessageW(gSelectedTextWnd->edit->hwnd, EM_SETSEL, 0, 0);
        SendMessageW(gSelectedTextWnd->edit->hwnd, EM_SCROLLCARET, 0, 0);
        HwndToForeground(gSelectedTextWnd->hwnd);
        return;
    }
    HWND hwnd = ShowTextInWindow(titleKey, text);
    gSelectedTextWnd = hwnd ? (TextViewWnd*)WindowBaseFromHwnd(hwnd) : nullptr;
}

TempStr SelectedTextWindowTextTemp() {
    if (!gSelectedTextWnd) {
        return {};
    }
    // the edit has \r\n line ends: give the text as it was shown
    TempStr s = HwndGetTextTemp(gSelectedTextWnd->edit->hwnd);
    return str::ReplaceTemp(s, StrL("\r\n"), StrL("\n"));
}

void ShowTextInWindowDialog(Str titleKey, Str text) {
    auto* wnd = new TextViewWnd();
    wnd->closeOnEsc = true;
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnTextViewClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnTextViewDestroy);
    if (!wnd->Create(titleKey, text, nullptr)) {
        delete wnd;
        return;
    }
    // returns once the scheduled delete has run and destroyed the window
    RunModalWindow(wnd->hwnd, nullptr);
}
