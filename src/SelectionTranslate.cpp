/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/CmdLineArgs.h"
#include "base/AutoWin.h"
#include "base/UITask.h"
#include "base/Win.h"
#include "base/Http.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "SumatraPDF.h"
#include "SumatraConfig.h"
#include "MainWindow.h"
#include "AIChatTypes.h"
#include "WindowTab.h"
#include "TextSelection.h"
#include "Selection.h"
#include "AIChatCommon.h"
#include "AIChatPanel.h"
#include "Translations.h"
#include "Theme.h"
#include "DarkMode.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"
#include "SelectionTranslate.h"
#include "SelectionTranslateCommon.h"

//   the selected text, editable
//   ---------------------------------------------- hairline
//   Translation                           (once there is one)
//   the translation
//   ---------------------------------------------- hairline
//   Translate with   [Custom AI            v] [Settings...]
//   From:  [auto     v]   To:  [English     v]
//                             [Close] [Translate]
constexpr int kTranslateTextPadDy = 4;
struct SelectionTranslateWnd : WindowBase {
    ~SelectionTranslateWnd() override;

    HWND hwndOwner = nullptr;
    // the labels and the buttons are virtual controls; the text fields and the
    // drop-downs are real HWNDs
    VirtText* staticPrompt = nullptr;
    DropDown* dropEngine = nullptr;
    Edit* editSrcText = nullptr;
    VirtText* staticFromLabel = nullptr;
    DropDown* dropSrcLang = nullptr;
    VirtText* staticToLabel = nullptr;
    DropDown* dropDstLang = nullptr;
    VirtButton* btnTranslate = nullptr;
    VirtButton* btnSettings = nullptr;
    VirtButton* btnClose = nullptr;
    VirtText* staticResultLabel = nullptr;
    Edit* editResult = nullptr;
    // the translation's section and the hairline over it, shown with it
    ILayout* resultBox = nullptr;

    // currently selected engine
    TranslateEngine engine = TranslateEngine::Google;
    // AI backend of the in-flight translation (for error formatting)
    AIChatBackend backend = AIChatBackend::Grok;
    bool translating = false;
    void OnLanguageChanged() override {
        if (translating) SetTranslateButtonText(Tr("Translating..."));
    }
    bool resultVisible = false;
    // true after the first size-to-content layout
    bool sizeInitialized = false;

    bool Create(HWND owner, Str selText, Str title);
    // initial: size to content and center; later: reflow keeping (or growing) current size
    void Relayout(bool initial = false);
    VirtButton* NewButton(DlgText text, bool isDefault);
    // the label changes width ("Translate" / "Translating..."), so the row is
    // laid out again
    void SetTranslateButtonText(Str);
    void OnEngineChanged();
    void OnSettings();
    void UpdateTranslateButtonState();
    void ShowTranslationResult(Str text, bool isError);
    void StartTranslation(VirtMouseEvent* ev = nullptr);
    void OnTranslationFinished(bool ok, Str msg);
    void OnCloseClicked(VirtMouseEvent* ev = nullptr);

    void UpdateFont();

    void OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev);
    void OnDpiChanged(WindowBase::DpiChangedEvent* ev);
};

static SelectionTranslateWnd* gSelectionTranslateWnd = nullptr;

SelectionTranslateWnd::~SelectionTranslateWnd() = default;

struct SelectionTranslateTaskData {
    // the dialog can be closed and deleted (via ScheduleDelete) while the
    // translation thread runs, so remember only its HWND, never the object.
    // OnTranslateDone re-validates the HWND against gSelectionTranslateWnd.
    HWND hwndDlg = nullptr;
    // prepared on the UI thread, which reads gSettings
    TranslationJob job;
};

struct SelectionTranslateDoneData {
    HWND hwndDlg = nullptr;
    bool ok = false;
    Str msg;
    ~SelectionTranslateDoneData() { str::Free(msg); }
};

static void SelectionTranslateThread(SelectionTranslateTaskData* data);

static void PopulateLanguageDropDown(DropDown* dd, Str initial, bool includeAuto) {
    if (!dd) {
        return;
    }
    StrVec items;
    if (includeAuto) {
        items.Append(kSrcLangAuto);
    }
    for (Str lang : gPopularLanguages) {
        items.Append(lang);
    }
    dd->SetItems(items);
    if (!str::IsEmptyOrWhiteSpace(initial)) {
        dd->SetText(initial);
        for (int i = 0; i < len(items); i++) {
            if (str::EqI(items[i], initial)) {
                CbSetCurrentSelection(dd, i);
                return;
            }
        }
    }
}

// clang-format on

TempStr OsDefaultDestinationLanguageTemp() {
    LANGID langId = GetUserDefaultUILanguage();
    Str name = PrimaryLangIdToEnglishName(PRIMARYLANGID(langId));
    if (name) {
        return name;
    }
    if (SUBLANGID(langId) == SUBLANG_CHINESE_TRADITIONAL) {
        return StrL("Chinese (Traditional)");
    }
    return StrL("English");
}

static void PopulateEngineDropDown(DropDown* dd, TranslateEngine selected, bool canConfigure) {
    StrVec items;
    int selIdx = 0;
    for (TranslateEngine engine : gAllEngines) {
        // Make setup reachable even before the first Custom AI URL has been saved.
        if (!IsEngineAvailable(engine) && !(canConfigure && engine == TranslateEngine::CustomAI)) {
            continue;
        }
        if (engine == selected) {
            selIdx = len(items);
        }
        items.Append(EngineDisplayName(engine));
    }
    if (len(items) == 0) {
        items.Append(EngineDisplayName(TranslateEngine::Google));
    }
    dd->SetItems(items);
    CbSetCurrentSelection(dd, selIdx);
}

TempStr TranslateTempDirTemp() {
    return GetTempDirTemp();
}

TranslateRun RunTranslateCli(Str cmdLine, Str cwd, str::Builder& output) {
    AIChatProcessLaunchResult launch;
    if (!AIChatLaunchProcessWithStdoutPipe(cmdLine, cwd, &launch)) {
        return TranslateRun::LaunchFailed;
    }

    bool exited = AIChatReadUntilExit(launch.hReadPipe, launch.hProcess, 5 * 60 * 1000, output);
    launch.hReadPipe = nullptr;
    if (!exited) {
        TerminateProcess(launch.hProcess, 1);
        AIChatCloseProcess(&launch.hProcess, false);
        return TranslateRun::TimedOut;
    }
    AIChatCloseProcess(&launch.hProcess, false);
    return TranslateRun::Done;
}

// backend: 0=Claude, 1=Grok, 2=Codex, 3=AntiGravity, 4=Custom AI
TempStr SelectionTranslateResultTemp(int backend, Str srcLang, Str dstLang, Str text, int* exitCode) {
    AIChatBackend chatBackend = AIChatBackend::Grok;
    if (backend == 0) {
        chatBackend = AIChatBackend::Claude;
    } else if (backend == 2) {
        chatBackend = AIChatBackend::Codex;
    } else if (backend == 3) {
        chatBackend = AIChatBackend::AntiGravity;
    } else if (backend == 4) {
        chatBackend = AIChatBackend::CustomAPI;
    }
    Str msg;
    bool ok = RunTranslation(chatBackend, srcLang, dstLang, text, msg);
    if (exitCode) {
        *exitCode = ok ? 0 : 1;
    }
    TempStr res = str::DupTemp(msg);
    str::Free(msg);
    return res;
}

// re-pick the dialog font for the window's current DPI and push it to every
// child. DlgUiFont() caches a PlatformFont per size.
void SelectionTranslateWnd::UpdateFont() {
    SetFont(DlgUiFont(kToolDlgTextFontPx));
    HwndSetFontForWindowAndItsChildren(hwnd, GetHFont());
    VirtText* virts[] = {staticPrompt, staticFromLabel, staticToLabel, staticResultLabel,
                         btnTranslate, btnSettings,     btnClose};
    for (VirtText* w : virts) {
        if (w) {
            w->font = font;
        }
    }
}

VirtButton* SelectionTranslateWnd::NewButton(DlgText text, bool isDefault) {
    DlgButtonStyle style = isDefault ? DlgButtonStyle::Filled : DlgButtonStyle::Outline;
    return NewDlgButton(hwnd, text, font, style, isDefault);
}

void SelectionTranslateWnd::SetTranslateButtonText(Str s) {
    if (!btnTranslate) {
        return;
    }
    btnTranslate->SetText(s);
    Relayout();
    btnTranslate->Invalidate();
}

// Moving the dialog to a monitor with a different scaling changes this window's
// DPI, so re-pick the font and re-run the layout: each control's ideal size is
// measured from its font, so they resize with it. Note the Padding insets were
// DpiScale()d once when the layout tree was built and keep their old scale.
void SelectionTranslateWnd::OnDpiChanged(WindowBase::DpiChangedEvent* ev) {
    RECT* r = ev->suggested;
    if (r) {
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    UpdateFont();
    Relayout();
    HwndInvalidate(hwnd, true);
    ev->didHandle = true;
}

void SelectionTranslateWnd::Relayout(bool initial) {
    if (!layout) {
        return;
    }
    if (initial || !sizeInitialized) {
        LayoutAndSizeToContent(layout, 0, 0, hwnd);
        // pick up the virtual controls so we paint them and they get their input
        DoLayout();
        HwndCenterDialog(hwnd, hwndOwner);
        sizeInitialized = true;
        return;
    }
    // keep current client size (or grow if new content needs more space, e.g. result)
    Rect rc = HwndClientRect(hwnd);
    LayoutAndSizeToContent(layout, rc.dx, rc.dy, hwnd);
    DoLayout();
}

void SelectionTranslateWnd::OnGetMinMaxInfo(WindowBase::GetMinMaxInfoEvent* ev) {
    if (!hwnd || !layout || !ev->mmi) {
        return;
    }
    int clientMinDx = layout->MinIntrinsicWidth(Inf);
    int clientMinDy = layout->MinIntrinsicHeight(Inf);
    clientMinDx = std::max(clientMinDx, DpiScale(200));
    clientMinDy = std::max(clientMinDy, DpiScale(150));
    RECT r{0, 0, clientMinDx, clientMinDy};
    DWORD style = (DWORD)GetWindowLongW(hwnd, GWL_STYLE);
    DWORD exStyle = (DWORD)GetWindowLongW(hwnd, GWL_EXSTYLE);
    AdjustWindowRectEx(&r, style, FALSE, exStyle);
    ev->mmi->ptMinTrackSize.x = r.right - r.left;
    ev->mmi->ptMinTrackSize.y = r.bottom - r.top;
}

void SelectionTranslateWnd::OnSettings() {
    ShowCustomAISettings(hwnd);
}

void SelectionTranslateWnd::OnEngineChanged() {
    int i = CbGetCurrentSelection(dropEngine);
    if (i < 0) {
        return;
    }
    engine = EngineFromName(dropEngine->items[i]);
    if (btnSettings) {
        btnSettings->SetIsVisible(engine == TranslateEngine::CustomAI);
        Relayout();
        HwndInvalidate(hwnd, true);
    }
}

void SelectionTranslateWnd::UpdateTranslateButtonState() {
    if (!btnTranslate) {
        return;
    }
    TempStr srcLang = dropSrcLang ? dropSrcLang->GetTextTemp() : TempStr{};
    TempStr dstLang = dropDstLang ? dropDstLang->GetTextTemp() : TempStr{};
    TempStr srcText = editSrcText ? editSrcText->GetTextTemp() : TempStr{};
    bool sameLang = LanguagesAreSameTemp(srcLang, dstLang);
    bool hasText = !str::IsEmptyOrWhiteSpace(srcText);
    bool enable = !translating && hasText && !sameLang;
    SetDlgButtonEnabled(btnTranslate, DlgButtonStyle::Filled, enable);
}

void SelectionTranslateWnd::ShowTranslationResult(Str text, bool isError) {
    if (!hwnd) {
        return;
    }
    Str label = isError ? Str(Tr("Error:")) : Str(Tr("Translation:"));
    if (!resultVisible) {
        resultBox->SetVisibility(Visibility::Visible);
        if (staticResultLabel) {
            staticResultLabel->SetVisibility(Visibility::Visible);
        }
        if (editResult) {
            editResult->SetVisibility(Visibility::Visible);
        }
        resultVisible = true;
        Relayout();
    }
    if (staticResultLabel) {
        staticResultLabel->SetText(label);
    }
    if (editResult) {
        editResult->SetText(text);
    }
}

void SelectionTranslateWnd::StartTranslation(VirtMouseEvent*) {
    if (translating) {
        return;
    }
    if (engine == TranslateEngine::CustomAI && !IsEngineAvailable(engine)) {
        // Read the controls after the modal loop, which may reset temporary strings.
        HWND owner = hwnd;
        ShowCustomAISettings(owner);
        if (!IsWindow(owner) || !IsEngineAvailable(TranslateEngine::CustomAI)) {
            return;
        }
    }
    TempStr srcLang = dropSrcLang ? dropSrcLang->GetTextTemp() : TempStr{};
    TempStr dstLang = dropDstLang ? dropDstLang->GetTextTemp() : TempStr{};
    TempStr text = editSrcText ? editSrcText->GetTextTemp() : TempStr{};
    if (str::IsEmptyOrWhiteSpace(text) || LanguagesAreSameTemp(srcLang, dstLang)) {
        return;
    }

    TranslateEngine curEngine = ResolveEngine(engine);
    MaybeSaveTranslatePrefs(curEngine, srcLang, dstLang);

    if (!EngineIsAI(curEngine)) {
        // Google / DeepL translate in the browser; keep the dialog open so the
        // user can tweak languages or pick a different engine
        TempStr url = BuildTranslateUrlTemp(curEngine, srcLang, dstLang, text);
        if (url) {
            SumatraLaunchBrowser(url);
        }
        return;
    }

    backend = BackendFromEngine(curEngine);
    translating = true;
    dropEngine->SetIsEnabled(false);
    if (btnSettings) {
        SetDlgButtonEnabled(btnSettings, DlgButtonStyle::Ghost, false);
    }
    if (editSrcText) {
        editSrcText->SetIsEnabled(false);
    }
    if (dropSrcLang) {
        dropSrcLang->SetIsEnabled(false);
    }
    if (dropDstLang) {
        dropDstLang->SetIsEnabled(false);
    }
    if (btnTranslate) {
        SetDlgButtonEnabled(btnTranslate, DlgButtonStyle::Filled, false);
        SetTranslateButtonText(Tr("Translating..."));
    }
    if (resultVisible) {
        resultBox->SetVisibility(Visibility::Collapse);
        if (staticResultLabel) {
            staticResultLabel->SetVisibility(Visibility::Collapse);
        }
        if (editResult) {
            editResult->SetVisibility(Visibility::Collapse);
        }
        resultVisible = false;
        Relayout();
    }

    auto* task = new SelectionTranslateTaskData();
    task->hwndDlg = hwnd;
    Str error;
    if (!PrepareTranslation(backend, srcLang, dstLang, text, task->job, error)) {
        delete task;
        OnTranslationFinished(false, error);
        str::Free(error);
        return;
    }
    RunAsync(MkFunc0(SelectionTranslateThread, task), StrL("SelectionTranslate"));
}

void SelectionTranslateWnd::OnTranslationFinished(bool ok, Str msg) {
    translating = false;
    dropEngine->SetIsEnabled(true);
    if (btnSettings) {
        SetDlgButtonEnabled(btnSettings, DlgButtonStyle::Ghost, true);
    }
    if (editSrcText) {
        editSrcText->SetIsEnabled(true);
    }
    if (dropSrcLang) {
        dropSrcLang->SetIsEnabled(true);
    }
    if (dropDstLang) {
        dropDstLang->SetIsEnabled(true);
    }
    if (btnTranslate) {
        SetTranslateButtonText(Tr("Translate"));
    }
    TempStr display = ok ? msg : FormatTranslationErrorForDisplayTemp(backend, msg);
    ShowTranslationResult(display, !ok);
    UpdateTranslateButtonState();
}

void SelectionTranslateWnd::OnCloseClicked(VirtMouseEvent*) {
    Close();
}

static void OnTranslateDone(SelectionTranslateDoneData* data) {
    AutoDelete del(data);
    if (!gSelectionTranslateWnd || !IsWindow(gSelectionTranslateWnd->hwnd) ||
        gSelectionTranslateWnd->hwnd != data->hwndDlg) {
        return;
    }
    gSelectionTranslateWnd->OnTranslationFinished(data->ok, data->msg);
}

static void SelectionTranslateThread(SelectionTranslateTaskData* data) {
    AutoDelete del(data);
    Str result;
    bool ok = RunTranslationJob(data->job, result);
    if (!ok && len(result) == 0) {
        result = str::Dup(Tr("Translation failed."));
    }

    auto* done = new SelectionTranslateDoneData();
    done->hwndDlg = data->hwndDlg;
    done->ok = ok;
    done->msg = result;
    uitask::Post(MkFunc0(OnTranslateDone, done), "SelectionTranslateDone");
}

static void TeardownSelectionTranslateWnd() {
    if (!gSelectionTranslateWnd) {
        return;
    }
    SelectionTranslateWnd* w = gSelectionTranslateWnd;
    gSelectionTranslateWnd = nullptr;
    HWND hwndOwner = w->hwndOwner;
    if (hwndOwner) {
        EnableWindow(hwndOwner, TRUE);
        HwndToForeground(hwndOwner);
    }
    w->ScheduleDelete();
}

static void TeardownIfCurrent(void* self) {
    if (gSelectionTranslateWnd == (SelectionTranslateWnd*)self) {
        TeardownSelectionTranslateWnd();
    }
}

static void OnSelectionTranslateClose(WindowBase::CloseEvent* ev) {
    TeardownIfCurrent(ev->e->self);
}

static void OnSelectionTranslateDestroy(WindowBase::DestroyEvent* ev) {
    TeardownIfCurrent(ev->e->self);
}

bool SelectionTranslateWnd::Create(HWND owner, Str selText, Str title) {
    hwndOwner = owner;
    bool isRtl = IsUIRtl();
    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    Color colMuted = ThemeWindowDarkerTextColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    PlatformFont* fontMeta = DlgUiFont(kToolDlgMetaFontPx);
    SetFont(fontText);
    {
        CreateCustomArgs args;
        translationKey = TrN("Translate");
        args.title = title;
        args.visible = false;
        // it disables the owner like a modal dialog, so it must stay in front of it
        args.owner = owner;
        // resizable: thick frame; CLIPCHILDREN avoids flicker while resizing
        args.style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_CLIPCHILDREN;
        args.font = fontText;
        args.isRtl = isRtl;
        args.bgColor = colBg;
        CreateCustom(args);
    }
    if (!hwnd) {
        return false;
    }
    SetColors(colTxt, colBg);

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    // The two text fields come first and the controls that act on them
    // (engine, languages, buttons) follow, so the dialog reads top to bottom.
    // flex so source/result edits absorb extra height when the window is resized
    {
        Edit::CreateArgs args;
        args.parent = hwnd;
        args.font = fontText;
        args.text = selText;
        args.isMultiLine = true;
        args.withBorder = false;
        args.idealSizeLines = 7;
        args.idealWidthChars = 40;
        args.maxWidthChars = 120;
        args.isRtl = isRtl;
        editSrcText = new Edit();
        editSrcText->SetColors(colTxt, colBg);
        editSrcText->Create(args);
        editSrcText->onTextChanged =
            MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::UpdateTranslateButtonState>(this);
        vbox->AddChild(NewDlgSection(new Padding(editSrcText, DpiScaledInsets(kTranslateTextPadDy, 0))), 1);
    }

    // the translation, under a hairline once there is one
    {
        auto* result = new VBox();
        result->alignCross = CrossAxisAlign::Stretch;
        staticResultLabel = NewDlgLabel(TrD("Translation:"), fontMeta, colMuted, kToolDlgRowDy);
        staticResultLabel->SetVisibility(Visibility::Collapse);
        result->AddChild(staticResultLabel);

        Edit::CreateArgs args;
        args.parent = hwnd;
        args.font = fontText;
        args.isMultiLine = true;
        args.withBorder = false;
        args.idealSizeLines = 6;
        args.idealWidthChars = 40;
        args.maxWidthChars = 120;
        args.isRtl = isRtl;
        editResult = new Edit();
        editResult->SetColors(colTxt, colBg);
        editResult->Create(args);
        SendMessageW(editResult->hwnd, EM_SETREADONLY, TRUE, 0);
        editResult->SetVisibility(Visibility::Collapse);
        result->AddChild(editResult, 1);
        auto* box = new VBox();
        box->alignCross = CrossAxisAlign::Stretch;
        box->AddChild(new VirtLine());
        box->AddChild(NewDlgSection(result), 1);
        box->SetVisibility(Visibility::Collapse);
        resultBox = box;
        vbox->AddChild(box, 1);
    }
    vbox->AddChild(new VirtLine());

    // the engine and the languages, the labels muted
    {
        auto* box = new VBox();
        box->alignCross = CrossAxisAlign::Stretch;
        auto newDropDown = [&](bool editable) {
            DropDown::CreateArgs args;
            args.parent = hwnd;
            args.font = fontText;
            args.isEditable = editable;
            args.isRtl = isRtl;
            auto* d = new DropDown();
            d->Create(args);
            return d;
        };
        auto label = [&](DlgText s) { return NewDlgLabel(s, fontText, colMuted, kToolDlgRowDy); };

        HBox* engineRow = NewDlgFieldRow();
        staticPrompt = label(TrD("Translate with"));
        engineRow->AddChild(staticPrompt);
        dropEngine = newDropDown(false);
        bool canConfigure = IsAIChatAllowed() && HasPermission(Perm::SavePreferences);
        PopulateEngineDropDown(dropEngine, engine, canConfigure);
        dropEngine->onSelectionChanged =
            MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::OnEngineChanged>(this);
        engineRow->AddChild(dropEngine, 1);
        if (canConfigure) {
            btnSettings = NewDlgButton(hwnd, TrD("Settings..."), font, DlgButtonStyle::Ghost, false);
            btnSettings->onClick = MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::OnSettings>(this);
            btnSettings->SetIsVisible(engine == TranslateEngine::CustomAI);
            engineRow->AddChild(btnSettings);
        }
        box->AddChild(engineRow);

        HBox* langRow = NewDlgFieldRow();
        staticFromLabel = label(TrD("From:"));
        langRow->AddChild(staticFromLabel);
        dropSrcLang = newDropDown(true);
        PopulateLanguageDropDown(dropSrcLang, DefaultSourceLanguageTemp(), true);
        dropSrcLang->onTextChanged =
            MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::UpdateTranslateButtonState>(this);
        dropSrcLang->onSelectionChanged =
            MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::UpdateTranslateButtonState>(this);
        langRow->AddChild(dropSrcLang, 1);
        staticToLabel = label(TrD("To:"));
        langRow->AddChild(staticToLabel);
        dropDstLang = newDropDown(true);
        PopulateLanguageDropDown(dropDstLang, DefaultDestinationLanguageTemp(), false);
        dropDstLang->onTextChanged =
            MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::UpdateTranslateButtonState>(this);
        dropDstLang->onSelectionChanged =
            MkMethod0<SelectionTranslateWnd, &SelectionTranslateWnd::UpdateTranslateButtonState>(this);
        langRow->AddChild(dropDstLang, 1);
        box->AddChild(langRow);

        Vec<VirtText*> labels;
        VecAppend(labels, staticPrompt);
        VecAppend(labels, staticFromLabel);
        AlignDlgLabels(labels);
        vbox->AddChild(NewDlgSection(box));
    }

    btnClose = NewButton(TrD("Close"), false);
    btnClose->onClick = MkMethod1<SelectionTranslateWnd, VirtMouseEvent*, &SelectionTranslateWnd::OnCloseClicked>(this);
    btnTranslate = NewButton(TrD("Translate"), true);
    btnTranslate->onClick =
        MkMethod1<SelectionTranslateWnd, VirtMouseEvent*, &SelectionTranslateWnd::StartTranslation>(this);
    vbox->AddChild(NewDlgFooter(btnClose, btnTranslate));
    layout = vbox;

    Relayout(true);
    UpdateTheme();
    UpdateTranslateButtonState();
    SetIsVisible(true);
    EditSetFocus(editSrcText);
    return true;
}

void ShowSelectionTranslateDialog(WindowTab* tab, TranslateEngine engineIn) {
    if (!tab || !tab->win || !tab->selectionOnPage) {
        return;
    }
    if (!HasPermission(Perm::CopySelection)) {
        return;
    }
    TranslateEngine engine = ResolveEngine(engineIn);
    if (gSelectionTranslateWnd) {
        if (gSelectionTranslateWnd->hwnd && IsWindow(gSelectionTranslateWnd->hwnd)) {
            HwndSetFocus(gSelectionTranslateWnd->hwnd);
            return;
        }
        TeardownSelectionTranslateWnd();
    }

    bool isTextOnlySelection = false;
    TempStr selText = GetSelectedTextTemp(tab, StrL("\n"), isTextOnlySelection);
    if (str::IsEmptyOrWhiteSpace(selText)) {
        return;
    }

    HWND hwndOwner = tab->win->hwndFrame;
    EnableWindow(hwndOwner, FALSE);

    auto* wnd = new SelectionTranslateWnd();
    wnd->hwndOwner = hwndOwner;
    wnd->engine = engine;
    wnd->SetFont(GetAppFont());
    wnd->closeOnEsc = true;
    wnd->closeOnCtrlW = true;
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnSelectionTranslateClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnSelectionTranslateDestroy);
    wnd->onGetMinMaxInfo =
        MkMethod1<SelectionTranslateWnd, WindowBase::GetMinMaxInfoEvent*, &SelectionTranslateWnd::OnGetMinMaxInfo>(wnd);
    wnd->onDpiChanged =
        MkMethod1<SelectionTranslateWnd, WindowBase::DpiChangedEvent*, &SelectionTranslateWnd::OnDpiChanged>(wnd);
    Str title = Tr("Translate");
    if (!wnd->Create(hwndOwner, selText, title)) {
        EnableWindow(hwndOwner, TRUE);
        delete wnd;
        return;
    }

    gSelectionTranslateWnd = wnd;
    HwndToForeground(wnd->hwnd);
}

// --- the translation tip (Alt+T): a tooltip above the selection ---

static Tooltip* gTipCtrl = nullptr;
static HWND gTipFrame = nullptr;
static UINT_PTR gTipTimer = 0;
// how often to check that the frame is still the active window
constexpr UINT kTipFocusCheckMs = 250;
// a translation is longer than a link tooltip
constexpr int kTipMaxLen = 4096;
constexpr int kTipGap = 6;

static void DestroyTipCtrl() {
    if (gTipTimer) {
        KillTimer(nullptr, gTipTimer);
        gTipTimer = 0;
    }
    delete gTipCtrl;
    gTipCtrl = nullptr;
    gTipFrame = nullptr;
}

// the tooltip is a topmost window: it must not stay over another app
static void CALLBACK TipFocusTimerProc(HWND, UINT, UINT_PTR, DWORD) {
    if (IsTranslateTipVisible() && GetForegroundWindow() == gTipFrame) {
        return;
    }
    CloseTranslateTip();
    // also when the frame is gone, so CloseTranslateTip() couldn't hide the tip
    DestroyTipCtrl();
}

void TranslateTipShowUI(MainWindow* win) {
    Str text;
    Rect anchor;
    if (!TranslateTipFor(win, text, anchor)) {
        return;
    }
    if (gTipCtrl && gTipFrame != win->hwndFrame) {
        DestroyTipCtrl();
    }
    if (!gTipCtrl) {
        gTipCtrl = new Tooltip();
        Tooltip::CreateArgs args;
        args.parent = win->hwndCanvas;
        args.font = GetAppFont();
        gTipCtrl->Create(args);
        gTipFrame = win->hwndFrame;
        gTipTimer = SetTimer(nullptr, 0, kTipFocusCheckMs, TipFocusTimerProc);
    }
    // below the selection first, to measure the tip
    int gap = DpiScaleByDpi(DpiGetForHwnd(win->hwndFrame), kTipGap);
    POINT topLeft = {anchor.x, anchor.y};
    ClientToScreen(win->hwndCanvas, &topLeft);
    Point below = {topLeft.x, topLeft.y + anchor.dy + gap};
    gTipCtrl->SetSingleAt(text, anchor, below, true, 0, kTipMaxLen);
    // then above it, where it covers the text already read, if it fits there
    RECT rc;
    if (!GetWindowRect(gTipCtrl->hwnd, &rc)) {
        return;
    }
    int dy = rc.bottom - rc.top;
    Rect work = GetWorkAreaRect(Rect(topLeft.x, topLeft.y, anchor.dx, anchor.dy), win->hwndFrame);
    int y = topLeft.y - gap - dy;
    if (y >= work.y) {
        SetWindowPos(gTipCtrl->hwnd, nullptr, rc.left, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void TranslateTipHideUI(MainWindow*) {
    DestroyTipCtrl();
}

// Clicks, the wheel and keys anywhere in the app, before their usual handling.
// They can move the text under the tip, so they close it. Returns true for
// the Esc that only closed it.
bool TranslateTipPreTranslate(const MSG& msg) {
    if (!IsTranslateTipVisible()) {
        return false;
    }
    UINT m = msg.message;
    if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) {
        return TranslateTipOnKey((int)msg.wParam, IsCtrlPressed());
    }
    bool isClick = m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN || m == WM_XBUTTONDOWN ||
                   m == WM_NCLBUTTONDOWN || m == WM_NCRBUTTONDOWN || m == WM_NCMBUTTONDOWN;
    bool isWheel = m == WM_MOUSEWHEEL || m == WM_MOUSEHWHEEL;
    if (isClick || isWheel) {
        CloseTranslateTip();
    }
    return false;
}

TempStr TranslateTipUITextTemp(MainWindow* win) {
    if (!gTipCtrl || gTipFrame != win->hwndFrame || !IsWindowVisible(gTipCtrl->hwnd)) {
        return {};
    }
    return str::DupTemp(gTipCtrl->lastText);
}

bool IsSelectionTranslateDialogOpen() {
    return gSelectionTranslateWnd && IsWindowVisible(gSelectionTranslateWnd->hwnd);
}
