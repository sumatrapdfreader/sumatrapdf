/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/UITask.h"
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
#include "SumatraPDF.h"
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "AIChatAPI.h"
#include "AIChatPanel.h"
#include "Translations.h"
#include "SvgIcons.h"
#include "Theme.h"
#include "SumatraDialogs.h"
#include "shared/PdfToolsCommon.h"

struct APIConnectionTest {
    AIChatAPIRequest* request;
    Str error;
    ~APIConnectionTest() { str::Free(error); }
};

struct APISettingsWnd : WindowBase {
    bool storedKey = false;
    bool hasEnvKey = false;
    Edit* name = nullptr;
    Edit* url = nullptr;
    Edit* model = nullptr;
    Edit* key = nullptr;
    VirtIconButton* eye = nullptr;
    bool showingSavedKey = false;
    VirtText* status = nullptr;
    VirtButton* remove = nullptr;
    VirtButton* test = nullptr;
    VirtButton* save = nullptr;
    APIConnectionTest* pending = nullptr;

    bool Create(HWND owner);
    void UpdateKeyStatus(Str hint);
    void OnToggleKey(VirtMouseEvent*);
    void HideKey();
    void OnKeyChanged();
    void RefreshKeyStatus() { UpdateKeyStatus({}); }
    void OnRemove(VirtMouseEvent*);
    void OnApply(VirtMouseEvent*);
    void OnCancel(VirtMouseEvent*) { Close(); }
    void SetTesting(APIConnectionTest* job, Str message);
};

static APISettingsWnd* gAPISettings = nullptr;

void APISettingsWnd::HideKey() {
    eye->isSelected = false;
    eye->SetTooltip(Tr("Show API key"));
    eye->Invalidate();
    EditSetPasswordVisible(key, false);
    if (showingSavedKey) {
        key->SetText({});
    }
}

void APISettingsWnd::OnToggleKey(VirtMouseEvent*) {
    if (eye->isSelected) {
        HideKey();
        return;
    }
    if (EditGetTextLen(key) == 0) {
        if (!str::Eq(url->GetTextTemp(), gSettings->customAI.baseURL)) {
            return;
        }
        TempStr savedKey = AIChatSavedAPIKeyTemp();
        if (len(savedKey) == 0) {
            storedKey = false;
            RefreshKeyStatus();
            return;
        }
        key->SetText(savedKey);
        // SetText sends EN_CHANGE synchronously. Only edits after this point replace the key.
        showingSavedKey = true;
    }
    eye->isSelected = true;
    eye->SetTooltip(Tr("Hide API key"));
    eye->Invalidate();
    EditSetPasswordVisible(key, true);
}

void APISettingsWnd::OnKeyChanged() {
    showingSavedKey = false;
    if (eye->isSelected && EditGetTextLen(key) == 0) {
        HideKey();
    }
    RefreshKeyStatus();
}

void APISettingsWnd::UpdateKeyStatus(Str hint) {
    const CustomAI& cfg = gSettings->customAI;
    bool same = str::Eq(url->GetTextTemp(), cfg.baseURL);
    bool stored = same && storedKey;
    SetDlgButtonEnabled(remove, DlgButtonStyle::Ghost, stored && !pending);
    eye->SetIsEnabled(!pending && (stored || EditGetTextLen(key) > 0));
    // A cue stays visible on focus without placing the credential in the edit or its undo history.
    if (stored) {
        Edit_SetCueBannerTextFocused(key->hwnd, L"\u25CF\u25CF\u25CF\u25CF\u25CF\u25CF\u25CF\u25CF", TRUE);
    } else {
        EditSetCueText(key, Tr("Enter API key"));
    }
    if (len(hint) == 0 && same && !cfg.useCredentialManager && EditGetTextLen(key) == 0) {
        if (hasEnvKey) {
            hint = Tr("Using an environment variable. Enter a new key to replace it.");
        } else if (cfg.apiKey) {
            hint = Tr("Key stored in settings. Re-enter it to save it in Windows.");
        }
    }
    status->SetText(hint);
    Visibility state = len(hint) > 0 ? Visibility::Visible : Visibility::Collapse;
    if (status->GetVisibility() != state) {
        status->SetVisibility(state);
        LayoutAndSizeToContent(layout, DpiScale(540), 0, hwnd);
        DoLayout();
    } else if (state == Visibility::Visible) {
        status->Invalidate();
    }
}

void APISettingsWnd::OnRemove(VirtMouseEvent*) {
    if (MessageBoxW(hwnd, CWStrTemp(Tr("Delete the saved Windows credential for this API URL?")),
                    CWStrTemp(Tr("Custom AI Settings")), MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) {
        return;
    }
    if (!AIChatDeleteAPIKey()) {
        MessageBoxWarning(hwnd, Tr("Could not delete the saved API key."));
        return;
    }
    storedKey = false;
    HideKey();
    key->SetText({});
    RefreshKeyStatus();
}

void APISettingsWnd::SetTesting(APIConnectionTest* job, Str message) {
    pending = job;
    Edit* fields[] = {name, url, model, key};
    for (auto* field : fields) {
        field->SetIsEnabled(!job);
    }
    SetDlgButtonEnabled(save, DlgButtonStyle::Filled, !job);
    SetDlgButtonEnabled(test, DlgButtonStyle::Ghost, !job);
    UpdateKeyStatus(message);
}

static void FinishAPIConnectionTest(APIConnectionTest* job) {
    AutoDelete del(job);
    auto* wnd = gAPISettings;
    if (!wnd || wnd->pending != job) {
        return;
    }
    wnd->SetTesting(nullptr, job->error ? Tr("Connection failed.") : Tr("Connection successful."));
    if (job->error) {
        MessageBoxWarning(wnd->hwnd, job->error);
    }
}

static void RunAPIConnectionTest(APIConnectionTest* job) {
    Str reply;
    AIChatRunAPIRequestSync(job->request, reply, job->error);
    str::Free(reply);
    if (!uitask::Post(MkFunc0(FinishAPIConnectionTest, job))) {
        delete job;
    }
}

void APISettingsWnd::OnApply(VirtMouseEvent* ev) {
    if (pending || !IsAIChatAllowed() || !HasPermission(Perm::SavePreferences)) {
        return;
    }
    HideKey();
    CustomAI cfg = gSettings->customAI;
    cfg.name = name->GetTextTemp();
    str::TrimWsBoth(cfg.name);
    if (len(cfg.name) == 0) {
        cfg.name = StrL("Custom AI");
    }
    cfg.baseURL = url->GetTextTemp();
    cfg.model = model->GetTextTemp();
    str::TrimWsBoth(cfg.baseURL);
    str::TrimWsBoth(cfg.model);
    if (len(cfg.model) == 0 || len(cfg.baseURL) == 0) {
        MessageBoxWarning(hwnd, Tr("Enter the API URL and model."));
        return;
    }
    TempStr input = key->GetTextTemp();
    str::TrimWsBoth(input);
    bool saveKey = len(input) > 0;
    if (saveKey) {
        cfg.useCredentialManager = false;
        // A newly entered key must not inherit a remote HTTP exception.
        cfg.allowInsecureHTTP = false;
        cfg.apiKey = input;
        cfg.apiKeyEnv = {};
    } else if (!str::Eq(cfg.baseURL, gSettings->customAI.baseURL) ||
               (!storedKey && len(cfg.apiKey) == 0 && !hasEnvKey)) {
        MessageBoxWarning(hwnd, Tr("Enter an API key for this URL."));
        return;
    }

    Str error;
    if (ev->target == test) {
        auto* request = AIChatNewAPIRequestSync(StrL("Reply with OK."), error, &cfg);
        if (request) {
            auto* job = new APIConnectionTest{request, {}};
            SetTesting(job, Tr("Testing connection..."));
            RunAsync(MkFunc0(RunAPIConnectionTest, job), StrL("TestAIConnection"));
            return;
        }
    } else if (AIChatSaveAPISettings(cfg, saveKey, error)) {
        AIChatModelsChanged(GetCustomAIProvider());
        Close();
        return;
    }
    MessageBoxWarning(hwnd, error);
    str::Free(error);
}

bool APISettingsWnd::Create(HWND owner) {
    PlatformFont* text = DlgUiFont(kToolDlgTextFontPx);
    Color muted = ThemeWindowDarkerTextColor();
    SetFont(text);
    if (!CreateToolDialog(this, owner, Tr("Custom AI Settings"), text, ThemeWindowTextColor(),
                          ThemeWindowControlBackgroundColor())) {
        return false;
    }
    HwndSetWindowStyle(hwnd, WS_CLIPCHILDREN, true);
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    col->AddChild(NewDlgCaption(Tr("Translation and chat share these settings."), text, muted));
    auto* fields = new VBox();
    fields->alignCross = CrossAxisAlign::Stretch;
    Vec<VirtText*> labels;
    auto addField = [&](Str label, Str value, Edit*& edit) {
        HBox* row = NewDlgFieldRow();
        auto* t = NewDlgLabel(label, text, muted, kToolDlgRowDy);
        VecAppend(labels, t);
        row->AddChild(t);
        edit = NewDlgEdit(hwnd, text, value, 0, true);
        edit->idealDy = DpiScale(24) - 2;
        row->AddChild(edit, 1);
        fields->AddChild(row);
        return row;
    };
    const CustomAI& cfg = gSettings->customAI;
    addField(Tr("Name:"), cfg.name, name);
    addField(Tr("Base URL:"), cfg.baseURL, url);
    auto* keyRow = addField(Tr("API key:"), {}, key);
    eye = new VirtIconButton();
    eye->name = StrL("toggle-api-key");
    SetDlgButtonIcon(eye, Str(gIconEye), GetDpi());
    eye->SetFlag(vwfPrimaryClickOnly, true);
    eye->onClick = MkMethod1<APISettingsWnd, VirtMouseEvent*, &APISettingsWnd::OnToggleKey>(this);
    HideKey();
    remove = NewDlgButton(hwnd, Tr("Delete key"), text, DlgButtonStyle::Ghost, false);
    remove->onClick = MkMethod1<APISettingsWnd, VirtMouseEvent*, &APISettingsWnd::OnRemove>(this);
    keyRow->AddChild(eye);
    keyRow->AddChild(remove);
    status = NewDlgLabel(StrL(" "), text, muted, kToolDlgRowDy);
    fields->AddChild(status);
    addField(Tr("Model:"), cfg.model, model);
    EditSetCueText(model, Tr("Enter the model ID from your provider"));
    model->onTextChanged = MkMethod0<APISettingsWnd, &APISettingsWnd::RefreshKeyStatus>(this);
    AlignDlgLabels(labels);
    col->AddChild(NewDlgSection(fields));
    col->AddChild(new VirtLine());
    auto* cancel = NewDlgButton(hwnd, Tr("Cancel"), text, DlgButtonStyle::Outline, false);
    cancel->onClick = MkMethod1<APISettingsWnd, VirtMouseEvent*, &APISettingsWnd::OnCancel>(this);
    test = NewDlgButton(hwnd, Tr("Test connection"), text, DlgButtonStyle::Ghost, false);
    save = NewDlgButton(hwnd, Tr("Save"), text, DlgButtonStyle::Filled, true);
    test->onClick = save->onClick = MkMethod1<APISettingsWnd, VirtMouseEvent*, &APISettingsWnd::OnApply>(this);
    col->AddChild(NewDlgFooter(cancel, save, test));
    layout = col;
    SizeToLayout(this, layout, DpiScale(540), 0, owner);
    UpdateTheme();
    url->onTextChanged = MkFunc0<APISettingsWnd>(
        [](APISettingsWnd* wnd) {
            wnd->HideKey();
            wnd->key->SetText({});
            wnd->RefreshKeyStatus();
        },
        this);
    key->onTextChanged = MkMethod0<APISettingsWnd, &APISettingsWnd::OnKeyChanged>(this);
    onActivate = MkFunc1Void<ActivateEvent*>([](ActivateEvent* ev) {
        auto* wnd = static_cast<APISettingsWnd*>(ev->w);
        if (ev->state == WA_INACTIVE && wnd->eye->isSelected) {
            wnd->HideKey();
        }
    });
    storedKey = len(AIChatSavedAPIKeyTemp()) > 0;
    hasEnvKey = cfg.apiKeyEnv && !str::IsEmptyOrWhiteSpace(GetEnvVariableTemp(cfg.apiKeyEnv));
    RefreshKeyStatus();
    SetIsVisible(true);
    EditSetFocus(cfg.baseURL ? key : url);
    return true;
}

void ShowCustomAISettings(HWND owner) {
    if (!HasPermission(Perm::SavePreferences) || !IsAIChatAllowed() || gAPISettings) {
        return;
    }
    auto* wnd = new APISettingsWnd();
    wnd->closeOnEsc = true;
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>([](WindowBase::DestroyEvent* ev) {
        gAPISettings = nullptr;
        static_cast<WindowBase*>(ev->e->self)->ScheduleDelete();
    });
    if (!wnd->Create(owner)) {
        delete wnd;
        return;
    }
    gAPISettings = wnd;
    RunModalWindow(wnd->hwnd, owner);
}
