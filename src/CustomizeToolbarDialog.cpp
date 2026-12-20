/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

#include "base/Base.h"
#include "base/Win.h"
#include "base/Pixmap.h"
#include "gui/Dpi.h"

#include "gui/UIModels.h"
#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/GuiColors.h"
#include "gui/VirtCtrl.h"

#include "Settings.h"
#include "AppSettings.h"
#include "DocController.h"
#include "EngineBase.h"
#include "MainWindow.h"
#include "Theme.h"
#include "SumatraConfig.h"
#include "SumatraPDF.h"
#include "Translations.h"
#include "SumatraDialogs.h"
#include "SvgIcons.h"
#include "Commands.h"
#include "CommandAvailability.h"
#include "ToolbarCommon.h"
#include "shared/PdfToolsCommon.h"

// The buttons of the toolbar (ToolbarCustomLayout), edited as two lists:
//
//   Available buttons:            Toolbar buttons:
//   ──── Separator ────  [Add →]  Open
//   Previous Chapter  [← Remove]  Print
//   ...                [Move Up]  ──── Separator ────
//                    [Move Down]  ...
//                [Add Separator]
//   [Reset to Default]               [Cancel] [Apply] [OK]
constexpr int kTbDlgListDx = 230;
constexpr int kTbDlgListLines = 14;
constexpr int kTbDlgIconDx = 16;

struct ToolbarItemsModel : ListBoxModel {
    Vec<int>* items = nullptr;

    int ItemsCount() override { return len(*items); }
    Str Item(int i) override { return ToolbarItemTitleTemp((*items)[i]); }
};

struct CustomizeToolbarWnd : WindowBase {
    MainWindow* win = nullptr;
    CustomizeToolbarModel m;
    VirtListBox* listAvail = nullptr;
    VirtListBox* listToolbar = nullptr;
    ToolbarItemsModel* modelAvail = nullptr;   // owned by listAvail
    ToolbarItemsModel* modelToolbar = nullptr; // owned by listToolbar
    VirtButton* btnAdd = nullptr;
    VirtButton* btnRemove = nullptr;
    VirtButton* btnUp = nullptr;
    VirtButton* btnDown = nullptr;
    VirtButton* btnSep = nullptr;
    // while the lists are refilled from the model, their selection events
    // must not write back into it
    bool syncing = false;

    bool Create(MainWindow* win);
    void SyncLists();
    void OnAvailSelChanged();
    void OnToolbarSelChanged();
    void OnAvailDoubleClick(Point);
    void OnToolbarDoubleClick(Point);
    void OnAdd(VirtMouseEvent* ev = nullptr);
    void OnRemove(VirtMouseEvent* ev = nullptr);
    void OnMoveUp(VirtMouseEvent* ev = nullptr);
    void OnMoveDown(VirtMouseEvent* ev = nullptr);
    void OnAddSeparator(VirtMouseEvent* ev = nullptr);
    void OnReset(VirtMouseEvent* ev = nullptr);
    void OnApply(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
    void OnCancel(VirtMouseEvent* ev = nullptr);
    void DrawRow(VirtListBox::DrawItemEvent* ev);
};

static CustomizeToolbarWnd* gCustomizeToolbarWnd = nullptr;

static void ClearCustomizeToolbarWnd() {
    gCustomizeToolbarWnd = nullptr;
}

// the lists show what the model says, the buttons what can be done to it
void CustomizeToolbarWnd::SyncLists() {
    syncing = true;
    listAvail->SetModel(modelAvail);
    listAvail->SetCurrentSelection(m.availSel);
    listToolbar->SetModel(modelToolbar);
    listToolbar->SetCurrentSelection(m.toolbarSel);
    syncing = false;
    SetDlgButtonEnabled(btnAdd, DlgButtonStyle::Ghost, CustomizeToolbarCanAdd(&m));
    SetDlgButtonEnabled(btnRemove, DlgButtonStyle::Ghost, CustomizeToolbarCanRemove(&m));
    SetDlgButtonEnabled(btnUp, DlgButtonStyle::Ghost, CustomizeToolbarCanMove(&m, -1));
    SetDlgButtonEnabled(btnDown, DlgButtonStyle::Ghost, CustomizeToolbarCanMove(&m, 1));
    SetDlgButtonEnabled(btnSep, DlgButtonStyle::Ghost, len(m.toolbar) < kMaxLayoutButtons);
}

void CustomizeToolbarWnd::OnAvailSelChanged() {
    if (syncing) {
        return;
    }
    m.availSel = listAvail->GetCurrentSelection();
    SetDlgButtonEnabled(btnAdd, DlgButtonStyle::Ghost, CustomizeToolbarCanAdd(&m));
}

void CustomizeToolbarWnd::OnToolbarSelChanged() {
    if (syncing) {
        return;
    }
    m.toolbarSel = listToolbar->GetCurrentSelection();
    SetDlgButtonEnabled(btnRemove, DlgButtonStyle::Ghost, CustomizeToolbarCanRemove(&m));
    SetDlgButtonEnabled(btnUp, DlgButtonStyle::Ghost, CustomizeToolbarCanMove(&m, -1));
    SetDlgButtonEnabled(btnDown, DlgButtonStyle::Ghost, CustomizeToolbarCanMove(&m, 1));
}

void CustomizeToolbarWnd::OnAvailDoubleClick(Point) {
    OnAdd();
}

void CustomizeToolbarWnd::OnToolbarDoubleClick(Point) {
    OnRemove();
}

void CustomizeToolbarWnd::OnAdd(VirtMouseEvent*) {
    CustomizeToolbarAdd(&m);
    SyncLists();
}

void CustomizeToolbarWnd::OnRemove(VirtMouseEvent*) {
    CustomizeToolbarRemove(&m);
    SyncLists();
}

void CustomizeToolbarWnd::OnMoveUp(VirtMouseEvent*) {
    CustomizeToolbarMove(&m, -1);
    SyncLists();
}

void CustomizeToolbarWnd::OnMoveDown(VirtMouseEvent*) {
    CustomizeToolbarMove(&m, 1);
    SyncLists();
}

void CustomizeToolbarWnd::OnAddSeparator(VirtMouseEvent*) {
    CustomizeToolbarAddSeparator(&m);
    SyncLists();
}

void CustomizeToolbarWnd::OnReset(VirtMouseEvent*) {
    CustomizeToolbarReset(&m);
    SyncLists();
}

void CustomizeToolbarWnd::OnApply(VirtMouseEvent*) {
    CustomizeToolbarApply(&m);
}

void CustomizeToolbarWnd::OnOk(VirtMouseEvent*) {
    CustomizeToolbarApply(&m);
    ScheduleDelete();
}

void CustomizeToolbarWnd::OnCancel(VirtMouseEvent*) {
    ScheduleDelete();
}

// a row: the button's icon, then what its tooltip says
void CustomizeToolbarWnd::DrawRow(VirtListBox::DrawItemEvent* ev) {
    VirtListBox* lb = ev->listBox;
    Vec<int>& items = lb == listAvail ? m.available : m.toolbar;
    if (ev->itemIndex < 0 || ev->itemIndex >= len(items)) {
        return;
    }
    int id = items[ev->itemIndex];
    Rect rc = ev->itemRect;
    DrawDlgListItem(lb, ev->gfx, rc, ev->selected, {}, {});
    Color colText = lb->GetColor(kColListText);
    bool isRtl = IsUIRtl();
    int inset = DpiScaleByDpi(lb->dpi, 8);
    int iconDx = DpiScaleByDpi(lb->dpi, kTbDlgIconDx);
    int gap = DpiScaleByDpi(lb->dpi, 6);
    const char* icon = ToolbarItemIcon(id);
    Pixmap* px = icon ? GetCachedPixmapForSvg(Str(icon), iconDx, iconDx, colText) : nullptr;
    if (px) {
        int x = isRtl ? rc.x + rc.dx - inset - iconDx : rc.x + inset;
        int y = rc.y + (rc.dy - px->height) / 2;
        ev->gfx->DrawPixmap(px, Rect{x, y, px->width, px->height});
    }
    int textX = inset + iconDx + gap;
    Rect rcText{rc.x + (isRtl ? inset : textX), rc.y, rc.dx - textX - inset, rc.dy};
    u32 fmt = gfxTextEllipsis | gfxTextVCenter;
    fmt |= isRtl ? (gfxTextRight | gfxTextRtl) : gfxTextLeft;
    Color col = id == kToolbarSeparatorId ? ThemeWindowDarkerTextColor() : colText;
    ev->gfx->DrawText(ToolbarItemTitleTemp(id), rcText, fmt, lb->font, col);
}

static void OnClose(WindowBase::CloseEvent*) {
    if (gCustomizeToolbarWnd) {
        gCustomizeToolbarWnd->OnCancel();
    }
}

static void OnDestroy(WindowBase::DestroyEvent*) {
    if (gCustomizeToolbarWnd) {
        gCustomizeToolbarWnd->ScheduleDelete();
    }
}

static VirtButton* NewTbButton(CustomizeToolbarWnd* w, Str text, PlatformFont* font) {
    return NewDlgButton(w->hwnd, text, font, DlgButtonStyle::Ghost, false);
}

static VirtListBox* NewTbList(CustomizeToolbarWnd* w, PlatformFont* font, ToolbarItemsModel* model) {
    VirtListBox* lb = NewDlgList(w->GetDpi(), font);
    lb->idealSizeLines = kTbDlgListLines;
    lb->idealSizeDx = DpiScale(kTbDlgListDx);
    lb->onDrawItem = MkMethod1<CustomizeToolbarWnd, VirtListBox::DrawItemEvent*, &CustomizeToolbarWnd::DrawRow>(w);
    lb->SetModel(model);
    return lb;
}

// a list under its caption
static ILayout* NewTbColumn(Str caption, PlatformFont* font, VirtListBox* lb) {
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    VirtText* t = nullptr;
    if (ThemeIsWin11()) {
        lb->SetColor(kColListBg, DlgSectionBgColor());
        t = NewDlgSectionHeader(caption, font, ThemeWindowDarkerTextColor());
        t->padding = DpiScaledInsets(0, 12, 4, 12);
    } else {
        t = NewVirtText({.s = caption,
                         .font = font,
                         .textColor = ThemeWindowDarkerTextColor(),
                         .isRtl = IsUIRtl(),
                         .ellipsis = true});
        t->padding = DpiScaledInsets(0, 8, 4, 8);
    }
    col->AddChild(t);
    col->AddChild(lb, 1);
    return col;
}

bool CustomizeToolbarWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    CustomizeToolbarInit(&m);

    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    SetFont(fontText);
    HWND owner = win ? win->hwndFrame : nullptr;
    if (!CreateToolDialog(this, owner, Tr("Customize Toolbar"), fontText, colTxt, colBg)) {
        return false;
    }

    modelAvail = new ToolbarItemsModel();
    modelAvail->items = &m.available;
    modelToolbar = new ToolbarItemsModel();
    modelToolbar->items = &m.toolbar;
    listAvail = NewTbList(this, fontText, modelAvail);
    listAvail->onSelectionChanged = MkMethod0<CustomizeToolbarWnd, &CustomizeToolbarWnd::OnAvailSelChanged>(this);
    listAvail->onDoubleClick = MkMethod1<CustomizeToolbarWnd, Point, &CustomizeToolbarWnd::OnAvailDoubleClick>(this);
    listToolbar = NewTbList(this, fontText, modelToolbar);
    listToolbar->onSelectionChanged = MkMethod0<CustomizeToolbarWnd, &CustomizeToolbarWnd::OnToolbarSelChanged>(this);
    listToolbar->onDoubleClick =
        MkMethod1<CustomizeToolbarWnd, Point, &CustomizeToolbarWnd::OnToolbarDoubleClick>(this);

    btnAdd = NewTbButton(this, Tr("Add \xe2\x86\x92"), fontText);
    btnAdd->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnAdd>(this);
    btnRemove = NewTbButton(this, Tr("\xe2\x86\x90 Remove"), fontText);
    btnRemove->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnRemove>(this);
    btnUp = NewTbButton(this, Tr("Move Up"), fontText);
    btnUp->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnMoveUp>(this);
    btnDown = NewTbButton(this, Tr("Move Down"), fontText);
    btnDown->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnMoveDown>(this);
    btnSep = NewTbButton(this, Tr("Add Separator"), fontText);
    btnSep->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnAddSeparator>(this);

    auto* actions = new VBox();
    actions->alignCross = CrossAxisAlign::Stretch;
    actions->gap = DpiScale(4);
    actions->AddChild(new Spacer(0, DpiScale(kToolDlgRowDy)));
    actions->AddChild(btnAdd);
    actions->AddChild(btnRemove);
    actions->AddChild(new Spacer(0, DpiScale(kToolDlgGapDx)));
    actions->AddChild(btnUp);
    actions->AddChild(btnDown);
    actions->AddChild(new Spacer(0, DpiScale(kToolDlgGapDx)));
    actions->AddChild(btnSep);

    HBox* lists = NewDlgRow();
    lists->alignCross = CrossAxisAlign::Stretch;
    lists->AddChild(NewTbColumn(Tr("Available buttons:"), fontText, listAvail), 1);
    lists->AddChild(actions);
    lists->AddChild(NewTbColumn(Tr("Toolbar buttons:"), fontText, listToolbar), 1);

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;
    if (ThemeIsWin11()) {
        vbox->AddChild(NewDlgSection(lists), 1);
    } else {
        vbox->AddChild(new Padding(lists, DpiScaledInsets(kToolDlgFootPadDy, kToolDlgPadDx - 8)), 1);
    }

    auto* btnReset = NewTbButton(this, Tr("Reset to Default"), fontText);
    btnReset->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnReset>(this);
    auto* btnCancel = NewDlgButton(hwnd, Tr("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnCancel>(this);
    auto* btnApply = NewDlgButton(hwnd, Tr("Apply"), fontText, DlgButtonStyle::Outline, false);
    btnApply->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnApply>(this);
    auto* btnOk = NewDlgButton(hwnd, Tr("OK"), fontText, DlgButtonStyle::Filled, true);
    btnOk->onClick = MkMethod1<CustomizeToolbarWnd, VirtMouseEvent*, &CustomizeToolbarWnd::OnOk>(this);
    HBox* footer = NewDlgRow();
    footer->AddChild(btnReset);
    footer->AddChild(new Spacer(0, 0), 1);
    footer->AddChild(btnCancel);
    footer->AddChild(btnApply);
    footer->AddChild(btnOk);
    vbox->AddChild(new Padding(footer, DpiScaledInsets(kToolDlgFootPadDy, kToolDlgPadDx)));
    layout = vbox;

    SizeToLayout(this, layout, 0, 0, owner);
    UpdateTheme();
    SyncLists();

    SetIsVisible(true);
    SetFocusTo(listToolbar);
    return true;
}

void ShowCustomizeToolbarDialog(MainWindow* win) {
    if (gCustomizeToolbarWnd) {
        HwndSetFocus(gCustomizeToolbarWnd->hwnd);
        return;
    }
    auto* wnd = new CustomizeToolbarWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(ClearCustomizeToolbarWnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->SetFont(GetAppFont());
    if (!wnd->Create(win)) {
        delete wnd;
        return;
    }
    gCustomizeToolbarWnd = wnd;
    RunModalWindow(wnd->hwnd, win ? win->hwndFrame : nullptr);
}

// -dbg-control TestCustomizeToolbar: does to the open dialog what its buttons
// and lists do, then reports both lists ("closed" when it is not up)
TempStr CustomizeToolbarDialogTestTemp(Str action, int arg) {
    CustomizeToolbarWnd* w = gCustomizeToolbarWnd;
    if (!w || !w->hwnd) {
        return str::DupTemp(StrL("closed\n"));
    }
    if (str::Eq(action, StrL("selavail"))) {
        w->listAvail->SetCurrentSelection(arg);
        w->m.availSel = w->listAvail->GetCurrentSelection();
        w->SyncLists();
    } else if (str::Eq(action, StrL("seltoolbar"))) {
        w->listToolbar->SetCurrentSelection(arg);
        w->m.toolbarSel = w->listToolbar->GetCurrentSelection();
        w->SyncLists();
    } else if (str::Eq(action, StrL("add"))) {
        w->OnAdd();
    } else if (str::Eq(action, StrL("remove"))) {
        w->OnRemove();
    } else if (str::Eq(action, StrL("up"))) {
        w->OnMoveUp();
    } else if (str::Eq(action, StrL("down"))) {
        w->OnMoveDown();
    } else if (str::Eq(action, StrL("separator"))) {
        w->OnAddSeparator();
    } else if (str::Eq(action, StrL("reset"))) {
        w->OnReset();
    } else if (str::Eq(action, StrL("apply"))) {
        w->OnApply();
    } else if (str::Eq(action, StrL("ok"))) {
        w->OnOk();
        return str::DupTemp(StrL("closed\n"));
    } else if (str::Eq(action, StrL("cancel"))) {
        w->OnCancel();
        return str::DupTemp(StrL("closed\n"));
    }
    return CustomizeToolbarStateTemp(&w->m);
}
