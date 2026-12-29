/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

// The plain-text viewer behind Show PDF Info, Show Document Table Of Contents,
// Show Errors and -list-printers. Like orig, this is a separate top-level
// window containing a read-only multi-line editor.

#include "gui/GpuiBridge.h"
#include "base/UITask.h"
#include <atomic>

#include "MainWindow.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "TextViewWnd.h"

#include "SumatraLog.h"
#include "Translations.h"

struct TextViewView {
    gp::InputState text;
    // the optional checkbox row under the text (Show Errors)
    bool hasOption = false;
    Str titleKey;
    Str optionKey;
    bool optionChecked = false;
    void (*onOptionChanged)(bool checked) = nullptr;

    static gp::El* Render(TextViewView* self, gp::Ctx* cx);
    static void OnKey(TextViewView* self, gp::Ctx* cx, const gp::KeyEvent* ev);
    static void OnOption(TextViewView* self, gp::Ctx* cx, const gp::ClickEvent* ev);
};

static gp::Entity<TextViewView> gTextViewView;
static gp::Window* gTextViewWin = nullptr;
// Render threads can check the active view without touching the GPUI window.
static std::atomic<TextViewKind> gTextViewKind{TextViewKind::Closed};

enum class TextViewReset {
    KeepWindow,
    CloseWindow,
};

static void ResetTextView(TextViewReset reset) {
    gp::Window* window = gTextViewWin;
    gp::App* app = window ? window->app : AppShellGetApp();
    gTextViewWin = nullptr;
    gTextViewKind = TextViewKind::Closed;
    if (reset == TextViewReset::CloseWindow && window && window->running) {
        gp::AppQuit(window);
    }
    if (app && gTextViewView.IsValid()) {
        gp::EntityDrop(app, gTextViewView.id);
    }
    gTextViewView = {};
}

static bool IsTextViewWindowVisible() {
    if (gTextViewWin && gTextViewWin->running) {
        return true;
    }
    ResetTextView(TextViewReset::KeepWindow);
    return false;
}

bool IsTextViewWindowVisible(TextViewKind kind) {
    return gTextViewKind == kind && (!uitask::IsMainUIThread() || IsTextViewWindowVisible());
}

void TextViewLanguageChanged() {
    if (!IsTextViewWindowVisible()) return;
    auto* view = gTextViewView.Get(gTextViewWin->app);
    gp::AppSetTitle(gTextViewWin, ToGpui(Tr(view->titleKey)));
    gp::AppInvalidate(gTextViewWin);
}

void SetTextViewWindowText(Str text) {
    if (!IsTextViewWindowVisible()) {
        return;
    }
    TextViewView* view = gTextViewView.Get(gTextViewWin->app);
    if (!view) {
        return;
    }
    gp::InputSetValue(&view->text, ToGpui(text));
    gp::AppInvalidate(gTextViewWin);
}

void CloseTextViewWindow() {
    ResetTextView(TextViewReset::CloseWindow);
}

gp::El* TextViewView::Render(TextViewView* self, gp::Ctx* cx) {
    cx->win->input = &self->text;
    gp::WinSize size = gp::WindowSize(cx->win);
    const gp::Theme& theme = gp::ThemeNow(cx->app);
    // the checkbox row under the text takes this much of the window's height
    constexpr float kOptionRowDy = 32;
    float editorDy = self->hasOption ? size.dipH - kOptionRowDy : size.dipH;
    gp::El* editor =
        EditStyle(
            cx,
            // wrapped, as orig's edit does
            gpc::Textarea::New(cx, GStrL("text-view"), &self->text)->H(editorDy)->SoftWrap(true)->Readonly()->IntoEl(),
            &self->text, EditLook::Frame)
            ->Mono();
    gp::El* root = gp::Div(cx->a)->SizeFull()->FlexCol()->Bg(theme.tokens.background)->Child(editor);
    if (self->hasOption) {
        gp::El* check = gpc::Checkbox::New(cx, GStrL("text-view-option"))
                            ->Label(ToGpui(Tr(self->optionKey)))
                            ->Checked(self->optionChecked)
                            ->OnClick(gp::ListenTo(gTextViewView, &TextViewView::OnOption))
                            ->IntoEl();
        root->Child(gp::Div(cx->a)->H(kOptionRowDy)->FlexRow()->ItemsCenter()->Pad(6)->Child(check));
    }
    return root;
}

void TextViewView::OnOption(TextViewView* self, gp::Ctx* cx, const gp::ClickEvent*) {
    self->optionChecked = !self->optionChecked;
    if (self->onOptionChanged) {
        self->onOptionChanged(self->optionChecked);
    }
    gp::AppInvalidate(cx->win);
}

void TextViewView::OnKey(TextViewView*, gp::Ctx* cx, const gp::KeyEvent* ev) {
    if (ev->down && ev->vk == gp::KeyEscape) {
        // Keep this entity alive until the key listener returns. The next
        // visibility check or ShowTextInWindow call releases it.
        gp::AppQuit(cx->win);
    }
}

void ShowTextInWindow(MainWindow* win, Str titleKey, Str text, const TextWindowOption* option, TextViewKind kind) {
    if (win && !IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    gp::App* app = AppShellGetApp();
    if (!app) {
        return;
    }
    CloseTextViewWindow();

    gTextViewView = gp::EntityNew<TextViewView>(app);
    TextViewView* view = gTextViewView.Get(app);
    view->text.kind = gp::InputKind::Textarea;
    view->text.mode.kind = gp::LayoutModeKind::PlainText;
    view->text.mode.tabSize = 4;
    view->text.softWrap = true;
    view->text.readonly = true;
    gp::InputSetValue(&view->text, ToGpui(text));
    if (option) {
        view->hasOption = true;
        view->optionKey = option->labelKey;
        view->optionChecked = option->checked;
        view->onOptionChanged = option->onChanged;
    }

    view->titleKey = titleKey;
    gTextViewWin = gp::KitOpenWindow(app, ToGpui(Tr(titleKey)), 800, 600, gTextViewView.id, gp::WinOpts{});
    if (!gTextViewWin) {
        ResetTextView(TextViewReset::KeepWindow);
        return;
    }
    gTextViewKind = kind;
    gp::WindowOnKey(gTextViewWin, gp::ListenTo(gTextViewView, &TextViewView::OnKey));
    logf("ShowTextInWindow: '%s', %d bytes\n", titleKey, len(text));
}

void ShowTextInWindowDialog(Str titleKey, Str text) {
    ShowTextInWindow(nullptr, titleKey, text);
}

void ShowSelectedTextWindow(MainWindow* win, Str titleKey, Str text) {
    if (IsTextViewWindowVisible(TextViewKind::SelectedText)) {
        SetTextViewWindowText(text);
        // the same window shows selected and recognized text
        gTextViewView.Get(gTextViewWin->app)->titleKey = titleKey;
        gp::AppSetTitle(gTextViewWin, ToGpui(Tr(titleKey)));
        gp::WindowActivateInApp(gTextViewWin);
        return;
    }
    ShowTextInWindow(win, titleKey, text, nullptr, TextViewKind::SelectedText);
}

TempStr SelectedTextWindowTextTemp() {
    if (!IsTextViewWindowVisible(TextViewKind::SelectedText)) {
        return {};
    }
    TextViewView* view = gTextViewView.Get(gTextViewWin->app);
    return view ? str::DupTemp(FromGpui(gp::InputValue(&view->text))) : TempStr{};
}
