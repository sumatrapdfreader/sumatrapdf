/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: orig's CustomizeToolbarDialog.cpp is a WS_POPUPWINDOW with two
// VirtListBoxes (the buttons that can be added, the toolbar's) and the buttons
// that move entries between them. Here it is the same layout of gpui elements,
// in a window of its own where the platform has one, else in a card over the
// frame. The lists' logic is shared (CustomizeToolbarModel in ToolbarCommon).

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
#include "CommandAvailability.h"
#include "ToolbarCommon.h"

constexpr float kTbDlgDx = 600;
constexpr float kTbDlgListDx = 230;
constexpr int kTbDlgListLines = 14;
constexpr float kTbDlgIconDx = 16;

struct CustomizeToolbarDlg {
    MainWindow* win = nullptr;
    bool visible = false;
    CustomizeToolbarModel m;
    float scrollAvail = 0;
    float scrollToolbar = 0;
};

static CustomizeToolbarDlg gTbDlg;

struct CustomizeToolbarView {
    static void OnOk(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnCancel(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnApply(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnAdd(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnRemove(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnMoveUp(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnMoveDown(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnAddSeparator(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnReset(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*);
    static void OnAvailClick(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx);
    static void OnToolbarClick(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx);
    static void OnAvailScroll(CustomizeToolbarView*, gp::Ctx* cx, const gp::ScrollEvent* ev);
    static void OnToolbarScroll(CustomizeToolbarView*, gp::Ctx* cx, const gp::ScrollEvent* ev);
};

static gp::Entity<CustomizeToolbarView> gTbDlgView;

// orig's modal window, where the platform can have one (DlgWindowOpen); null: a
// dialog in the frame
static ToolWindow* gTbDlgTw = nullptr;

// the dialog in the frame; a window of its own is not the frame's business
bool IsCustomizeToolbarDialogVisible() {
    return gTbDlg.visible && !gTbDlgTw;
}

void CloseCustomizeToolbarDialog() {
    if (!gTbDlg.visible) {
        return;
    }
    gTbDlg.visible = false;
    MainWindow* win = gTbDlg.win;
    DlgWindowClose(&gTbDlgTw);
    VecReset(gTbDlg.m.available);
    VecReset(gTbDlg.m.toolbar);
    AppShellInvalidate(win);
}

static void ScrollSelIntoView() {
    float viewDy = kTbDlgListLines * kDlgListRowDy;
    CustomizeToolbarModel& m = gTbDlg.m;
    if (m.availSel >= 0) {
        gTbDlg.scrollAvail = DialogScrollToRow(gTbDlg.scrollAvail, m.availSel, len(m.available), kDlgListRowDy, viewDy);
    }
    if (m.toolbarSel >= 0) {
        gTbDlg.scrollToolbar =
            DialogScrollToRow(gTbDlg.scrollToolbar, m.toolbarSel, len(m.toolbar), kDlgListRowDy, viewDy);
    }
}

// after the model changed
static void Changed() {
    ScrollSelIntoView();
    AppShellInvalidate(gTbDlg.win);
}

static void CustomizeToolbarOk() {
    CustomizeToolbarApply(&gTbDlg.m);
    CloseCustomizeToolbarDialog();
}

// Up / Down move the toolbar list's selection
static bool CustomizeToolbarOnArrow(int dir, bool) {
    if (!gTbDlg.visible) {
        return false;
    }
    CustomizeToolbarModel& m = gTbDlg.m;
    int n = len(m.toolbar);
    if (n == 0) {
        return false;
    }
    int sel = m.toolbarSel < 0 ? 0 : m.toolbarSel + dir;
    m.toolbarSel = std::clamp(sel, 0, n - 1);
    Changed();
    return true;
}

void CustomizeToolbarView::OnOk(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarOk();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnCancel(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CloseCustomizeToolbarDialog();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnApply(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarApply(&gTbDlg.m);
    gp::Notify(cx);
}

void CustomizeToolbarView::OnAdd(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarAdd(&gTbDlg.m);
    Changed();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnRemove(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarRemove(&gTbDlg.m);
    Changed();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnMoveUp(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarMove(&gTbDlg.m, -1);
    Changed();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnMoveDown(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarMove(&gTbDlg.m, 1);
    Changed();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnAddSeparator(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarAddSeparator(&gTbDlg.m);
    Changed();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnReset(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent*) {
    CustomizeToolbarReset(&gTbDlg.m);
    Changed();
    gp::Notify(cx);
}

// a double click adds the button, as orig's list does
void CustomizeToolbarView::OnAvailClick(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    gTbDlg.m.availSel = (int)idx;
    if (ev->clickCount >= 2) {
        CustomizeToolbarAdd(&gTbDlg.m);
    }
    Changed();
    gp::Notify(cx);
}

// a double click removes the button, as orig's list does
void CustomizeToolbarView::OnToolbarClick(CustomizeToolbarView*, gp::Ctx* cx, const gp::ClickEvent* ev, int64_t idx) {
    gTbDlg.m.toolbarSel = (int)idx;
    if (ev->clickCount >= 2) {
        CustomizeToolbarRemove(&gTbDlg.m);
    }
    Changed();
    gp::Notify(cx);
}

void CustomizeToolbarView::OnAvailScroll(CustomizeToolbarView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    gTbDlg.scrollAvail = ev->offsetY;
    gp::Notify(cx);
    AppShellInvalidate(gTbDlg.win);
}

void CustomizeToolbarView::OnToolbarScroll(CustomizeToolbarView*, gp::Ctx* cx, const gp::ScrollEvent* ev) {
    gTbDlg.scrollToolbar = ev->offsetY;
    gp::Notify(cx);
    AppShellInvalidate(gTbDlg.win);
}

static Str CustomizeToolbarDlgTitle() {
    return Tr("Customize Toolbar");
}

void ShowCustomizeToolbarDialog(MainWindow* win) {
    if (!IsMainWindowValidAndNotClosing(win)) {
        return;
    }
    CloseCustomizeToolbarDialog();
    gTbDlg.win = win;
    CustomizeToolbarInit(&gTbDlg.m);
    gTbDlg.scrollAvail = 0;
    gTbDlg.scrollToolbar = 0;
    gTbDlg.visible = true;
    DialogsTrackFrameDialog(IsCustomizeToolbarDialogVisible, [] { return gTbDlg.win; }, CloseCustomizeToolbarDialog);
    DlgWindowSpec spec;
    spec.name = "customizetoolbar";
    spec.title = CustomizeToolbarDlgTitle;
    spec.modal = true;
    spec.build = CustomizeToolbarDialogBuild;
    spec.close = CloseCustomizeToolbarDialog;
    spec.onArrow = CustomizeToolbarOnArrow;
    spec.clientDx = kTbDlgDx;
    gTbDlgTw = DlgWindowOpen(spec, win);
    AppShellInvalidate(win);
}

// a row: the button's icon, then what its tooltip says
static gp::El* TbRow(gp::Ctx* cx, Str idPrefix, int i, int id, bool selected, gp::Listener onClick) {
    TempStr title = ToolbarItemTitleTemp(id);
    gp::El* row = gp::Div(cx->a)
                      ->FlexRow()
                      ->W(gp::kFill)
                      ->H(kDlgListRowDy)
                      ->Shrink0()
                      ->ItemsCenter()
                      ->Gap(6)
                      ->PadX(8)
                      ->Radius(4)
                      ->PathClick(GpuiDup(cx->a, fmt("%s-%d", idPrefix, i)))
                      ->OnClick(onClick);
    if (selected) {
        row->Bg(ToGpui(AccentColor(ThemeWindowControlBackgroundColor(), 28)));
    }
    Color colText = ThemeWindowTextColor();
    const char* icon = ToolbarItemIcon(id);
    gp::El* iconBox = gp::Div(cx->a)->W(kTbDlgIconDx)->H(kTbDlgIconDx)->Shrink0();
    if (icon) {
        iconBox->Child(gpc::Icon::New(cx, gp::IconName::None)
                           ->Data(ToGpui(Str(icon)))
                           ->Size(kTbDlgIconDx)
                           ->Color(ToGpui(colText))
                           ->IntoEl());
    }
    row->Child(iconBox);
    Color col = id == kToolbarSeparatorId ? ThemeWindowTextDisabledColor() : colText;
    row->Child(gp::TextEl(cx->a, GpuiDup(cx->a, title))
                   ->Font(kToolDlgTextFontPx)
                   ->Fg(ToGpui(col))
                   ->Truncate()
                   ->Flex1()
                   ->MinW(0));
    return row->Role(gp::AccessibilityRole::ListItem)->AriaLabel(GpuiDup(cx->a, title))->AriaSelected(selected);
}

using RowClickFn = void (*)(CustomizeToolbarView*, gp::Ctx*, const gp::ClickEvent*, int64_t);
using ScrollFn = void (*)(CustomizeToolbarView*, gp::Ctx*, const gp::ScrollEvent*);

// a list under its caption
static gp::El* TbColumn(gp::Ctx* cx, Str caption, Str id, const Vec<int>& items, int sel, float scrollY,
                        RowClickFn onClick, ScrollFn onScroll) {
    gp::El* list = gp::Div(cx->a)
                       ->Id(GpuiDup(cx->a, id))
                       ->Role(gp::AccessibilityRole::List)
                       ->FlexCol()
                       ->W(gp::kFill)
                       ->H(kTbDlgListLines * kDlgListRowDy)
                       ->Shrink0()
                       ->ScrollY(scrollY)
                       ->ScrollFromPath()
                       ->OnScroll(gp::ListenTo(gTbDlgView, onScroll));
    for (int i = 0; i < len(items); i++) {
        list->Child(TbRow(cx, id, i, items[i], i == sel, gp::ListenTo(gTbDlgView, onClick, (intptr_t)i)));
    }
    gp::El* col = gp::Div(cx->a)->FlexCol()->W(kTbDlgListDx)->Shrink0();
    gp::El* text = gp::TextEl(cx->a, GpuiDup(cx->a, caption))
                       ->Font(kToolDlgTextFontPx)
                       ->Fg(ToGpui(ThemeWindowTextDisabledColor()))
                       ->Truncate()
                       ->MinW(0);
    col->Child(gp::Div(cx->a)->FlexRow()->W(gp::kFill)->Shrink0()->PadX(8)->PadB(4)->Child(text));
    col->Child(list);
    return col;
}

static gp::El* TbButton(gp::Ctx* cx, Str id, Str label,
                        void (*fn)(CustomizeToolbarView*, gp::Ctx*, const gp::ClickEvent*), bool enabled) {
    return DlgGhostButton(cx, GpuiDup(cx->a, id), label, gp::ListenTo(gTbDlgView, fn), !enabled);
}

// orig's layout: Available | the buttons | Toolbar, then
// Reset to Default ... Cancel Apply OK
gp::El* CustomizeToolbarDialogBuild(MainWindow* win, gp::Ctx* cx) {
    if (!gTbDlg.visible || gTbDlg.win != win) {
        return nullptr;
    }
    if (gTbDlgTw && !DlgWindowIsHost(cx)) {
        return nullptr;
    }
    if (!gTbDlgView.IsValid()) {
        gTbDlgView = gp::EntityNewState<CustomizeToolbarView>(cx->app);
    }
    CustomizeToolbarModel* m = &gTbDlg.m;
    gp::Listener onOk = gp::ListenTo(gTbDlgView, &CustomizeToolbarView::OnOk);
    gp::Listener onCancel = gp::ListenTo(gTbDlgView, &CustomizeToolbarView::OnCancel);
    DlgSetDefault(cx, onOk);

    gp::El* actions = gp::Div(cx->a)->FlexCol()->Flex1()->MinW(0)->Gap(4)->PadT(kToolDlgRowDy);
    actions->Child(TbButton(cx, StrL("tbdlg-add"), Tr("Add \xe2\x86\x92"), &CustomizeToolbarView::OnAdd,
                            CustomizeToolbarCanAdd(m)));
    actions->Child(TbButton(cx, StrL("tbdlg-remove"), Tr("\xe2\x86\x90 Remove"), &CustomizeToolbarView::OnRemove,
                            CustomizeToolbarCanRemove(m)));
    actions->Child(gp::Div(cx->a)->H(kToolDlgGapDx));
    actions->Child(
        TbButton(cx, StrL("tbdlg-up"), Tr("Move Up"), &CustomizeToolbarView::OnMoveUp, CustomizeToolbarCanMove(m, -1)));
    actions->Child(TbButton(cx, StrL("tbdlg-down"), Tr("Move Down"), &CustomizeToolbarView::OnMoveDown,
                            CustomizeToolbarCanMove(m, 1)));
    actions->Child(gp::Div(cx->a)->H(kToolDlgGapDx));
    actions->Child(TbButton(cx, StrL("tbdlg-separator"), Tr("Add Separator"), &CustomizeToolbarView::OnAddSeparator,
                            len(m->toolbar) < kMaxLayoutButtons));

    gp::El* lists = gp::Div(cx->a)
                        ->FlexRow()
                        ->W(gp::kFill)
                        ->Shrink0()
                        ->Gap(kToolDlgGapDx)
                        ->PadX(kToolDlgPadDx - 8)
                        ->PadY(kToolDlgFootPadDy);
    lists->Child(TbColumn(cx, Tr("Available buttons:"), StrL("tbdlg-avail"), m->available, m->availSel,
                          gTbDlg.scrollAvail, &CustomizeToolbarView::OnAvailClick,
                          &CustomizeToolbarView::OnAvailScroll));
    lists->Child(actions);
    lists->Child(TbColumn(cx, Tr("Toolbar buttons:"), StrL("tbdlg-toolbar"), m->toolbar, m->toolbarSel,
                          gTbDlg.scrollToolbar, &CustomizeToolbarView::OnToolbarClick,
                          &CustomizeToolbarView::OnToolbarScroll));

    gp::El* footer = gp::Div(cx->a)
                         ->FlexRow()
                         ->ItemsCenter()
                         ->W(gp::kFill)
                         ->Shrink0()
                         ->PadX(kToolDlgPadDx)
                         ->PadY(kToolDlgFootPadDy)
                         ->Gap(kToolDlgGapDx);
    footer->Child(TbButton(cx, StrL("tbdlg-reset"), Tr("Reset to Default"), &CustomizeToolbarView::OnReset, true));
    footer->Child(gp::Div(cx->a)->Flex1());
    footer->Child(gpc::Button::New(cx, GStrL("dlg-cancel"))
                      ->Label(ToGpui(Tr("Cancel")))
                      ->Outline()
                      ->WithSize(gp::UiSize::Small)
                      ->OnClick(onCancel)
                      ->IntoEl());
    footer->Child(gpc::Button::New(cx, GStrL("tbdlg-apply"))
                      ->Label(ToGpui(Tr("Apply")))
                      ->Outline()
                      ->WithSize(gp::UiSize::Small)
                      ->OnClick(gp::ListenTo(gTbDlgView, &CustomizeToolbarView::OnApply))
                      ->IntoEl());
    footer->Child(DlgFilledButton(cx, GStrL("dlg-ok"), Tr("OK"), onOk));

    gp::El* col = gp::Div(cx->a)->FlexCol()->W(gp::kFill);
    col->Child(lists);
    col->Child(footer);
    return DlgToolContent(cx, col, CustomizeToolbarDlgTitle(), kTbDlgDx, onCancel);
}

// -dbg-control TestCustomizeToolbar: does to the open dialog what its buttons
// and lists do, then reports both lists ("closed" when it is not up)
TempStr CustomizeToolbarDialogTestTemp(Str action, int arg) {
    if (!gTbDlg.visible) {
        return str::DupTemp(StrL("closed\n"));
    }
    CustomizeToolbarModel* m = &gTbDlg.m;
    if (str::Eq(action, StrL("selavail"))) {
        m->availSel = arg >= 0 && arg < len(m->available) ? arg : -1;
    } else if (str::Eq(action, StrL("seltoolbar"))) {
        m->toolbarSel = arg >= 0 && arg < len(m->toolbar) ? arg : -1;
    } else if (str::Eq(action, StrL("add"))) {
        CustomizeToolbarAdd(m);
    } else if (str::Eq(action, StrL("remove"))) {
        CustomizeToolbarRemove(m);
    } else if (str::Eq(action, StrL("up"))) {
        CustomizeToolbarMove(m, -1);
    } else if (str::Eq(action, StrL("down"))) {
        CustomizeToolbarMove(m, 1);
    } else if (str::Eq(action, StrL("separator"))) {
        CustomizeToolbarAddSeparator(m);
    } else if (str::Eq(action, StrL("reset"))) {
        CustomizeToolbarReset(m);
    } else if (str::Eq(action, StrL("apply"))) {
        CustomizeToolbarApply(m);
    } else if (str::Eq(action, StrL("ok"))) {
        CustomizeToolbarOk();
        return str::DupTemp(StrL("closed\n"));
    } else if (str::Eq(action, StrL("cancel"))) {
        CloseCustomizeToolbarDialog();
        return str::DupTemp(StrL("closed\n"));
    }
    Changed();
    if (gTbDlgTw) {
        ToolWindowInvalidate(gTbDlgTw);
    }
    return CustomizeToolbarStateTemp(m);
}
