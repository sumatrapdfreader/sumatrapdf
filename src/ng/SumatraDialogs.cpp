/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's SumatraDialogs.cpp is only the advanced-print property sheet
// (step 14). This file is the two things every ported dialog needs: the
// portable message box (orig calls win32 MessageBoxW through base's MsgBox())
// as a gpui AlertDialog, and the one place the shell asks "is a dialog up?".

#include "gui/GpuiBridge.h"
#include "base/UITask.h"
#include "VirtKeys.h"

#include "gui/UIModels.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "Version.h"
#include "SumatraPDF.h"
#include "Commands.h"
#include "Translations.h"
#include "KeyboardHelp.h"
#include "HomePage.h"
#include "DocumentProperties.h"
#include "TabGroupsManage.h"
#include "Menu.h"
#include "ImageSaveCropResize.h"
#include "Screenshot.h"
#include "PdfTools.h"
#include "TextViewWnd.h"
#include "gui/AppShell.h"
#include "gui/ToolWindow.h"
#include "gui/PlatformFont.h"
#include "AIChatTypes.h"
#include "AIChatCommon.h"
#include "SelectionTranslate.h"
#include "ManualWindow.h"
#include "gui/DialogWidgets.h"
#include "resource.h"
#include "SumatraDialogs.h"

gp::El* IssueReportDialogBuild(MainWindow*, gp::Ctx*);
#include "shared/PdfToolsCommon.h"
#include "SignatureUI.h"

#include "SumatraLog.h"

struct MsgBoxDlg {
    MainWindow* win = nullptr;
    // ng: the tool window that was the active one when the box was raised: it
    // is drawn there, as orig's message box is owned by the window that asks
    ToolWindow* host = nullptr;
    bool visible = false;
    Str text;
    Str caption;
    // MsgBoxLabeled's buttons; empty: the flags' own
    Str okText;
    Str cancelText;
    uint flags = 0;
    Func1<int> onResult;
};

static MsgBoxDlg gMsgBox;

struct MsgBoxView {
    static void OnOk(MsgBoxView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(MsgBoxView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

static gp::Entity<MsgBoxView> gMsgBoxView;

static void FreeMsgBox() {
    str::Free(gMsgBox.text);
    gMsgBox.text = {};
    str::Free(gMsgBox.caption);
    gMsgBox.caption = {};
    str::FreePtr(&gMsgBox.okText);
    str::FreePtr(&gMsgBox.cancelText);
    gMsgBox.onResult = {};
}

// in a tool window that is still there
static bool MsgBoxInToolWindow() {
    return gMsgBox.visible && gMsgBox.host && ToolWindowIsLive(gMsgBox.host);
}

// the frame's message box; one in a tool window is that window's business
bool IsMsgBoxVisible() {
    return gMsgBox.visible && !MsgBoxInToolWindow();
}

// hands the caller the button that was pressed, exactly once
static void FinishMsgBox(int res) {
    if (!gMsgBox.visible) {
        return;
    }
    gMsgBox.visible = false;
    gMsgBox.host = nullptr;
    MainWindow* win = gMsgBox.win;
    Func1<int> onResult = gMsgBox.onResult;
    logf("MsgBox: result %d\n", res);
    FreeMsgBox();
    onResult.Call(res);
    AppShellInvalidate(win);
}

static int MsgBoxButtonKind() {
    return (int)(gMsgBox.flags & 0xf);
}

static void AcceptMsgBox() {
    int kind = MsgBoxButtonKind();
    bool isYesNo = kind == (int)MbYesNo || kind == (int)MbYesNoCancel;
    FinishMsgBox(isYesNo ? MbRetYes : MbRetOk);
}

void MsgBoxView::OnOk(MsgBoxView*, gp::Ctx* cx, const gp::ClickEvent*) {
    AcceptMsgBox();
    gp::Notify(cx);
}

static void CancelMsgBox() {
    int kind = MsgBoxButtonKind();
    bool isYesNo = kind == (int)MbYesNo || kind == (int)MbYesNoCancel;
    FinishMsgBox(isYesNo ? MbRetNo : MbRetCancel);
}

void MsgBoxView::OnCancel(MsgBoxView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CancelMsgBox();
    gp::Notify(cx);
}

// --- orig's system dialogs as gpui prompts ----------------------------------

// ng: orig asks with MessageBoxW and, for "Unsaved changes", a task dialog.
// On Windows gpui's prompt is that task dialog. Under the automation channel
// it is off, so a script gets the port's own dialogs, which it can answer.
// Elsewhere the port's dialogs are closer to orig's than an NSAlert.
static bool gNativeMsgBoxOff = false;

static bool NativeMsgBoxEnabled() {
    return OS_WIN && !gNativeMsgBoxOff && ToolWindowsAvailable();
}

void NativeMsgBoxSetEnabled(bool enabled) {
    gNativeMsgBoxOff = !enabled;
}

// orig's box is owned by the window that asks: the main window, or its tool
// window that was the active one
static gp::Window* NativePromptOwner(MainWindow* win) {
    if (ToolWindow* tw = ToolWindowActiveOf(win)) {
        if (gp::Window* gw = ToolWindowGpui(tw)) {
            return gw;
        }
    }
    return win->gpuiWin;
}

// what each prompt button stands for in orig's return value
constexpr int kNativePromptMaxButtons = 4;

struct NativePrompt {
    MainWindow* win = nullptr;
    Func1<int> onResult;
    gp::PromptButton buttons[kNativePromptMaxButtons];
    int results[kNativePromptMaxButtons]{};
    int n = 0;
    // the result when the prompt goes away unanswered
    int unanswered = 0;
};

struct NativePromptView {
    static void OnAnswer(NativePromptView*, gp::Ctx*, const gp::PromptResponse* r, int64_t arg);
};

static gp::Entity<NativePromptView> gNativePromptView;

static void NativePromptAdd(NativePrompt* p, gp::PromptButton b, int result) {
    p->buttons[p->n] = b;
    p->results[p->n] = result;
    p->n++;
}

void NativePromptView::OnAnswer(NativePromptView*, gp::Ctx*, const gp::PromptResponse* r, int64_t arg) {
    auto* p = (NativePrompt*)(intptr_t)arg;
    int res = r->ix >= 0 && r->ix < p->n ? p->results[r->ix] : p->unanswered;
    logf("NativePrompt: answer %d result %d\n", r->ix, res);
    MainWindow* win = p->win;
    Func1<int> onResult = p->onResult;
    delete p;
    onResult.Call(res);
    if (IsMainWindowValid(win)) {
        AppShellInvalidate(win);
    }
}

static void NativePromptShow(NativePrompt* p, gp::PromptLevel level, Str message, Str detail, Str title,
                             int defaultIx) {
    gp::Window* owner = NativePromptOwner(p->win);
    if (!gNativePromptView.IsValid()) {
        gNativePromptView = gp::EntityNewState<NativePromptView>(owner->app);
    }
    gp::PromptOptions opts;
    opts.title = ToGpui(title);
    opts.defaultIx = defaultIx;
    opts.rtl = trans::IsCurrLangRtl();
    gp::Listener onAnswer = gp::ListenTo(gNativePromptView, &NativePromptView::OnAnswer, (int64_t)(intptr_t)p);
    gp::WindowPrompt(owner, level, ToGpui(message), ToGpui(detail), p->buttons, p->n, onAnswer, &opts);
}

// a task dialog button's mnemonic, as MessageBoxW's &Yes / &No
static Str PromptMnemonic(Str label) {
    return fmt("&%s", label);
}

// MessageBoxW(owner, text, caption, flags); onResult gets its return value.
// The text is the content, not the bigger main instruction, as in a message box.
static void NativeMsgBox(MainWindow* win, Str text, Str caption, uint flags, Str okText, Str cancelText,
                         Func1<int> onResult) {
    auto* p = new NativePrompt();
    p->win = win;
    p->onResult = onResult;
    p->unanswered = MbRetCancel;
    uint kind = flags & 0xf;
    if (kind == MbYesNo || kind == MbYesNoCancel) {
        NativePromptAdd(p, gp::PromptButton::New(ToGpui(PromptMnemonic(Tr("Yes")))), MbRetYes);
        auto no = ToGpui(PromptMnemonic(Tr("No")));
        bool canDismiss = kind == MbYesNo && (flags & MbNoIsCancel);
        NativePromptAdd(p, canDismiss ? gp::PromptButton::Cancel(no) : gp::PromptButton::New(no), MbRetNo);
        if (kind == MbYesNoCancel) {
            NativePromptAdd(p, gp::PromptButton::Cancel(ToGpui(Tr("Cancel"))), MbRetCancel);
        }
    } else if (kind == MbOkCancel) {
        Str ok = len(okText) > 0 ? okText : Tr("OK");
        Str cancel = len(cancelText) > 0 ? cancelText : Tr("Cancel");
        NativePromptAdd(p, gp::PromptButton::Ok(ToGpui(ok)), MbRetOk);
        NativePromptAdd(p, gp::PromptButton::Cancel(ToGpui(cancel)), MbRetCancel);
    } else {
        // MB_OK: Esc closes the box, which a prompt allows for Cancel only
        NativePromptAdd(p, gp::PromptButton::Cancel(ToGpui(Tr("OK"))), MbRetOk);
        p->unanswered = MbRetOk;
    }
    gp::PromptLevel level = gp::PromptLevel::Info;
    uint icon = flags & 0xf0;
    if (icon == MbIconError) {
        level = gp::PromptLevel::Critical;
    } else if (icon == MbIconWarning) {
        level = gp::PromptLevel::Warning;
    }
    NativePromptShow(p, level, {}, text, caption, 0);
}

// orig's ShouldSaveAnnotationsDialog; onChoice gets a SaveChoice
static void NativeUnsavedDialog(MainWindow* win, Str fileName, Func1<int> onChoice) {
    auto* p = new NativePrompt();
    p->win = win;
    p->onResult = onChoice;
    // as orig: a dialog that could not be shown discards
    p->unanswered = (int)SaveChoice::Discard;
    NativePromptAdd(p, gp::PromptButton::New(ToGpui(Tr("&Save to existing PDF"))), (int)SaveChoice::SaveExisting);
    NativePromptAdd(p, gp::PromptButton::New(ToGpui(Tr("Save to &new PDF"))), (int)SaveChoice::SaveNew);
    NativePromptAdd(p, gp::PromptButton::New(ToGpui(Tr("&Discard changes"))), (int)SaveChoice::Discard);
    NativePromptAdd(p, gp::PromptButton::Cancel(ToGpui(Tr("&Cancel"))), (int)SaveChoice::Cancel);
    Str instr = fmt(Tr("Unsaved changes in '%s'").s, fileName);
    NativePromptShow(p, gp::PromptLevel::Info, instr, Tr("Save changes?"), Tr("Unsaved changes"), p->n - 1);
}

static void ShowMsgBox(MainWindow* win, Str text, Str caption, uint flags, Str okText, Str cancelText,
                       Func1<int> onResult) {
    // a second message box would drop the first one's answer on the floor
    if (gMsgBox.visible) {
        FinishMsgBox(MbRetCancel);
    }
    if (!win) {
        win = len(gWindows) > 0 ? gWindows[0] : nullptr;
    }
    if (!IsMainWindowValidAndNotClosing(win)) {
        logf("MsgBox: no window for '%s'\n", text);
        onResult.Call(MbRetCancel);
        return;
    }
    // orig's MessageBoxW, where the system's box can be shown
    if (NativeMsgBoxEnabled()) {
        logf("MsgBox (system): '%s' / '%s' flags 0x%x\n", caption, text, flags);
        NativeMsgBox(win, text, len(caption) > 0 ? caption : Str(kAppName), flags, okText, cancelText, onResult);
        return;
    }
    gMsgBox.win = win;
    gMsgBox.host = ToolWindowActiveOf(win);
    gMsgBox.text = str::Dup(text);
    gMsgBox.caption = str::Dup(len(caption) > 0 ? caption : Str(kAppName));
    gMsgBox.okText = str::Dup(okText);
    gMsgBox.cancelText = str::Dup(cancelText);
    gMsgBox.flags = flags;
    gMsgBox.onResult = onResult;
    gMsgBox.visible = true;
    DialogsTrackFrameDialog(IsMsgBoxVisible, [] { return gMsgBox.win; }, CancelMsgBox);
    logf("MsgBox: '%s' / '%s' flags 0x%x\n", caption, text, flags);
    AppShellInvalidate(win);
}

void MsgBox(MainWindow* win, Str text, Str caption, uint flags, Func1<int> onResult) {
    ShowMsgBox(win, text, caption, flags, {}, {}, onResult);
}

void MsgBoxLabeled(MainWindow* win, Str text, Str caption, uint flags, Str okText, Str cancelText,
                   Func1<int> onResult) {
    ShowMsgBox(win, text, caption, flags, okText, cancelText, onResult);
}

// orig's MessageBoxWarning (SumatraPDF.cpp): a warning box with just OK
void MessageBoxWarning(MainWindow* win, Str msg, Str title) {
    if (len(title) == 0) {
        title = Tr("Warning");
    }
    MsgBox(win, msg, title, MbOk | MbIconWarning);
}

static gp::El* MsgBoxEl(gp::Ctx* cx);

static gp::El* MsgBoxBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gMsgBox.visible || gMsgBox.win != win || MsgBoxInToolWindow()) {
        return nullptr;
    }
    return MsgBoxEl(cx);
}

gp::El* MsgBoxBuildInToolWindow(ToolWindow* tw, gp::Ctx* cx) {
    if (!MsgBoxInToolWindow() || gMsgBox.host != tw) {
        return nullptr;
    }
    return MsgBoxEl(cx);
}

// win32's message box keys: Enter and Space take the default button, Esc
// cancels, &Yes / &No answer to their letters; nothing else gets through
bool MsgBoxOnKeyInToolWindow(ToolWindow* tw, int vk, bool ctrl) {
    if (!MsgBoxInToolWindow() || gMsgBox.host != tw) {
        return false;
    }
    int kind = MsgBoxButtonKind();
    bool isYesNo = kind == (int)MbYesNo || kind == (int)MbYesNoCancel;
    if (vk == VK_RETURN || vk == VK_SPACE) {
        AcceptMsgBox();
    } else if (vk == VK_ESCAPE) {
        CancelMsgBox();
    } else if (isYesNo && !ctrl && (vk == 'Y' || vk == 'N')) {
        FinishMsgBox(vk == 'Y' ? MbRetYes : MbRetNo);
    }
    return true;
}

static gp::El* MsgBoxEl(gp::Ctx* cx) {
    if (!gMsgBoxView.IsValid()) {
        gMsgBoxView = gp::EntityNewState<MsgBoxView>(cx->app);
    }
    int kind = MsgBoxButtonKind();
    bool isYesNo = kind == (int)MbYesNo || kind == (int)MbYesNoCancel;
    bool showCancel = kind != (int)MbOk;
    Str okText = isYesNo ? Tr("Yes") : Tr("OK");
    Str cancelText = isYesNo ? Tr("No") : Tr("Cancel");
    if (len(gMsgBox.okText) > 0) {
        okText = gMsgBox.okText;
    }
    if (len(gMsgBox.cancelText) > 0) {
        cancelText = gMsgBox.cancelText;
    }

    gpc::AlertDialog* dlg = gpc::AlertDialog::New(cx)
                                ->Open(true)
                                ->Title(ToGpui(gMsgBox.caption))
                                ->Description(GpuiDup(cx->a, gMsgBox.text))
                                ->W(420)
                                ->OkText(ToGpui(okText))
                                ->CancelText(ToGpui(cancelText))
                                ->ShowCancel(showCancel)
                                ->OnOk(gp::ListenTo(gMsgBoxView, &MsgBoxView::OnOk))
                                ->OnCancel(gp::ListenTo(gMsgBoxView, &MsgBoxView::OnCancel))
                                ->OnClose(gp::ListenTo(gMsgBoxView, &MsgBoxView::OnCancel));
    const gp::Theme& th = gp::ThemeNow(cx->app);
    uint icon = gMsgBox.flags & 0xf0;
    if (icon == MbIconError) {
        dlg->Icon(gp::IconName::CircleX, th.danger);
    } else if (icon == MbIconWarning) {
        dlg->Icon(gp::IconName::TriangleAlert, th.warning);
    } else if (icon == MbIconQuestion) {
        dlg->Icon(gp::IconName::Info, th.primary);
    } else if (icon == MbIconInformation) {
        dlg->Icon(gp::IconName::Info, th.info);
    }
    return dlg->IntoEl(gp::WindowSize(cx->win));
}

// --- the shell's one entry point --------------------------------------------

// ng: orig's dialogs are windows the OS stacks; here each one is an element the
// shell adds to the frame, so the order below is the stacking order and a
// message box (which another dialog can raise) comes last.
// --- dialogs in windows of their own ----------------------------------------

struct DlgWindowEntry {
    ToolWindow* tw = nullptr;
    DlgWindowSpec spec;
    MainWindow* win = nullptr;
    // the content as laid out last frame
    gp::Bounds content{};
    // where a combo box's dropped list ends, 0 without one: the window is
    // at least that tall, since the list cannot hang over its edge
    float comboBottom = 0;
    float width = 0;
    // sized to its content and put where it belongs
    bool placed = false;
    bool sizePosted = false;
    // the client size last asked for. A window manager can refuse it; asking
    // again on every frame would only move the window.
    Size asked{};
};

static Vec<DlgWindowEntry*> gDlgWindows;

constexpr float kDlgWinPad = 12;
constexpr float kDlgWinGap = 12;
// until the first frame measured the content
constexpr int kDlgWinGuessDx = 448;
constexpr int kDlgWinGuessDy = 200;
// where the window is made, before its content was measured
constexpr int kDlgWinOffScreen = -32000;

static DlgWindowEntry* DlgWindowEntryOf(gp::Window* gw) {
    for (DlgWindowEntry* e : gDlgWindows) {
        if (gw && ToolWindowGpui(e->tw) == gw) {
            return e;
        }
    }
    return nullptr;
}

bool DlgWindowIsHost(gp::Ctx* cx) {
    return DlgWindowEntryOf(cx->win) != nullptr;
}

gp::Window* DlgWindowInputTarget(MainWindow* win) {
    DlgWindowEntry* active = nullptr;
    for (int i = len(gDlgWindows) - 1; i >= 0; i--) {
        DlgWindowEntry* e = gDlgWindows[i];
        if (e->win != win || !ToolWindowIsLive(e->tw) || !ToolWindowGpui(e->tw) || !ToolWindowIsVisible(e->tw)) {
            continue;
        }
        if (e->spec.modal) {
            return ToolWindowGpui(e->tw);
        }
        if (!active && ToolWindowIsActive(e->tw)) {
            active = e;
        }
    }
    return active ? ToolWindowGpui(active->tw) : nullptr;
}

// the window whose spec callback is running: a dialog with several windows
// (the PDF tools) tells from it which of them is meant
static ToolWindow* gDlgWindowCurrent = nullptr;

struct DlgWindowCurrentScope {
    ToolWindow* prev;

    explicit DlgWindowCurrentScope(ToolWindow* tw) : prev(gDlgWindowCurrent) { gDlgWindowCurrent = tw; }
    ~DlgWindowCurrentScope() { gDlgWindowCurrent = prev; }
    DlgWindowCurrentScope(const DlgWindowCurrentScope&) = delete;
    DlgWindowCurrentScope& operator=(const DlgWindowCurrentScope&) = delete;
};

ToolWindow* DlgWindowCurrent() {
    return gDlgWindowCurrent;
}

static void DlgWindowForget(DlgWindowEntry* e) {
    VecRemove(gDlgWindows, e);
    delete e;
}

static gp::El* DlgWindowBuild(MainWindow* owner, gp::Ctx* cx) {
    DlgWindowEntry* e = DlgWindowEntryOf(cx->win);
    if (!e || !e->spec.build) {
        return nullptr;
    }
    DlgWindowCurrentScope current(e->tw);
    return e->spec.build(owner, cx);
}

static bool DlgWindowOnKey(MainWindow*, gp::Ctx* cx, const gp::KeyEvent* ev) {
    DlgWindowEntry* e = DlgWindowEntryOf(cx->win);
    if (!e) {
        return false;
    }
    DlgWindowCurrentScope current(e->tw);
    // with nothing focused gpui has no capture phase: the key comes here
    if (e->spec.onKey && e->spec.onKey(e->win, (int)ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        return true;
    }
    if (ev->vk == VK_ESCAPE && !e->spec.closeOnEsc) {
        return true;
    }
    if (ToolWindowDialogKey(cx, ev, e->spec.close)) {
        return true;
    }
    bool editFocused = cx->win->input && cx->win->input->focused;
    if (ev->vk == VK_RETURN && !ev->ctrl && !ev->alt && !editFocused && e->spec.onEnter) {
        e->spec.onEnter();
        return true;
    }
    return false;
}

// Up / Down drive a dialog's list before the focused edit sees them
static bool DlgWindowOnCaptureKey(MainWindow*, gp::Ctx* cx, const gp::KeyEvent* ev) {
    DlgWindowEntry* e = DlgWindowEntryOf(cx->win);
    DlgWindowCurrentScope current(e ? e->tw : nullptr);
    if (e && e->spec.onKey && e->spec.onKey(e->win, (int)ev->vk, ev->ctrl, ev->shift, ev->alt)) {
        return true;
    }
    if (!e || !e->spec.onArrow || ev->ctrl || ev->alt || ev->shift || IsTrackedPopupOpen(cx)) {
        return false;
    }
    if (ev->vk != VK_UP && ev->vk != VK_DOWN) {
        return false;
    }
    bool editFocused = cx->win->input && cx->win->input->focused;
    return e->spec.onArrow(ev->vk == VK_UP ? -1 : 1, editFocused);
}

static void DlgWindowOnKeyUp(MainWindow*, gp::Ctx* cx, const gp::KeyEvent* ev) {
    DlgWindowEntry* e = DlgWindowEntryOf(cx->win);
    DlgWindowCurrentScope current(e ? e->tw : nullptr);
    if (e && e->spec.onKeyUp) {
        e->spec.onKeyUp(e->win, (int)ev->vk, ev->ctrl, ev->shift, ev->alt);
    }
}

// the main window of an unowned dialog closed and the layer gave the window
// to another one
static void DlgWindowOnOwnerClosed(MainWindow* newOwner) {
    for (DlgWindowEntry* e : gDlgWindows) {
        if (e->win == newOwner || ToolWindowOwner(e->tw) != newOwner) {
            continue;
        }
        e->win = newOwner;
        if (e->spec.onOwnerClosed) {
            e->spec.onOwnerClosed(newOwner);
        }
    }
}

// the close box, or the main window going
static void DlgWindowOnClosed(MainWindow*) {
    Vec<DlgWindowEntry*> entries = gDlgWindows;
    for (DlgWindowEntry* e : entries) {
        if (ToolWindowIsLive(e->tw)) {
            continue;
        }
        void (*close)() = e->spec.close;
        // the window is gone; its address still says which dialog it was
        DlgWindowCurrentScope current(e->tw);
        DlgWindowForget(e);
        if (close) {
            close();
        }
    }
}

static ToolWindowDesc DlgWindowDesc(const DlgWindowSpec& spec) {
    ToolWindowDesc desc = ToolWindowModalDesc(spec.name, spec.title);
    desc.modal = spec.modal ? ToolWinModal::Yes : ToolWinModal::No;
    desc.owner = (spec.modal || spec.owned) ? ToolWinOwner::Owned : ToolWinOwner::TopLevel;
    if (spec.resizable) {
        desc.resize = ToolWinResize::Resizable;
    }
    desc.build = DlgWindowBuild;
    desc.onKey = DlgWindowOnKey;
    desc.onCaptureKey = DlgWindowOnCaptureKey;
    if (spec.onKeyUp) {
        desc.onKeyUp = DlgWindowOnKeyUp;
    }
    if (spec.onOwnerClosed && !spec.modal && !spec.owned) {
        desc.onOwnerClosed = DlgWindowOnOwnerClosed;
    }
    desc.onClosed = DlgWindowOnClosed;
    return desc;
}

ToolWindow* DlgWindowOpen(const DlgWindowSpec& spec, MainWindow* win) {
    if (!ToolWindowsAvailable() || !IsMainWindowValidAndNotClosing(win)) {
        return nullptr;
    }
    // ng: gpui measures a layout only while it paints, so the window is made
    // off screen, and sized and centered once its first frame is known
    ToolWindowDesc desc = DlgWindowDesc(spec);
    int guessDx = spec.clientDx > 0 ? (int)spec.clientDx : kDlgWinGuessDx;
    Size outer = ToolWindowOuterSize(desc, win, Size(guessDx, kDlgWinGuessDy));
    ToolWindow* tw = ToolWindowOpen(desc, win, Rect(kDlgWinOffScreen, kDlgWinOffScreen, outer.dx, outer.dy));
    if (!tw) {
        return nullptr;
    }
    auto* e = new DlgWindowEntry();
    e->tw = tw;
    e->spec = spec;
    e->win = win;
    VecAppend(gDlgWindows, e);
    return tw;
}

// `win` is closing: close its dialogs now, while their close callbacks can
// still use it. The tool window layer reports a closed owner only later,
// from the ui task queue, after the MainWindow is deleted.
void DlgWindowsCloseFor(MainWindow* win) {
    Vec<DlgWindowEntry*> entries = gDlgWindows;
    for (DlgWindowEntry* e : entries) {
        if (!VecContains(gDlgWindows, e) || e->win != win) {
            continue;
        }
        // an unowned dialog moves to another main window instead
        bool moves = e->spec.onOwnerClosed && !e->spec.modal && !e->spec.owned && len(gWindows) > 1;
        if (moves) {
            continue;
        }
        ToolWindow* tw = e->tw;
        void (*close)() = e->spec.close;
        {
            DlgWindowCurrentScope current(tw);
            if (close) {
                close();
            }
        }
        // a close callback that left its window up
        if (VecContains(gDlgWindows, e)) {
            DlgWindowClose(&tw);
        }
    }
}

void DlgWindowClose(ToolWindow** tw) {
    if (!tw || !*tw) {
        return;
    }
    for (DlgWindowEntry* e : gDlgWindows) {
        if (e->tw == *tw) {
            DlgWindowForget(e);
            break;
        }
    }
    ToolWindowClose(*tw);
    *tw = nullptr;
}

// from the ui task queue: sizing a window renders it
static void DlgWindowFit(DlgWindowEntry* e) {
    if (!VecContains(gDlgWindows, e)) {
        return;
    }
    e->sizePosted = false;
    if (!ToolWindowIsLive(e->tw) || e->content.h <= 0 || !IsMainWindowValid(e->win)) {
        return;
    }
    Size client((int)(e->width + 0.5f), (int)(std::max(e->content.h, e->comboBottom) + 0.5f));
    if (e->placed) {
        if (client == e->asked) {
            return;
        }
        ToolWindowSetClientSize(e->tw, client);
    } else {
        e->placed = true;
        ToolWindowMove(e->tw, ToolWindowCenteredRect(DlgWindowDesc(e->spec), e->win, client));
    }
    e->asked = client;
    if (e->spec.resizable) {
        // the frame drags only sideways: the height is the content's
        ToolWindowSetMinClient(e->tw, Size((int)e->spec.minClientDx, client.dy));
        ToolWindowSetMaxClient(e->tw, Size(0, client.dy));
    }
}

static gp::El* DlgWindowFitTo(DlgWindowEntry* e, gp::Ctx* cx, gp::El* col, float width);

gp::El* DlgIntoEl(gp::Ctx* cx, gpc::Dialog* dlg) {
    DlgWindowEntry* e = DlgWindowEntryOf(cx->win);
    if (!e) {
        return dlg->IntoEl(gp::WindowSize(cx->win));
    }
    gp::El* col =
        gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Shrink0()->Pad(kDlgWinPad)->Gap(kDlgWinGap)->BoundsOut(&e->content);
    if (dlg->body) {
        col->Child(dlg->body);
    }
    gp::El* footer = dlg->footer;
    if (!footer) {
        // what a Dialog draws without a footer of its own
        const gp::component::DialogButtonProps& bp = dlg->buttonProps;
        footer = gp::Div(cx->a)->FlexRow()->W(gp::kFill)->ItemsCenter()->JustifyEnd()->Gap(8);
        if (bp.showCancel) {
            Str cancelText = bp.cancelText.len > 0 ? FromGpui(bp.cancelText) : Tr("Cancel");
            gp::Listener onCancel = bp.onCancel.IsValid() ? bp.onCancel : bp.onClose;
            footer->Child(DlgAccelEl(cx, gpc::Button::New(cx, GStrL("dlg-cancel"))->WithSize(gp::UiSize::Small),
                                     cancelText, onCancel));
        }
        Str okText = bp.okText.len > 0 ? FromGpui(bp.okText) : Tr("OK");
        footer->Child(DlgAccelEl(cx, gpc::Button::New(cx, GStrL("dlg-ok"))->Primary()->WithSize(gp::UiSize::Small),
                                 okText, bp.onOk));
    }
    col->Child(footer);
    return DlgWindowFitTo(e, cx, col, dlg->width);
}

// asks for the window to be `width` wide and as tall as `col` came out
static gp::El* DlgWindowFitTo(DlgWindowEntry* e, gp::Ctx* cx, gp::El* col, float width) {
    gp::WinSize ws = gp::WindowSize(cx->win);
    // once placed, a resizable window is as wide as the user left it
    if (e->spec.resizable && e->placed) {
        if (e->spec.onResized && std::abs(ws.dipW - e->width) >= 1) {
            e->spec.onResized(ws.dipW);
        }
        width = ws.dipW;
    }
    e->width = width;
    constexpr float kComboListMargin = 4;
    float comboBottom = DialogComboListBottom(cx->win);
    e->comboBottom = comboBottom > 0 ? comboBottom + kComboListMargin : 0;
    float fitDy = std::max(e->content.h, e->comboBottom);
    bool fits = e->placed && std::abs(ws.dipH - fitDy) < 1 && std::abs(ws.dipW - e->width) < 1;
    if (!fits && !e->sizePosted) {
        e->sizePosted = true;
        if (e->content.h <= 0) {
            // the bounds are this frame's; come back when it was laid out
            ToolWindowInvalidate(e->tw);
        }
        uitask::Post(MkFunc0(DlgWindowFit, e), "DlgWindowFit");
    }
    return gp::Div(cx->a)->FlexCol()->SizeFull()->Child(col);
}

float DlgWinTextDx(gp::Ctx* cx, Str label, float fontPx) {
    TempStr noAmp = str::ReplaceTemp(label, StrL("&"), StrL(""));
    if (cx && cx->win && cx->win->paint.pa && len(noAmp) > 0 && fontPx > 0) {
        return gp::MeasureText(&cx->win->paint, ToGpui(noAmp), fontPx, 0).w;
    }
    DlgWindowEntry* e = cx ? DlgWindowEntryOf(cx->win) : nullptr;
    int dpi = std::max(e ? AppShellWindowDpi(e->win) : 96, 96);
    int dx = PlatformFontMeasureText(GetDefaultGuiFont(), noAmp).dx;
    float dips = (float)dx * 96.f / (float)dpi;
    if (fontPx > 0 && kDlgWinFontPx > 0) {
        dips *= fontPx / kDlgWinFontPx;
    }
    return dips;
}

gp::El* DlgWinContent(gp::Ctx* cx, gp::El* col) {
    DlgWindowEntry* e = DlgWindowEntryOf(cx->win);
    if (!e) {
        return col;
    }
    gp::El* box = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Shrink0()->BoundsOut(&e->content)->Child(col);
    return DlgWindowFitTo(e, cx, box, e->spec.clientDx);
}

gp::El* DialogsBuild(MainWindow* win, gp::Ctx* cx) {
    if (gp::El* e = UnsavedAnnotationsDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SavePathDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = GoToPageDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = RenameStripGroupDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = AddFavoriteDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = CustomizeToolbarDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = FindInFilesBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ManageStampsDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = OpenFromUrlDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SumatraPDFWebDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = PropertiesDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = AboutDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = TabGroupsDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = Caj2pdfDownloadDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = CustomAISettingsBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = GetPasswordDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = CustomZoomDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ConfigureViewDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SlideshowDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ChangeScrollbarDialogBuild(win, cx)) {
        return e;
    }
#if OS_DARWIN
    if (gp::El* e = FileAssociationsDialogBuild(win, cx)) {
        return e;
    }
#endif
    if (gp::El* e = ChangeLanguageDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ChangeThemeDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ChangeColorDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = BrightnessContrastDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SignatureDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = PDFScriptDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = IssueReportDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = InverseSearchDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = EbookSettingsDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SettingsDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = AdvancedSettingsDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ConfigureRestrictedUseDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = PageGridDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SignDocumentDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = PdfToolDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ImageEditWindowBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SetScreenshotHotkeyDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = KeyboardHelpBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = AIChatNotInstalledDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = SelectionTranslateDialogBuild(win, cx)) {
        return e;
    }
    if (gp::El* e = ManualOverlayBuild(win, cx)) {
        return e;
    }
    return MsgBoxBuild(win, cx);
}

static bool DialogKeysElsewhere(MainWindow* win);

// orig's dialogs with a list let Up / Down drive it from anywhere in the dialog
bool DialogsOnArrowKey(MainWindow* win, int dir, bool editFocused) {
    if (DialogKeysElsewhere(win)) {
        return false;
    }
    if (ConfigureRestrictedUseMoveSelection(dir)) {
        return true;
    }
    if (CustomZoomMoveSelection(dir)) {
        return true;
    }
    if (ChangeScrollbarMoveSelection(dir)) {
        return true;
    }
    if (ChangeThemeMoveSelection(dir)) {
        return true;
    }
    // Up/Down from the search box move the list, like the command palette
    // (ChangeLanguageWnd::OnKeyDown, AdvancedSettingsWnd::HandleUpDownKey);
    // from anywhere else they are the focused control's
    if (!editFocused) {
        return false;
    }
    if (ChangeLanguageMoveSelection(dir)) {
        return true;
    }
    return AdvancedSettingsMoveSelection(dir);
}

// a dialog drawn inside its main window (tool windows off: wasm, plugin mode)
// stays "visible" after that window is gone, blocking every window's shortcuts
struct FrameDialog {
    bool (*isFrameVisible)();
    MainWindow* (*owner)();
    void (*close)();
};
static Vec<FrameDialog> gFrameDialogs;

// called by a dialog each time it shows; remembered once
void DialogsTrackFrameDialog(bool (*isFrameVisible)(), MainWindow* (*owner)(), void (*close)()) {
    for (FrameDialog& d : gFrameDialogs) {
        if (d.isFrameVisible == isFrameVisible && d.owner == owner && d.close == close) {
            return;
        }
    }
    VecAppend(gFrameDialogs, FrameDialog{isFrameVisible, owner, close});
}

// `win` is closing: close the dialogs drawn inside it while they can still use it
void DialogsCloseFrameDialogsFor(MainWindow* win) {
    for (int i = 0; i < len(gFrameDialogs); i++) {
        FrameDialog d = gFrameDialogs[i];
        if (d.isFrameVisible() && d.owner() == win) {
            d.close();
        }
    }
}

// Every dialog drawn in a frame is up in another window: orig's dialogs are
// modal only to their owner, so win keeps its keys. Dialogs that don't track
// their owner keep every window's keys.
static bool DialogKeysElsewhere(MainWindow* win) {
    if (IsManualOverlayVisible() || IsAIChatNotInstalledDialogVisible() || IsSavePathDialogVisible()) {
        return false;
    }
    bool elsewhere = false;
    for (FrameDialog& d : gFrameDialogs) {
        if (!d.isFrameVisible()) {
            continue;
        }
        if (d.owner() == win) {
            return false;
        }
        elsewhere = true;
    }
    return elsewhere;
}

static bool MsgBoxUpIn(MainWindow* win) {
    return IsMsgBoxVisible() && gMsgBox.win == win;
}

DialogAccels DialogsAccelTable(MainWindow* win) {
    if (DialogKeysElsewhere(win)) {
        return DialogAccels::All;
    }
    // Only the properties window and its children use the edit table
    if (IsPropertiesDialogVisible()) {
        return DialogAccels::Edit;
    }
    bool any = IsMsgBoxVisible() || IsManualOverlayVisible() || IsAIChatNotInstalledDialogVisible() ||
               IsSelectionTranslateDialogVisible() || IsAboutWindowVisible() || IsAddFavoriteDialogVisible() ||
               IsCustomizeToolbarDialogVisible() || IsFindInFilesVisible() || IsManageStampsDialogVisible() ||
               IsOpenFromUrlDialogVisible() || IsSumatraPDFWebDialogVisible() || IsGoToPageDialogVisible() ||
               IsTabGroupsDialogVisible() || IsCustomAISettingsVisible() || IsGetPasswordDialogVisible() ||
               IsSlideshowDialogVisible() || IsCustomZoomDialogVisible() || IsConfigureViewDialogVisible() ||
               IsChangeScrollbarDialogVisible() || IsChangeLanguageDialogVisible() || IsChangeThemeDialogVisible() ||
               IsChangeColorDialogVisible() || IsBrightnessContrastDialogVisible() || IsSignatureDialogVisible() ||
               IsPDFScriptDialogVisible() || IsInverseSearchDialogVisible() || IsSignDocumentDialogVisible() ||
               IsPdfToolDialogVisible() || IsImageEditWindowVisible() || IsSetScreenshotHotkeyDialogVisible() ||
               IsEbookSettingsDialogVisible() || IsSettingsDialogVisible() || IsAdvancedSettingsDialogVisible() ||
               IsConfigureRestrictedUseDialogVisible() || IsPageGridDialogVisible() || IsKeyboardHelpVisible() ||
               IsUnsavedAnnotationsDialogVisible() || IsSavePathDialogVisible() || IsRenameStripGroupDialogVisible() ||
               IsCaj2pdfDownloadDialogVisible();
#if OS_DARWIN
    any = any || IsFileAssociationsDialogVisible();
#endif
    return any ? DialogAccels::None : DialogAccels::All;
}

bool DialogsOnKeyDown(MainWindow* win, int vk, bool ctrl, bool shift, bool alt) {
    if (DialogKeysElsewhere(win)) {
        return false;
    }
    bool noMods = !ctrl && !shift && !alt;
    // win32's message box: &Yes / &No answer to their letters
    if (MsgBoxUpIn(win)) {
        int kind = MsgBoxButtonKind();
        bool isYesNo = kind == (int)MbYesNo || kind == (int)MbYesNoCancel;
        if (isYesNo && !ctrl && (vk == 'Y' || vk == 'N')) {
            FinishMsgBox(vk == 'Y' ? MbRetYes : MbRetNo);
            return true;
        }
        return false;
    }
    if (IsManualOverlayVisible()) {
        return ManualOverlayOnKey(vk, ctrl, shift, alt);
    }
    if (IsSelectionTranslateDialogVisible()) {
        if (vk == 'W' && ctrl && !alt) {
            CloseSelectionTranslateDialog();
            return true;
        }
        return false;
    }
    // orig's WndProcAbout: Ctrl + C copies the about info
    if (IsAboutWindowVisible()) {
        if (vk == 'C' && ctrl) {
            CopyAboutInfoToClipboard(win);
            return true;
        }
        return false;
    }
    if (IsImageEditWindowVisible()) {
        return ImageEditOnKeyDown(win, vk, ctrl);
    }
    if (IsKeyboardHelpVisible()) {
        return KeyboardHelpOnKeyDown(vk);
    }
    // Page Up / Page Down skip the edit accelerator table; send next/prev page
    // (PdfDeletePageDialog::PreTranslate)
    if (IsPdfToolDialogVisible() && PdfToolDialogIsPagesKind() && noMods && (vk == VK_NEXT || vk == VK_PRIOR)) {
        ExecuteCmd(win, vk == VK_NEXT ? (int)CmdGoToNextPage : (int)CmdGoToPrevPage);
        return true;
    }
    return false;
}

// Enter outside a text field: orig's default button
bool DialogsOnEnter(MainWindow* win) {
    if (DialogKeysElsewhere(win)) {
        return false;
    }
    if (MsgBoxUpIn(win)) {
        AcceptMsgBox();
        return true;
    }
    if (SelectionTranslateOnEnter()) {
        return true;
    }
    if (IsCustomZoomDialogVisible()) {
        CustomZoomOk();
        return true;
    }
    if (IsConfigureViewDialogVisible()) {
        ConfigureViewApply();
        return true;
    }
    if (IsChangeScrollbarDialogVisible()) {
        ChangeScrollbarOk();
        return true;
    }
#if OS_DARWIN
    if (IsFileAssociationsDialogVisible()) {
        FileAssociationsOk();
        return true;
    }
#endif
    if (IsChangeLanguageDialogVisible()) {
        ChangeLanguageOk();
        return true;
    }
    if (IsChangeThemeDialogVisible()) {
        ChangeThemeOk();
        return true;
    }
    if (PdfToolDialogOnEnter()) {
        return true;
    }
    if (ConfigureRestrictedUseOnEnter()) {
        return true;
    }
    return AdvancedSettingsOnEnter();
}

// --- the "Download caj2pdf" dialog ------------------------------------------

// ng: orig's task dialog from inside the load. A gpui frame can't wait, so the
// answer goes to onDone and the caller loads again, like the password dialog.
struct Caj2pdfDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    bool dontAskAgain = false;
    Func1<Caj2pdfDownloadDialogResult*> onDone;
};

static Caj2pdfDlg gCaj2pdf;
static ToolWindow* gCaj2pdfTw = nullptr;
constexpr float kCaj2pdfDlgDx = 400;

struct Caj2pdfView {
    static void OnDownload(Caj2pdfView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(Caj2pdfView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnDontAsk(Caj2pdfView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

static gp::Entity<Caj2pdfView> gCaj2pdfView;

// the dialog in the frame; a window of its own is not the frame's business
bool IsCaj2pdfDownloadDialogVisible() {
    return gCaj2pdf.visible && !gCaj2pdfTw;
}

static Str Caj2pdfDlgTitle() {
    return Tr("Download caj2pdf");
}

static void FinishCaj2pdfDialog(bool download) {
    if (!gCaj2pdf.visible) {
        return;
    }
    gCaj2pdf.visible = false;
    DlgWindowClose(&gCaj2pdfTw);
    MainWindow* win = gCaj2pdf.win;
    Caj2pdfDownloadDialogResult res;
    res.download = download;
    res.dontAskAgain = gCaj2pdf.dontAskAgain;
    Func1<Caj2pdfDownloadDialogResult*> onDone = gCaj2pdf.onDone;
    gCaj2pdf.onDone = {};
    logf("Caj2pdfDownloadDialog: download %d, don't ask again %d\n", (int)download, (int)res.dontAskAgain);
    onDone.Call(&res);
    AppShellInvalidate(win);
}

void CloseCaj2pdfDownloadDialog() {
    FinishCaj2pdfDialog(false);
}

void ShowCaj2pdfDownloadDialog(MainWindow* win, Func1<Caj2pdfDownloadDialogResult*> onDone) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        Caj2pdfDownloadDialogResult res;
        onDone.Call(&res);
        return;
    }
    CloseCaj2pdfDownloadDialog();
    gCaj2pdf.win = win;
    gCaj2pdf.dontAskAgain = false;
    gCaj2pdf.onDone = onDone;
    gCaj2pdf.visible = true;
    DialogsTrackFrameDialog(IsCaj2pdfDownloadDialogVisible, [] { return gCaj2pdf.win; }, CloseCaj2pdfDownloadDialog);
    DlgWindowSpec spec;
    spec.name = "caj2pdf-download";
    spec.title = Caj2pdfDlgTitle;
    spec.build = Caj2pdfDownloadDialogBuild;
    spec.close = CloseCaj2pdfDownloadDialog;
    spec.clientDx = kCaj2pdfDlgDx;
    gCaj2pdfTw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

void Caj2pdfView::OnDownload(Caj2pdfView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FinishCaj2pdfDialog(true);
    gp::Notify(cx);
}

void Caj2pdfView::OnCancel(Caj2pdfView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FinishCaj2pdfDialog(false);
    gp::Notify(cx);
}

void Caj2pdfView::OnDontAsk(Caj2pdfView*, gp::Ctx* cx, const gp::ClickEvent*) {
    gCaj2pdf.dontAskAgain = !gCaj2pdf.dontAskAgain;
    gp::Notify(cx);
    AppShellInvalidate(gCaj2pdf.win);
}

gp::El* Caj2pdfDownloadDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gCaj2pdf.visible || gCaj2pdf.win != win) {
        return nullptr;
    }
    if (gCaj2pdfTw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gCaj2pdfView.IsValid()) {
        gCaj2pdfView = gp::EntityNewState<Caj2pdfView>(cx->app);
    }
    gp::Listener onDownload = gp::ListenTo(gCaj2pdfView, &Caj2pdfView::OnDownload);
    gp::Listener onCancel = gp::ListenTo(gCaj2pdfView, &Caj2pdfView::OnCancel);
    DlgSetDefault(cx, onDownload);

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(DlgCaption(cx, Tr("Opening CAJ files needs the caj2pdf converter")));
    gp::El* box = DlgAccelEl(cx, gpc::Checkbox::New(cx, GStrL("caj2pdf-dont-ask"))->Checked(gCaj2pdf.dontAskAgain),
                             Tr("Do&n't ask again"), gp::ListenTo(gCaj2pdfView, &Caj2pdfView::OnDontAsk));
    col->Child(gp::Div(cx->a)
                   ->FlexRow()
                   ->ItemsCenter()
                   ->W(gp::kFill)
                   ->H(kToolDlgRowDy)
                   ->Shrink0()
                   ->PadX(kToolDlgPadDx)
                   ->Child(box->Font(kToolDlgTextFontPx)));
    col->Child(DlgFooter(cx, Tr("&Download caj2pdf"), onDownload, onCancel));
    return DlgToolContent(cx, col, Caj2pdfDlgTitle(), kCaj2pdfDlgDx, onCancel);
}

// --- the "Unsaved changes" dialog -------------------------------------------

// ng: orig asks with a win32 TASKDIALOG whose four buttons are the four
// choices. A gpui AlertDialog has two, so this is a component::Dialog with a
// footer of its own; same buttons, same order, Cancel the default.
struct UnsavedDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    Str fileName; // owned
    Func1<int> onChoice;
};

static UnsavedDlg gUnsaved;

struct UnsavedView {
    static void OnSaveExisting(UnsavedView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnSaveNew(UnsavedView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnDiscard(UnsavedView* self, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(UnsavedView* self, gp::Ctx* cx, const gp::ClickEvent*);
};

static gp::Entity<UnsavedView> gUnsavedView;

bool IsUnsavedAnnotationsDialogVisible() {
    return gUnsaved.visible;
}

static void FinishUnsaved(SaveChoice choice) {
    if (!gUnsaved.visible) {
        return;
    }
    gUnsaved.visible = false;
    Func1<int> onChoice = gUnsaved.onChoice;
    gUnsaved.onChoice = {};
    str::Free(gUnsaved.fileName);
    gUnsaved.fileName = {};
    AppShellInvalidate(gUnsaved.win);
    onChoice.Call((int)choice);
}

void UnsavedView::OnSaveExisting(UnsavedView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FinishUnsaved(SaveChoice::SaveExisting);
    gp::Notify(cx);
}

void UnsavedView::OnSaveNew(UnsavedView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FinishUnsaved(SaveChoice::SaveNew);
    gp::Notify(cx);
}

void UnsavedView::OnDiscard(UnsavedView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FinishUnsaved(SaveChoice::Discard);
    gp::Notify(cx);
}

void UnsavedView::OnCancel(UnsavedView*, gp::Ctx* cx, const gp::ClickEvent*) {
    FinishUnsaved(SaveChoice::Cancel);
    gp::Notify(cx);
}

void ShowUnsavedAnnotationsDialog(MainWindow* win, Str fileName, Func1<int> onChoice) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        onChoice.Call((int)SaveChoice::Cancel);
        return;
    }
    if (gUnsaved.visible) {
        FinishUnsaved(SaveChoice::Cancel);
    }
    // orig's task dialog, where the system's can be shown
    if (NativeMsgBoxEnabled()) {
        logf("ShowUnsavedAnnotationsDialog (system): '%s'\n", fileName);
        NativeUnsavedDialog(win, fileName, onChoice);
        return;
    }
    gUnsaved.win = win;
    gUnsaved.fileName = str::Dup(fileName);
    gUnsaved.onChoice = onChoice;
    gUnsaved.visible = true;
    DialogsTrackFrameDialog(
        IsUnsavedAnnotationsDialogVisible, [] { return gUnsaved.win; }, [] { FinishUnsaved(SaveChoice::Cancel); });
    logf("ShowUnsavedAnnotationsDialog: '%s'\n", fileName);
    AppShellInvalidate(win);
}

gp::El* UnsavedAnnotationsDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gUnsaved.visible || gUnsaved.win != win) {
        return nullptr;
    }
    if (!gUnsavedView.IsValid()) {
        gUnsavedView = gp::EntityNewState<UnsavedView>(cx->app);
    }
    const gp::Theme& th = gp::ThemeNow(cx->app);
    gp::El* body = gp::Div(cx->a)->FlexCol()->Gap(6)->W(gp::kFill);
    TempStr instr = fmt(Tr("Unsaved changes in '%s'").s, gUnsaved.fileName);
    body->Child(gp::TextEl(cx->a, GpuiDup(cx->a, instr))->Font(14)->Bold()->Fg(th.foreground)->Wrap());
    body->Child(gp::TextEl(cx->a, ToGpui(Tr("Save changes?")))->Font(13)->Fg(th.mutedFg));

    auto button = [&](Str id, Str label, bool primary, gp::Listener onClick) {
        gpc::Button* b = gpc::Button::New(cx, GpuiDup(cx->a, id))->WithSize(gp::UiSize::Small);
        if (primary) {
            b->Primary();
        }
        return DlgAccelEl(cx, b, label, onClick);
    };
    // one button per row: the four labels do not fit side by side in a dialog
    gp::El* footer = gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Gap(6);
    footer->Child(button(StrL("unsaved-existing"), Tr("&Save to existing PDF"), false,
                         gp::ListenTo(gUnsavedView, &UnsavedView::OnSaveExisting)));
    footer->Child(button(StrL("unsaved-new"), Tr("Save to &new PDF"), false,
                         gp::ListenTo(gUnsavedView, &UnsavedView::OnSaveNew)));
    footer->Child(button(StrL("unsaved-discard"), Tr("&Discard changes"), false,
                         gp::ListenTo(gUnsavedView, &UnsavedView::OnDiscard)));
    footer->Child(
        button(StrL("unsaved-cancel"), Tr("&Cancel"), true, gp::ListenTo(gUnsavedView, &UnsavedView::OnCancel)));

    return gpc::Dialog::New(cx)
        ->Open(true)
        ->Title(ToGpui(Tr("Unsaved changes")))
        ->Body(body)
        ->W(420)
        ->Footer(footer)
        ->OnClose(gp::ListenTo(gUnsavedView, &UnsavedView::OnCancel))
        ->IntoEl(gp::WindowSize(cx->win));
}

// orig gives every dialog closeOnEsc; the message box answers Cancel
bool DialogsOnEscape(MainWindow* win) {
    if (DialogKeysElsewhere(win)) {
        return false;
    }
    if (MsgBoxUpIn(win)) {
        CancelMsgBox();
        return true;
    }
    // orig's task dialog: TDF_ALLOW_DIALOG_CANCELLATION, Esc is Cancel
    if (IsUnsavedAnnotationsDialogVisible()) {
        FinishUnsaved(SaveChoice::Cancel);
        return true;
    }
    // orig's manual window has no closeOnEsc: only Ctrl + W and F1 close it
    if (IsManualOverlayVisible()) {
        ManualOverlayOnKey(VK_ESCAPE, false, false, false);
        return true;
    }
    if (IsAIChatNotInstalledDialogVisible()) {
        CloseAIChatNotInstalledDialog();
        return true;
    }
    if (IsSelectionTranslateDialogVisible()) {
        CloseSelectionTranslateDialog();
        return true;
    }
    if (IsAboutWindowVisible()) {
        CloseAboutWindow();
        return true;
    }
    if (IsPropertiesDialogVisible()) {
        DeletePropertiesWindow(win);
        return true;
    }
    if (IsAddFavoriteDialogVisible()) {
        CloseAddFavoriteDialog();
        return true;
    }
    if (IsCustomizeToolbarDialogVisible()) {
        CloseCustomizeToolbarDialog();
        return true;
    }
    if (IsFindInFilesVisible()) {
        CloseFindInFiles();
        return true;
    }
    if (IsManageStampsDialogVisible()) {
        CloseManageStampsDialog();
        return true;
    }
    if (IsOpenFromUrlDialogVisible()) {
        CloseOpenFromUrlDialog();
        return true;
    }
    if (IsSumatraPDFWebDialogVisible()) {
        CloseSumatraPDFWebDialog();
        return true;
    }
    if (IsGoToPageDialogVisible()) {
        CloseGoToPageDialog();
        return true;
    }
    if (IsRenameStripGroupDialogVisible()) {
        CloseRenameStripGroupDialog();
        return true;
    }
    if (IsTabGroupsDialogVisible()) {
        CloseTabGroupsDialog();
        return true;
    }
    if (IsCaj2pdfDownloadDialogVisible()) {
        CloseCaj2pdfDownloadDialog();
        return true;
    }
    if (IsCustomAISettingsVisible()) {
        CloseCustomAISettings();
        return true;
    }
    if (IsGetPasswordDialogVisible()) {
        CloseGetPasswordDialog();
        return true;
    }
    if (IsCustomZoomDialogVisible()) {
        CloseCustomZoomDialog();
        return true;
    }
    if (IsConfigureViewDialogVisible()) {
        CloseConfigureViewDialog();
        return true;
    }
    if (IsSlideshowDialogVisible()) {
        CloseSlideshowDialog();
        return true;
    }
    if (IsChangeScrollbarDialogVisible()) {
        CloseChangeScrollbarDialog();
        return true;
    }
#if OS_DARWIN
    if (IsFileAssociationsDialogVisible()) {
        CloseFileAssociationsDialog();
        return true;
    }
#endif
    if (IsChangeLanguageDialogVisible()) {
        CloseChangeLanguageDialog();
        return true;
    }
    if (IsChangeThemeDialogVisible()) {
        CloseChangeThemeDialog();
        return true;
    }
    if (IsChangeColorDialogVisible()) {
        CloseChangeColorDialog();
        return true;
    }
    if (IsBrightnessContrastDialogVisible()) {
        CloseBrightnessContrastDialog();
        return true;
    }
    if (IsSignatureDialogVisible()) {
        CloseSignatureDialog();
        return true;
    }
    if (IsPDFScriptDialogVisible()) {
        ClosePDFScriptDialog();
        return true;
    }
    if (IsInverseSearchDialogVisible()) {
        CloseInverseSearchDialog();
        return true;
    }
    if (IsSignDocumentDialogVisible()) {
        CloseSignDocumentDialog(win);
        return true;
    }
    if (IsPdfToolDialogVisible()) {
        // Esc ends a drag rather than closing the dialog (MergePdfWnd::OnKey)
        if (!PdfToolDialogEndDrag()) {
            ClosePdfToolDialog();
        }
        return true;
    }
    if (IsImageEditWindowVisible()) {
        ImageEditOnEscape();
        return true;
    }
    if (IsSetScreenshotHotkeyDialogVisible()) {
        CloseSetScreenshotHotkeyDialog();
        return true;
    }
    if (IsEbookSettingsDialogVisible()) {
        // orig: closeOnEsc = gSettings->escToExit
        if (gSettings->escToExit) {
            CloseEbookSettingsDialog();
        }
        return true;
    }
    if (IsSettingsDialogVisible()) {
        CloseSettingsDialog();
        return true;
    }
    if (IsAdvancedSettingsDialogVisible()) {
        AdvancedSettingsOnEscape();
        return true;
    }
    if (IsConfigureRestrictedUseDialogVisible()) {
        CloseConfigureRestrictedUseDialog();
        return true;
    }
    if (IsPageGridDialogVisible()) {
        ClosePageGridDialog();
        return true;
    }
    if (IsKeyboardHelpVisible()) {
        CloseKeyboardHelp();
        return true;
    }
    return false;
}

//--- the redrawn dialogs' pieces, laid out as orig's NewDlg*() do

constexpr float kDlgCaptionPadDy = 14;

gp::El* DlgFieldRow(gp::Ctx* cx) {
    return gp::Div(cx->a)->FlexRow()->ItemsCenter()->W(gp::kFill)->H(kToolDlgRowDy)->Shrink0()->Gap(kToolDlgGapDx);
}

gp::El* DlgFieldLabel(gp::Ctx* cx, Str s, float dx) {
    gp::El* t =
        gp::TextEl(cx->a, GpuiDup(cx->a, s))->Font(kToolDlgTextFontPx)->Fg(ToGpui(ThemeWindowTextDisabledColor()));
    gp::El* box = gp::Div(cx->a)->Shrink0()->Child(t);
    if (dx > 0) {
        box->W(dx);
    }
    return box;
}

// the app font is the labels' family, a size smaller
float DlgFieldLabelDx(gp::Ctx* cx, Str s) {
    return DlgWinTextDx(cx, s, (float)kToolDlgTextFontPx);
}

gp::El* DlgSectionHeader(gp::Ctx* cx, Str s) {
    return gp::Div(cx->a)
        ->FlexRow()
        ->ItemsCenter()
        ->H(kToolDlgRowDy)
        ->Shrink0()
        ->Child(
            gp::TextEl(cx->a, GpuiDup(cx->a, s))->Font(kToolDlgMetaFontPx)->Fg(ToGpui(ThemeWindowTextDisabledColor())));
}

gp::El* DlgSection(gp::Ctx* cx) {
    return gp::Div(cx->a)->FlexCol()->W(gp::kFill)->Shrink0()->PadX(kToolDlgPadDx)->PadY(kToolDlgFilesPadDy);
}

gp::El* DlgCheck(gp::Ctx* cx, Str id, Str label, bool checked, gp::Listener onClick, DlgCheckKind kind, bool disabled) {
    gp::Str gid = GpuiDup(cx->a, id);
    if (kind == DlgCheckKind::Radio) {
        gpc::Radio* r = gpc::Radio::New(cx, gid)->Checked(checked)->Disabled(disabled)->WithSize(gp::UiSize::Small);
        return DlgAccelEl(cx, r, label, onClick, disabled)->Font(kToolDlgTextFontPx);
    }
    gpc::Checkbox* c = gpc::Checkbox::New(cx, gid)->Checked(checked)->Disabled(disabled);
    return DlgAccelEl(cx, c, label, onClick, disabled)->Font(kToolDlgTextFontPx);
}

// muted text over the line it describes, cut with ... when too long
gp::El* DlgCaption(gp::Ctx* cx, Str s) {
    gp::El* t = gp::TextEl(cx->a, GpuiDup(cx->a, s))
                    ->Font(kToolDlgTextFontPx)
                    ->Fg(ToGpui(ThemeWindowTextDisabledColor()))
                    ->Truncate()
                    ->MinW(0);
    return gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->PadT(kDlgCaptionPadDy)->PadX(kToolDlgPadDx)->Child(t);
}

// a line: `label` muted in a column `labelDx` wide (0: its own width), then
// `edit` in the larger font. The caller adds what goes after the field
gp::El* DlgLine(gp::Ctx* cx, Str label, float labelDx, Str id, gp::InputState* edit, DlgField kind) {
    gp::El* row = gp::Div(cx->a)
                      ->FlexRow()
                      ->ItemsCenter()
                      ->W(gp::kFill)
                      ->H(kToolDlgLineDy)
                      ->Shrink0()
                      ->PadX(kToolDlgPadDx)
                      ->Gap(kToolDlgGapDx);
    if (len(label) > 0) {
        Color colMuted = ThemeWindowTextDisabledColor();
        gp::El* t = DlgAccelText(cx, DlgAccelInput(cx, label, edit))->Font(kToolDlgTextFontPx)->Fg(ToGpui(colMuted));
        gp::El* box = gp::Div(cx->a)->Shrink0()->Child(t);
        if (labelDx > 0) {
            box->W(labelDx);
        }
        row->Child(box);
    }
    gp::El* field;
    if (kind == DlgField::Plain) {
        field = gpc::Input::New(cx, GpuiDup(cx->a, id), edit)
                    ->Appearance(false)
                    ->WithSize(gp::UiSize::Small)
                    ->W(gp::kFill)
                    ->IntoEl()
                    ->Font(kToolDlgQueryFontPx);
    } else {
        bool masked = kind == DlgField::Password;
        field = DlgUnderlineInput(cx, GpuiDup(cx->a, id), edit, kToolDlgQueryFontPx, ThemeEdgeColor(), masked);
    }
    row->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(field));
    return row;
}

// `extra` (a quiet button) at the left, Cancel and the one filled action at
// the right
gp::El* DlgFooter(gp::Ctx* cx, Str okLabel, gp::Listener onOk, gp::Listener onCancel, gp::El* extra, bool okDisabled) {
    gp::El* row = gp::Div(cx->a)
                      ->FlexRow()
                      ->ItemsCenter()
                      ->W(gp::kFill)
                      ->Shrink0()
                      ->PadX(kToolDlgPadDx)
                      ->PadY(kToolDlgFootPadDy)
                      ->Gap(kToolDlgGapDx);
    if (extra) {
        row->Child(extra);
    }
    row->Child(gp::Div(cx->a)->Flex1());
    // no onCancel: only the action, as orig's NewDlgFooter() without a cancel button
    if (onCancel.fn != 0) {
        row->Child(gpc::Button::New(cx, GStrL("dlg-cancel"))
                       ->Label(ToGpui(Tr("Cancel")))
                       ->Outline()
                       ->WithSize(gp::UiSize::Small)
                       ->OnClick(onCancel)
                       ->IntoEl());
    }
    row->Child(DlgFilledButton(cx, GStrL("dlg-ok"), okLabel, onOk, okDisabled));
    return row;
}

constexpr float kDlgListInsetDx = 8;
constexpr float kDlgListRadius = 4;
constexpr int kDlgListSelShift = 28;

gp::El* DlgListRow(gp::Ctx* cx, Str id, Str text, bool selected, gp::Listener onClick, Str meta) {
    gp::El* row = gp::Div(cx->a)
                      ->FlexRow()
                      ->W(gp::kFill)
                      ->H(kDlgListRowDy)
                      ->Shrink0()
                      ->ItemsCenter()
                      ->PadX(kDlgListInsetDx)
                      ->Radius(kDlgListRadius)
                      ->PathClick(GpuiDup(cx->a, id))
                      ->OnClick(onClick);
    if (selected) {
        row->Bg(ToGpui(AccentColor(ThemeWindowControlBackgroundColor(), kDlgListSelShift)));
    }
    row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, text))
                   ->Font(kToolDlgTextFontPx)
                   ->Fg(ToGpui(ThemeWindowTextColor()))
                   ->Truncate()
                   ->Flex1()
                   ->MinW(0));
    if (len(meta) > 0) {
        row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, meta))
                       ->Font(kToolDlgTextFontPx)
                       ->Fg(ToGpui(ThemeWindowTextDisabledColor()))
                       ->Shrink0());
    }
    return row;
}

// the list padded as orig's NewDlgListBox
gp::El* DlgListBox(gp::Ctx* cx, gp::El* list) {
    return gp::Div(cx->a)
        ->W(gp::kFill)
        ->Shrink0()
        ->PadX(kToolDlgPadDx - kDlgListInsetDx)
        ->PadY(kToolDlgFilesPadDy)
        ->Child(list);
}

// `col` in its own window (DlgWindowOpen), else in a card over the frame
gp::El* DlgToolContent(gp::Ctx* cx, gp::El* col, Str title, float dx, gp::Listener onCancel) {
    col->Bg(ToGpui(ThemeWindowControlBackgroundColor()));
    if (DlgWindowIsHost(cx)) {
        return DlgWinContent(cx, col);
    }
    return DlgFrameCard(cx, col, title, dx, onCancel);
}

// a dialog drawn over the frame (no window of its own, e.g. Wasm): `col` under
// the title as the whole card. gpui's own header and button row would pad it
// and add a default OK button
gp::El* DlgFrameCard(gp::Ctx* cx, gp::El* col, Str title, float dx, gp::Listener onClose) {
    constexpr float kTitleFontPx = 15;
    constexpr float kTitlePadT = 14;
    gp::El* titleEl = gp::TextEl(cx->a, GpuiDup(cx->a, title))
                          ->Font(kTitleFontPx)
                          ->Semibold()
                          ->Fg(ToGpui(ThemeWindowTextColor()))
                          ->Truncate()
                          ->MinW(0);
    gp::El* card = gp::Div(cx->a)
                       ->FlexCol()
                       ->W(gp::kFill)
                       ->MinH(0)
                       ->Bg(ToGpui(ThemeWindowControlBackgroundColor()))
                       ->Child(gp::Div(cx->a)
                                   ->FlexRow()
                                   ->W(gp::kFill)
                                   ->Shrink0()
                                   ->PadT(kTitlePadT)
                                   ->PadX(kToolDlgPadDx)
                                   ->Child(titleEl))
                       ->Child(col);
    return gpc::Dialog::New(cx)->Open(true)->Surface(card)->W(dx)->OnClose(onClose)->IntoEl(gp::WindowSize(cx->win));
}

#if OS_WIN
// the predefined window class atoms a DLGITEMTEMPLATE can name
enum {
    kAtomButton = 0x0080,
    kAtomStatic = 0x0082,
    kAtomComboBox = 0x0085,
};

// ng: orig loads IDD_PROPSHEET_PRINT_ADVANCED from its .rc. This port has no
// resource compiler, so the DLGTEMPLATE is built in memory: same controls, same
// ids, same dialog units as orig's resource. It also replaces orig's
// GetRtLDlgTemplate() hack: for an RTL UI the extended style is simply set here.
struct PrintAdvancedTemplate {
    u8 buf[1024];
    int pos = 0;
    int nItems = 0;

    void Align() {
        while (pos & 3) {
            Write(nullptr, 1);
        }
    }

    void Write(const void* data, int n) {
        ReportIf(pos + n > dimofi(buf));
        if (pos + n > dimofi(buf)) {
            return;
        }
        if (data) {
            memcpy(buf + pos, data, (size_t)n);
        }
        pos += n;
    }

    void U16(int v) {
        u16 v16 = (u16)v;
        Write(&v16, 2);
    }

    void U32(u32 v) { Write(&v, 4); }

    void Sz(const WCHAR* s) {
        int n = s ? (int)wcslen(s) : 0;
        Write(s, (n + 1) * 2);
    }

    void Item(u32 style, int x, int y, int cx, int cy, int id, int atom) {
        Align();
        U32(style | WS_CHILD | WS_VISIBLE);
        U32(0);
        U16(x);
        U16(y);
        U16(cx);
        U16(cy);
        U16(id);
        U16(0xFFFF);
        U16(atom);
        U16(0); // the text is set in WM_INITDIALOG, as orig does
        U16(0); // no creation data
        nItems++;
    }
};

static DLGTEMPLATE* BuildPrintAdvancedTemplate() {
    PrintAdvancedTemplate t;
    u32 style = DS_SETFONT | DS_MODALFRAME | DS_FIXEDSYS | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    t.U32(style);
    t.U32(IsUIRtl() ? (WS_EX_LAYOUTRTL | WS_EX_RTLREADING) : 0);
    int cditPos = t.pos;
    t.U16(0); // patched with nItems below
    t.U16(0);
    t.U16(0);
    t.U16(292);
    t.U16(223);
    t.U16(0); // no menu
    t.U16(0); // default dialog class
    t.Sz(L"Advanced");
    t.U16(8); // DS_SETFONT: point size and typeface
    t.Sz(L"MS Shell Dlg");

    u32 radio = BS_AUTORADIOBUTTON | WS_TABSTOP;
    u32 check = BS_AUTOCHECKBOX | WS_TABSTOP;
    t.Item(BS_GROUPBOX, 7, 7, 278, 52, IDC_SECTION_PRINT_RANGE, kAtomButton);
    t.Item(radio | WS_GROUP, 14, 18, 264, 9, IDC_PRINT_RANGE_ALL, kAtomButton);
    t.Item(radio, 14, 31, 264, 9, IDC_PRINT_RANGE_EVEN, kAtomButton);
    t.Item(radio, 14, 44, 264, 9, IDC_PRINT_RANGE_ODD, kAtomButton);
    t.Item(BS_GROUPBOX, 7, 62, 278, 65, IDC_SECTION_PRINT_SCALE, kAtomButton);
    t.Item(radio | WS_GROUP, 14, 74, 264, 9, IDC_PRINT_SCALE_SHRINK, kAtomButton);
    t.Item(radio, 14, 87, 264, 9, IDC_PRINT_SCALE_FIT, kAtomButton);
    t.Item(radio, 14, 100, 264, 9, IDC_PRINT_SCALE_NONE, kAtomButton);
    t.Item(radio, 14, 113, 264, 9, IDC_PRINT_SCALE_STRETCH, kAtomButton);
    t.Item(check | WS_GROUP, 7, 133, 278, 10, IDC_PRINT_CENTER_HORIZONTALLY, kAtomButton);
    t.Item(check, 7, 146, 278, 10, IDC_PRINT_PAPER_SOURCE_BY_SIZE, kAtomButton);
    t.Item(check, 7, 159, 278, 10, IDC_PRINT_PER_PAGE_PAPER_SIZE, kAtomButton);
    t.Item(check, 7, 172, 278, 10, IDC_PRINT_AUTO_ROTATE, kAtomButton);
    t.Item(SS_LEFT, 7, 188, 72, 9, IDC_PRINT_ROTATE_LABEL, kAtomStatic);
    t.Item(CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 82, 186, 90, 60, IDC_PRINT_ROTATE, kAtomComboBox);
    t.Item(SS_LEFT, 7, 204, 72, 9, IDC_PRINT_ORIENTATION_LABEL, kAtomStatic);
    t.Item(CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 82, 202, 90, 60, IDC_PRINT_ORIENTATION, kAtomComboBox);
    t.Item(SS_LEFT, 182, 188, 103, 9, IDC_PRINT_ALIGN_LABEL, kAtomStatic);
    t.Item(CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 182, 202, 103, 60, IDC_PRINT_ALIGN, kAtomComboBox);

    u16 cdit = (u16)t.nItems;
    memcpy(t.buf + cditPos, &cdit, sizeof(cdit));
    return (DLGTEMPLATE*)MemDup(nullptr, t.buf, (size_t)t.pos);
}

void PrintAdvancedInitDlg(HWND) {}

// the template must outlive the property sheet: kept until the next call
void PrintAdvancedSetPage(PROPSHEETPAGE* psp) {
    static ScopedMem<DLGTEMPLATE> dlgTemplate;
    dlgTemplate.Set(BuildPrintAdvancedTemplate());
    psp->dwFlags |= PSP_DLGINDIRECT;
    psp->pResource = dlgTemplate.Get();
}
#endif
