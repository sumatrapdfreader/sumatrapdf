/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "gui/GpuiBridge.h"
#include "base/UITask.h"
#include "gui/UIModels.h"
#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "SumatraPDF.h"
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "AIChatAPI.h"
#include "AIChatPanel.h"
#include "Translations.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "SumatraDialogs.h"

struct CustomAITest {
    AIChatAPIRequest* request;
    Str error;
    ~CustomAITest() { str::Free(error); }
};

struct CustomAIEditor {
    MainWindow* win = nullptr;
    ToolWindow* tw = nullptr;
    ToolWindow* translate = nullptr;
    void (*onSaved)() = nullptr;
    gp::InputState* name = nullptr;
    gp::InputState* url = nullptr;
    gp::InputState* key = nullptr;
    gp::InputState* model = nullptr;
    Str status;
    CustomAITest* pending = nullptr;
    bool stored = false;
    bool confirmDelete = false;
    bool reveal = false;
    bool showingSaved = false;
    bool focus = true;
};

static CustomAIEditor gEditor;
static constexpr int kEditorDx = 540;

static Str EditorTitle() {
    return Tr("Custom AI Settings");
}

bool IsCustomAISettingsVisible() {
    return gEditor.win && !gEditor.tw && !gEditor.translate;
}

bool CustomAISettingsIn(ToolWindow* tw) {
    return tw && gEditor.translate == tw;
}

void CloseCustomAISettings() {
    auto& e = gEditor;
    if (!e.win) {
        return;
    }
    DlgWindowClose(&e.tw);
    for (auto* field : {e.name, e.url, e.key, e.model}) {
        InputBlurWhereFocused(field, e.win->gpuiWin);
        delete field;
    }
    str::Free(e.status);
    MainWindow* win = e.win;
    e = {};
    AppShellInvalidate(win);
    ToolWindowsInvalidateFor(win);
}

bool CanConfigureCustomAI() {
    return IsAIChatAllowed() && HasPermission(Perm::SavePreferences);
}

void ShowCustomAISettings(MainWindow* win, ToolWindow* translate, void (*onSaved)()) {
    if (gEditor.win || !CanConfigureCustomAI() || !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    auto& e = gEditor;
    e.win = win;
    e.translate = translate;
    e.onSaved = onSaved;
    auto field = [&](Str value) {
        auto* input = new gp::InputState();
        input->focus = gp::FocusHandleNew(win->gpuiWin->app);
        gp::InputSetValue(input, ToGpui(value));
        return input;
    };
    const CustomAI& cfg = gSettings->customAI;
    e.name = field(cfg.name);
    e.url = field(cfg.baseURL);
    e.model = field(cfg.model);
    e.key = field({});
#if OS_WIN
    e.stored = len(AIChatSavedAPIKeyTemp()) > 0;
#else
    gp::InputSetPlaceholder(e.key, ToGpui(cfg.apiKeyEnv));
#endif
    // Translate is already modal. Use its client area and keep its inputs alive.
    if (!translate) {
        DialogsTrackFrameDialog(IsCustomAISettingsVisible, [] { return gEditor.win; }, CloseCustomAISettings);
        DlgWindowSpec spec;
        spec.name = "custom-ai-settings";
        spec.title = EditorTitle;
        spec.build = CustomAISettingsBuild;
        spec.close = CloseCustomAISettings;
        spec.clientDx = kEditorDx;
        e.tw = DlgWindowOpen(spec, win);
    }
    AppShellInvalidate(win);
    ToolWindowsInvalidateFor(win);
}

static void FinishTest(CustomAITest* job) {
    AutoDelete del(job);
    auto& e = gEditor;
    if (e.pending != job) {
        return;
    }
    e.pending = nullptr;
    str::ReplaceWithCopy(&e.status, job->error ? job->error : Tr("Connection successful."));
    AppShellInvalidate(e.win);
    ToolWindowsInvalidateFor(e.win);
}

static void RunTest(CustomAITest* job) {
    Str reply;
    AIChatRunAPIRequestSync(job->request, reply, job->error);
    str::Free(reply);
    if (!uitask::Post(MkFunc0(FinishTest, job))) {
        delete job;
    }
}

static void HideKey() {
    auto& e = gEditor;
    if (e.showingSaved) {
        gp::InputSetValue(e.key, gp::Str{});
        e.showingSaved = false;
    }
    e.reveal = false;
}

static void ApplyDraft(bool test) {
    auto& e = gEditor;
    if (!e.win || e.pending || !CanConfigureCustomAI()) {
        return;
    }
    HideKey();
    auto value = [](gp::InputState* s) { return FromGpui(gp::InputValue(s)); };
    Str input = value(e.key);
    str::TrimWsBoth(input);
    CustomAI cfg = AIChatDraftSettings(value(e.name), value(e.url), value(e.model), input);
    Str error;
    if (test) {
        auto* request = AIChatNewAPIRequestSync(StrL("Reply with OK."), error, &cfg);
        if (request) {
            e.pending = new CustomAITest{request, {}};
            str::ReplaceWithCopy(&e.status, Tr("Testing connection..."));
            RunAsync(MkFunc0(RunTest, e.pending), StrL("TestAIConnection"));
            return;
        }
    } else if (AIChatSaveAPISettings(cfg, len(input) > 0, error)) {
        auto onSaved = e.onSaved;
        AIChatModelsChanged(GetCustomAIProvider());
        CloseCustomAISettings();
        if (onSaved) {
            onSaved();
        }
        return;
    }
    str::Free(e.status);
    e.status = error;
}

struct CustomAIView {
    static void OnClick(CustomAIView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t action);
    static void OnEdit(CustomAIView*, gp::Ctx* cx, const gp::InputEvent* ev, int64_t action);
};
static gp::Entity<CustomAIView> gCustomAIView;
enum {
    kCancel,
    kSave,
    kTest,
    kShowKey,
    kRemoveKey,
    kEditURL,
    kEditKey,
    kEditOther
};

void CustomAIView::OnEdit(CustomAIView*, gp::Ctx* cx, const gp::InputEvent*, int64_t action) {
    auto& e = gEditor;
    if (!e.win) {
        return;
    }
    // A reply to a previous draft no longer describes the edited fields.
    e.pending = nullptr;
    e.confirmDelete = false;
    str::FreePtr(&e.status);
    if (action == kEditURL) {
        HideKey();
        gp::InputSetValue(e.key, gp::Str{});
    } else if (action == kEditKey) {
        e.showingSaved = false;
    }
    gp::Notify(cx);
}

void CustomAIView::OnClick(CustomAIView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t action) {
    auto& e = gEditor;
    if (!e.win) {
        return;
    }
    if (action == kCancel) {
        CloseCustomAISettings();
    } else if (action == kSave || action == kTest) {
        ApplyDraft(action == kTest);
    }
#if OS_WIN
    else if (action == kShowKey) {
        if (e.reveal) {
            HideKey();
        } else {
            if (gp::InputValue(e.key).len == 0 &&
                str::Eq(FromGpui(gp::InputValue(e.url)), gSettings->customAI.baseURL)) {
                gp::InputSetValue(e.key, ToGpui(AIChatSavedAPIKeyTemp()));
                e.showingSaved = true;
            }
            e.reveal = true;
        }
    } else if (action == kRemoveKey && CanConfigureCustomAI()) {
        if (!e.confirmDelete) {
            e.confirmDelete = true;
        } else if (AIChatDeleteAPIKey()) {
            HideKey();
            gp::InputSetValue(e.key, gp::Str{});
            e.stored = e.confirmDelete = false;
            str::FreePtr(&e.status);
        } else {
            str::ReplaceWithCopy(&e.status, Tr("Could not delete the saved API key."));
        }
    }
#endif
    gp::Notify(cx);
}

gp::El* CustomAISettingsBuild(MainWindow* win, gp::Ctx* cx) {
    auto& e = gEditor;
    if (e.win != win || (e.tw && !DlgWindowIsHost(cx)) || (e.translate && ToolWindowGpui(e.translate) != cx->win)) {
        return nullptr;
    }
    if (!gCustomAIView.IsValid()) {
        gCustomAIView = gp::EntityNewState<CustomAIView>(cx->app);
    }
    auto click = [](int action) { return gp::ListenTo(gCustomAIView, &CustomAIView::OnClick, (int64_t)action); };
    auto bind = [](gp::InputState* field, int action) {
        field->onChange = gp::ListenTo(gCustomAIView, &CustomAIView::OnEdit, (int64_t)action);
    };
    bind(e.name, kEditOther);
    bind(e.model, kEditOther);
    bind(e.key, kEditKey);
    bind(e.url, kEditURL);
    auto* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(DlgCaption(cx, Tr("Translation and chat share these settings.")));
    float dx = DlgFieldLabelDx(cx, Tr("Base URL:"));
    col->Child(DlgLine(cx, Tr("Name:"), dx, StrL("api-name"), e.name, DlgField::Underlined));
    col->Child(DlgLine(cx, Tr("Base URL:"), dx, StrL("api-url"), e.url, DlgField::Underlined));
    col->Child(DlgLine(cx, Tr("Model:"), dx, StrL("api-model"), e.model, DlgField::Underlined));
    bool busy = e.pending != nullptr;
#if OS_WIN
    if (e.reveal && !gp::WindowIsActive(cx->win)) {
        HideKey();
    }
    bool same = str::Eq(FromGpui(gp::InputValue(e.url)), gSettings->customAI.baseURL);
    bool stored = e.stored && same;
    gp::InputSetPlaceholder(e.key, ToGpui(stored ? StrL("********") : Tr("Enter API key")));
    col->Child(
        DlgLine(cx, Tr("API key:"), dx, StrL("api-key"), e.key, e.reveal ? DlgField::Underlined : DlgField::Password));
    auto* row = DlgFieldRow(cx);
    row->Child(DlgGhostButton(cx, GStrL("api-eye"), e.reveal ? Tr("Hide API key") : Tr("Show API key"), click(kShowKey),
                              busy || (!stored && gp::InputValue(e.key).len == 0)));
    if (stored) {
        row->Child(DlgGhostButton(cx, GStrL("api-delete"), e.confirmDelete ? Tr("Confirm deletion") : Tr("Delete key"),
                                  click(kRemoveKey), busy));
    }
    col->Child(row);
#else
    col->Child(DlgLine(cx, Tr("API key environment variable:"), 0, StrL("api-env"), e.key, DlgField::Underlined));
#endif
    if (e.status) {
        col->Child(DlgCaption(cx, e.status));
    }
    auto* test = DlgGhostButton(cx, GStrL("api-test"), Tr("Test connection"), click(kTest), busy);
    col->Child(DlgFooter(cx, Tr("Save"), click(kSave), click(kCancel), test, busy));
    if (e.focus) {
        gp::InputFocus(e.url, cx->app, cx->win);
        e.focus = false;
    }
    return e.translate ? col : DlgToolContent(cx, col, EditorTitle(), kEditorDx, click(kCancel));
}
