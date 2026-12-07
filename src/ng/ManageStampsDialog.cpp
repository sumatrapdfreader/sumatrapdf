/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's ManageStampsDialog.cpp is a WS_POPUPWINDOW with a VirtListBox of
// the custom stamps, Text / Color fields and the buttons that edit the list.
// Here it is the same layout of gpui elements, in a window of its own where the
// platform has one, else in a card over the frame. The list's logic is shared
// (ManageStampsModel in AppSettings).

#include "gui/GpuiBridge.h"

#include "gui/Dpi.h"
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
#include "Commands.h"
#include "gui/AppShell.h"
#include "gui/DialogWidgets.h"
#include "gui/ToolWindow.h"
#include "shared/PdfToolsCommon.h"
#include "SumatraDialogs.h"

constexpr float kStampsDlgDx = 460;
constexpr int kStampsListLines = 8;

struct ManageStampsDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    ManageStampsModel* m = nullptr;
    float scrollY = 0;
    gp::InputState* editText = nullptr;
    gp::InputState* editColor = nullptr;
};

static ManageStampsDlg gStampsDlg;

struct ManageStampsView {
    static void OnOk(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnAdd(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnUpdate(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnRemove(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnMoveUp(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnMoveDown(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnRowClick(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx);
    static void OnScroll(ManageStampsView*, gp::Ctx* cx, const gp::ScrollEvent* ev);
};

static gp::Entity<ManageStampsView> gStampsDlgView;

// orig's modal window, where the platform can have one (DlgWindowOpen); null: a
// dialog in the frame
static ToolWindow* gStampsDlgTw = nullptr;

// the dialog in the frame; a window of its own is not the frame's business
bool IsManageStampsDialogVisible() {
    return gStampsDlg.visible && !gStampsDlgTw;
}

static gp::Window* ManageStampsHost() {
    if (gStampsDlgTw) {
        return ToolWindowGpui(gStampsDlgTw);
    }
    return gStampsDlg.win ? gStampsDlg.win->gpuiWin : nullptr;
}

static void FreeInput(gp::Window* host, gp::InputState** input) {
    if (host && *input) {
        gp::InputBlur(*input, host->app, host);
    }
    delete *input;
    *input = nullptr;
}

void CloseManageStampsDialog() {
    if (!gStampsDlg.visible) {
        return;
    }
    gStampsDlg.visible = false;
    MainWindow* win = gStampsDlg.win;
    // blur the window that holds the fields before freeing them
    gp::Window* host = ManageStampsHost();
    FreeInput(host, &gStampsDlg.editText);
    FreeInput(host, &gStampsDlg.editColor);
    DlgWindowClose(&gStampsDlgTw);
    delete gStampsDlg.m;
    gStampsDlg.m = nullptr;
    AppShellInvalidate(win);
}

// the fields show the selected stamp
static void SyncFields() {
    ManageStampsModel* m = gStampsDlg.m;
    bool hasSel = m->sel >= 0 && m->sel < len(m->items);
    gp::InputSetValue(gStampsDlg.editText, ToGpui(hasSel ? m->items[m->sel].text : Str{}));
    gp::InputSetValue(gStampsDlg.editColor, ToGpui(hasSel ? m->items[m->sel].color : Str{}));
}

// after the model changed
static void Changed() {
    float viewDy = kStampsListLines * kDlgListRowDy;
    ManageStampsModel* m = gStampsDlg.m;
    if (m->sel >= 0) {
        gStampsDlg.scrollY = DialogScrollToRow(gStampsDlg.scrollY, m->sel, len(m->items), kDlgListRowDy, viewDy);
    }
    AppShellInvalidate(gStampsDlg.win);
    if (gStampsDlgTw) {
        ToolWindowInvalidate(gStampsDlgTw);
    }
}

static TempStr FieldTemp(gp::InputState* e) {
    return InputTextTemp(e);
}

static void ManageStampsOk() {
    ManageStampsApply(gStampsDlg.m);
    CloseManageStampsDialog();
}

// Up / Down move the list's selection
static bool ManageStampsOnArrow(int dir, bool) {
    if (!gStampsDlg.visible) {
        return false;
    }
    ManageStampsModel* m = gStampsDlg.m;
    int n = len(m->items);
    if (n == 0) {
        return false;
    }
    int sel = m->sel < 0 ? 0 : m->sel + dir;
    m->sel = std::clamp(sel, 0, n - 1);
    SyncFields();
    Changed();
    return true;
}

void ManageStampsView::OnOk(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManageStampsOk();
    gp::Notify(cx);
}

void ManageStampsView::OnCancel(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseManageStampsDialog();
    gp::Notify(cx);
}

void ManageStampsView::OnAdd(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManageStampsAdd(gStampsDlg.m, FieldTemp(gStampsDlg.editText), FieldTemp(gStampsDlg.editColor));
    Changed();
    gp::Notify(cx);
}

void ManageStampsView::OnUpdate(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManageStampsUpdate(gStampsDlg.m, FieldTemp(gStampsDlg.editText), FieldTemp(gStampsDlg.editColor));
    Changed();
    gp::Notify(cx);
}

void ManageStampsView::OnRemove(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManageStampsRemove(gStampsDlg.m);
    SyncFields();
    Changed();
    gp::Notify(cx);
}

void ManageStampsView::OnMoveUp(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManageStampsMove(gStampsDlg.m, -1);
    Changed();
    gp::Notify(cx);
}

void ManageStampsView::OnMoveDown(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*) {
    ManageStampsMove(gStampsDlg.m, 1);
    Changed();
    gp::Notify(cx);
}

void ManageStampsView::OnRowClick(ManageStampsView*, gp::Ctx* cx, const gp::ClickEvent*, int64_t idx) {
    gStampsDlg.m->sel = (int)idx;
    SyncFields();
    Changed();
    gp::Notify(cx);
}

void ManageStampsView::OnScroll(ManageStampsView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    gStampsDlg.scrollY = ev->offsetY;
    gp::Notify(cx);
    AppShellInvalidate(gStampsDlg.win);
}

static Str ManageStampsDlgTitle() {
    return Tr("Manage Stamps");
}

static gp::InputState* NewInput(MainWindow* win) {
    auto* input = new gp::InputState();
    input->focus = gp::FocusHandleNew(win->gpuiWin ? win->gpuiWin->app : nullptr);
    return input;
}

void ShowManageStampsDialog(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    CloseManageStampsDialog();
    gStampsDlg.win = win;
    gStampsDlg.m = new ManageStampsModel();
    ManageStampsInit(gStampsDlg.m);
    gStampsDlg.scrollY = 0;
    gStampsDlg.editText = NewInput(win);
    gStampsDlg.editColor = NewInput(win);
    SyncFields();
    gStampsDlg.visible = true;
    DialogsTrackFrameDialog(IsManageStampsDialogVisible, [] { return gStampsDlg.win; }, CloseManageStampsDialog);
    DlgWindowSpec spec;
    spec.name = "managestamps";
    spec.title = ManageStampsDlgTitle;
    spec.modal = true;
    spec.build = ManageStampsDialogBuild;
    spec.close = CloseManageStampsDialog;
    spec.onArrow = ManageStampsOnArrow;
    spec.clientDx = kStampsDlgDx;
    gStampsDlgTw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

static gp::El* StampsButton(gp::Ctx* cx, Str id, Str label,
                            void (*fn)(ManageStampsView*, gp::Ctx*, const gp::ClickEvent*), bool enabled) {
    return DlgGhostButton(cx, GpuiDup(cx->a, id), label, gp::ListenTo(gStampsDlgView, fn), !enabled);
}

static gp::El* StampsField(gp::Ctx* cx, Str label, float labelDx, gp::Str id, gp::InputState* edit) {
    gp::El* row = DlgFieldRow(cx);
    row->Child(DlgFieldLabel(cx, label, labelDx));
    gp::El* field = DlgUnderlineInput(cx, id, edit, kToolDlgTextFontPx, ThemeEdgeColor());
    row->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(field));
    return row;
}

// orig's layout: the list | Move Up, Move Down, Remove; the Text and Color
// fields; the hint; then Add Update ... Cancel OK
gp::El* ManageStampsDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gStampsDlg.visible || gStampsDlg.win != win) {
        return nullptr;
    }
    if (gStampsDlgTw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gStampsDlgView.IsValid()) {
        gStampsDlgView = gp::EntityNewState<ManageStampsView>(cx->app);
    }
    ManageStampsModel* m = gStampsDlg.m;
    bool hasSel = m->sel >= 0 && m->sel < len(m->items);
    gp::Listener onOk = gp::ListenTo(gStampsDlgView, &ManageStampsView::OnOk);
    gp::Listener onCancel = gp::ListenTo(gStampsDlgView, &ManageStampsView::OnCancel);
    DlgSetDefault(cx, onOk);

    gp::El* list = gp::Div(cx->a)
                       ->Id(GStrL("stamps-list"))
                       ->Role(gp::AccessibilityRole::List)
                       ->FlexCol()
                       ->W(gp::kFill)
                       ->H(kStampsListLines * kDlgListRowDy)
                       ->Shrink0()
                       ->ScrollY(gStampsDlg.scrollY)
                       ->ScrollFromPath()
                       ->OnScroll(gp::ListenTo(gStampsDlgView, &ManageStampsView::OnScroll));
    for (int i = 0; i < len(m->items); i++) {
        list->Child(DlgListRow(cx, fmt("stamps-row-%d", i), m->items[i].text, i == m->sel,
                               gp::ListenTo(gStampsDlgView, &ManageStampsView::OnRowClick, (intptr_t)i),
                               m->items[i].color));
    }

    gp::El* actions = gp::Div(cx->a)->FlexCol()->Shrink0()->Gap(4);
    actions->Child(
        StampsButton(cx, StrL("stamps-up"), Tr("Move Up"), &ManageStampsView::OnMoveUp, ManageStampsCanMove(m, -1)));
    actions->Child(StampsButton(cx, StrL("stamps-down"), Tr("Move Down"), &ManageStampsView::OnMoveDown,
                                ManageStampsCanMove(m, 1)));
    actions->Child(gp::Div(cx->a)->H(kToolDlgGapDx));
    actions->Child(StampsButton(cx, StrL("stamps-remove"), Tr("Remove"), &ManageStampsView::OnRemove, hasSel));

    gp::El* lists = gp::Div(cx->a)
                        ->FlexRow()
                        ->W(gp::kFill)
                        ->Shrink0()
                        ->Gap(kToolDlgGapDx)
                        ->PadL(kToolDlgPadDx - 8)
                        ->PadR(kToolDlgPadDx)
                        ->PadY(kToolDlgFootPadDy);
    lists->Child(gp::Div(cx->a)->Flex1()->MinW(0)->Child(DlgListBox(cx, list)));
    lists->Child(actions);

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(lists);

    float labelDx = std::max(DlgFieldLabelDx(cx, Tr("Text:")), DlgFieldLabelDx(cx, Tr("Color:")));
    gp::El* section = DlgSection(cx);
    section->Child(StampsField(cx, Tr("Text:"), labelDx, GStrL("stamps-text"), gStampsDlg.editText));
    section->Child(StampsField(cx, Tr("Color:"), labelDx, GStrL("stamps-color"), gStampsDlg.editColor));
    col->Child(section);

    Str hint = Tr("\\n starts a new line. ${date}, ${time} and ${user} are filled in when the stamp is placed.");
    col->Child(gp::Div(cx->a)
                   ->FlexRow()
                   ->W(gp::kFill)
                   ->Shrink0()
                   ->PadX(kToolDlgPadDx)
                   ->PadY(4)
                   ->Child(gp::TextEl(cx->a, GpuiDup(cx->a, hint))
                               ->Font(kToolDlgTextFontPx)
                               ->Fg(ToGpui(ThemeWindowTextDisabledColor()))
                               ->Wrap()
                               ->Flex1()
                               ->MinW(0)));

    gp::El* footer = gp::Div(cx->a)
                         ->FlexRow()
                         ->ItemsCenter()
                         ->W(gp::kFill)
                         ->Shrink0()
                         ->PadX(kToolDlgPadDx)
                         ->PadY(kToolDlgFootPadDy)
                         ->Gap(kToolDlgGapDx);
    footer->Child(StampsButton(cx, StrL("stamps-add"), Tr("Add"), &ManageStampsView::OnAdd, true));
    footer->Child(StampsButton(cx, StrL("stamps-update"), Tr("Update"), &ManageStampsView::OnUpdate, hasSel));
    footer->Child(gp::Div(cx->a)->Flex1());
    footer->Child(gpc::Button::New(cx, GStrL("dlg-cancel"))
                      ->Label(ToGpui(Tr("Cancel")))
                      ->Outline()
                      ->WithSize(gp::UiSize::Small)
                      ->OnClick(onCancel)
                      ->IntoEl());
    footer->Child(DlgFilledButton(cx, GStrL("dlg-ok"), Tr("OK"), onOk));
    col->Child(footer);
    return DlgToolContent(cx, col, ManageStampsDlgTitle(), kStampsDlgDx, onCancel);
}

// -dbg-control TestManageStamps: does to the open dialog what its fields and
// buttons do, then reports the stamps ("closed" when it is not up)
TempStr ManageStampsDialogTestTemp(Str action, Str arg1, Str arg2) {
    if (!gStampsDlg.visible) {
        return str::DupTemp(StrL("closed\n"));
    }
    ManageStampsModel* m = gStampsDlg.m;
    if (str::Eq(action, StrL("select"))) {
        int idx = -1;
        str::Parse(arg1, "%d", &idx);
        m->sel = idx >= 0 && idx < len(m->items) ? idx : -1;
        SyncFields();
    } else if (str::Eq(action, StrL("add")) || str::Eq(action, StrL("update"))) {
        // the fields as typed, then the button
        gp::InputSetValue(gStampsDlg.editText, ToGpui(arg1));
        gp::InputSetValue(gStampsDlg.editColor, ToGpui(arg2));
        if (str::Eq(action, StrL("add"))) {
            ManageStampsAdd(m, FieldTemp(gStampsDlg.editText), FieldTemp(gStampsDlg.editColor));
        } else {
            ManageStampsUpdate(m, FieldTemp(gStampsDlg.editText), FieldTemp(gStampsDlg.editColor));
        }
    } else if (str::Eq(action, StrL("remove"))) {
        ManageStampsRemove(m);
        SyncFields();
    } else if (str::Eq(action, StrL("up"))) {
        ManageStampsMove(m, -1);
    } else if (str::Eq(action, StrL("down"))) {
        ManageStampsMove(m, 1);
    } else if (str::Eq(action, StrL("ok"))) {
        ManageStampsOk();
        return str::DupTemp(StrL("closed\n"));
    } else if (str::Eq(action, StrL("cancel"))) {
        CloseManageStampsDialog();
        return str::DupTemp(StrL("closed\n"));
    }
    Changed();
    return ManageStampsStateTemp(m);
}
