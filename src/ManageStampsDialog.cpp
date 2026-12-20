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
#include "Commands.h"
#include "shared/PdfToolsCommon.h"

// Settings > Stamps, the custom text stamps:
//
//   APPROVED                         [Move Up]
//   Checked ${date}                [Move Down]
//   ...                               [Remove]
//   Text:  [Checked ${date}             ]
//   Color: [#0000c0                     ]
//   \n starts a new line; ${date}, ${time} and ${user} ...
//   [Add] [Update]                [Cancel] [OK]
constexpr int kStampsDlgDx = 460;
constexpr int kStampsListLines = 8;

struct StampsListModel : ListBoxModel {
    ManageStampsModel* m = nullptr;

    int ItemsCount() override { return len(m->items); }
    Str Item(int i) override { return m->items[i].text; }
};

struct ManageStampsWnd : WindowBase {
    MainWindow* win = nullptr;
    ManageStampsModel m;
    VirtListBox* listBox = nullptr;
    StampsListModel* model = nullptr; // owned by listBox
    Edit* editText = nullptr;
    Edit* editColor = nullptr;
    VirtButton* btnAdd = nullptr;
    VirtButton* btnUpdate = nullptr;
    VirtButton* btnRemove = nullptr;
    VirtButton* btnUp = nullptr;
    VirtButton* btnDown = nullptr;
    bool syncing = false;

    bool Create(MainWindow* win);
    void SyncList();
    void SyncFields();
    void OnSelChanged();
    void OnAdd(VirtMouseEvent* ev = nullptr);
    void OnUpdate(VirtMouseEvent* ev = nullptr);
    void OnRemove(VirtMouseEvent* ev = nullptr);
    void OnMoveUp(VirtMouseEvent* ev = nullptr);
    void OnMoveDown(VirtMouseEvent* ev = nullptr);
    void OnOk(VirtMouseEvent* ev = nullptr);
    void OnCancel(VirtMouseEvent* ev = nullptr);
    void DrawRow(VirtListBox::DrawItemEvent* ev);
};

static ManageStampsWnd* gManageStampsWnd = nullptr;

static void ClearManageStampsWnd() {
    gManageStampsWnd = nullptr;
}

// the list shows what the model says, the buttons what can be done to it
void ManageStampsWnd::SyncList() {
    syncing = true;
    listBox->SetModel(model);
    listBox->SetCurrentSelection(m.sel);
    syncing = false;
    bool hasSel = m.sel >= 0 && m.sel < len(m.items);
    SetDlgButtonEnabled(btnUpdate, DlgButtonStyle::Ghost, hasSel);
    SetDlgButtonEnabled(btnRemove, DlgButtonStyle::Ghost, hasSel);
    SetDlgButtonEnabled(btnUp, DlgButtonStyle::Ghost, ManageStampsCanMove(&m, -1));
    SetDlgButtonEnabled(btnDown, DlgButtonStyle::Ghost, ManageStampsCanMove(&m, 1));
}

// the fields show the selected stamp
void ManageStampsWnd::SyncFields() {
    bool hasSel = m.sel >= 0 && m.sel < len(m.items);
    editText->SetText(hasSel ? m.items[m.sel].text : Str{});
    editColor->SetText(hasSel ? m.items[m.sel].color : Str{});
}

void ManageStampsWnd::OnSelChanged() {
    if (syncing) {
        return;
    }
    m.sel = listBox->GetCurrentSelection();
    SyncList();
    SyncFields();
}

void ManageStampsWnd::OnAdd(VirtMouseEvent*) {
    if (ManageStampsAdd(&m, editText->GetTextTemp(), editColor->GetTextTemp())) {
        SyncList();
    }
}

void ManageStampsWnd::OnUpdate(VirtMouseEvent*) {
    if (ManageStampsUpdate(&m, editText->GetTextTemp(), editColor->GetTextTemp())) {
        SyncList();
    }
}

void ManageStampsWnd::OnRemove(VirtMouseEvent*) {
    ManageStampsRemove(&m);
    SyncList();
    SyncFields();
}

void ManageStampsWnd::OnMoveUp(VirtMouseEvent*) {
    ManageStampsMove(&m, -1);
    SyncList();
}

void ManageStampsWnd::OnMoveDown(VirtMouseEvent*) {
    ManageStampsMove(&m, 1);
    SyncList();
}

void ManageStampsWnd::OnOk(VirtMouseEvent*) {
    ManageStampsApply(&m);
    ScheduleDelete();
}

void ManageStampsWnd::OnCancel(VirtMouseEvent*) {
    ScheduleDelete();
}

// a row: the stamp's text, and its color on the right
void ManageStampsWnd::DrawRow(VirtListBox::DrawItemEvent* ev) {
    if (ev->itemIndex < 0 || ev->itemIndex >= len(m.items)) {
        return;
    }
    ManageStampsItem& it = m.items[ev->itemIndex];
    DrawDlgListItem(ev->listBox, ev->gfx, ev->itemRect, ev->selected, it.text, it.color);
}

static void OnClose(WindowBase::CloseEvent*) {
    if (gManageStampsWnd) {
        gManageStampsWnd->OnCancel();
    }
}

static void OnDestroy(WindowBase::DestroyEvent*) {
    if (gManageStampsWnd) {
        gManageStampsWnd->ScheduleDelete();
    }
}

static VirtButton* NewStampsButton(ManageStampsWnd* w, Str text, PlatformFont* font) {
    return NewDlgButton(w->hwnd, text, font, DlgButtonStyle::Ghost, false);
}

bool ManageStampsWnd::Create(MainWindow* mainWin) {
    win = mainWin;
    ManageStampsInit(&m);

    Color colTxt = ThemeWindowTextColor();
    Color colBg = ThemeWindowControlBackgroundColor();
    Color colMuted = ThemeWindowDarkerTextColor();
    PlatformFont* fontText = DlgUiFont(kToolDlgTextFontPx);
    SetFont(fontText);
    HWND owner = win ? win->hwndFrame : nullptr;
    if (!CreateToolDialog(this, owner, Tr("Manage Stamps"), fontText, colTxt, colBg)) {
        return false;
    }

    auto* vbox = new VBox();
    vbox->alignCross = CrossAxisAlign::Stretch;

    model = new StampsListModel();
    model->m = &m;
    listBox = NewDlgList(GetDpi(), fontText);
    listBox->idealSizeLines = kStampsListLines;
    listBox->onSelectionChanged = MkMethod0<ManageStampsWnd, &ManageStampsWnd::OnSelChanged>(this);
    listBox->onDrawItem = MkMethod1<ManageStampsWnd, VirtListBox::DrawItemEvent*, &ManageStampsWnd::DrawRow>(this);
    listBox->SetModel(model);

    btnUp = NewStampsButton(this, Tr("Move Up"), fontText);
    btnUp->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnMoveUp>(this);
    btnDown = NewStampsButton(this, Tr("Move Down"), fontText);
    btnDown->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnMoveDown>(this);
    btnRemove = NewStampsButton(this, Tr("Remove"), fontText);
    btnRemove->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnRemove>(this);
    auto* actions = new VBox();
    actions->alignCross = CrossAxisAlign::Stretch;
    actions->gap = DpiScale(4);
    actions->AddChild(btnUp);
    actions->AddChild(btnDown);
    actions->AddChild(new Spacer(0, DpiScale(kToolDlgGapDx)));
    actions->AddChild(btnRemove);

    bool win11 = ThemeIsWin11();
    HBox* lists = NewDlgRow();
    lists->alignCross = CrossAxisAlign::Stretch;
    if (win11) {
        // the list and its buttons on one card, lined up with the fields' card;
        // an empty list says so instead of being a blank area
        listBox->SetColor(kColListBg, DlgSectionBgColor());
        listBox->emptyText = Tr("No stamps yet");
        lists->AddChild(listBox, 1);
        lists->AddChild(actions);
        vbox->AddChild(NewDlgSection(lists), 1);
    } else {
        lists->AddChild(NewDlgListBox(listBox), 1);
        lists->AddChild(actions);
        vbox->AddChild(new Padding(lists, DpiScaledInsets(kToolDlgFootPadDy, kToolDlgPadDx - 8, 0, kToolDlgPadDx)), 1);
    }

    Vec<VirtText*> labels;
    // the stamp's text and color: one card in the Windows 11 themes
    VBox* fields = nullptr;
    if (win11) {
        fields = new VBox();
        fields->alignCross = CrossAxisAlign::Stretch;
        fields->gap = DpiScale(4);
    }
    {
        HBox* row = NewDlgFieldRow();
        VirtText* l = NewDlgLabel(Tr("Text:"), fontText, colMuted, kToolDlgRowDy);
        VecAppend(labels, l);
        row->AddChild(l);
        editText = NewDlgEdit(hwnd, fontText, {}, 0);
        row->AddChild(NewDlgUnderlined(editText), 1);
        if (fields) {
            fields->AddChild(row);
        } else {
            vbox->AddChild(NewDlgSection(row));
        }
    }
    {
        HBox* row = NewDlgFieldRow();
        VirtText* l = NewDlgLabel(Tr("Color:"), fontText, colMuted, kToolDlgRowDy);
        VecAppend(labels, l);
        row->AddChild(l);
        editColor = NewDlgEdit(hwnd, fontText, {}, 0);
        row->AddChild(NewDlgUnderlined(editColor), 1);
        if (fields) {
            fields->AddChild(row);
            // the card is added with the hint, below
        } else {
            vbox->AddChild(NewDlgSection(row));
        }
    }
    AlignDlgLabels(labels);
    {
        Str hint = Tr("\\n starts a new line. ${date}, ${time} and ${user} are filled in when the stamp is placed.");
        VirtText* t = NewVirtText({.s = hint, .font = fontText, .textColor = colMuted, .isRtl = IsUIRtl()});
        if (fields) {
            // under the fields, on their card
            t->padding = DpiScaledInsets(4, 0, 0, 0);
            fields->AddChild(t);
            vbox->AddChild(NewDlgSection(fields));
        } else {
            t->padding = DpiScaledInsets(4, kToolDlgPadDx, 4, kToolDlgPadDx);
            vbox->AddChild(t);
        }
    }

    btnAdd = NewStampsButton(this, Tr("Add"), fontText);
    btnAdd->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnAdd>(this);
    btnUpdate = NewStampsButton(this, Tr("Update"), fontText);
    btnUpdate->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnUpdate>(this);
    auto* btnCancel = NewDlgButton(hwnd, Tr("Cancel"), fontText, DlgButtonStyle::Outline, false);
    btnCancel->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnCancel>(this);
    auto* btnOk = NewDlgButton(hwnd, Tr("OK"), fontText, DlgButtonStyle::Filled, true);
    btnOk->onClick = MkMethod1<ManageStampsWnd, VirtMouseEvent*, &ManageStampsWnd::OnOk>(this);
    HBox* footer = NewDlgRow();
    footer->AddChild(btnAdd);
    footer->AddChild(btnUpdate);
    footer->AddChild(new Spacer(0, 0), 1);
    footer->AddChild(btnCancel);
    footer->AddChild(btnOk);
    vbox->AddChild(new Padding(footer, DpiScaledInsets(kToolDlgFootPadDy, kToolDlgPadDx)));
    layout = vbox;

    SizeToLayout(this, layout, DpiScale(kStampsDlgDx), 0, owner);
    UpdateTheme();
    SyncList();
    SyncFields();

    SetIsVisible(true);
    SetFocusTo(listBox);
    return true;
}

void ShowManageStampsDialog(MainWindow* win) {
    if (gManageStampsWnd) {
        HwndSetFocus(gManageStampsWnd->hwnd);
        return;
    }
    auto* wnd = new ManageStampsWnd();
    wnd->closeOnEsc = true;
    wnd->onBeforeDelete = MkFunc0Void(ClearManageStampsWnd);
    wnd->onClose = MkFunc1Void<WindowBase::CloseEvent*>(OnClose);
    wnd->onDestroy = MkFunc1Void<WindowBase::DestroyEvent*>(OnDestroy);
    wnd->SetFont(GetAppFont());
    if (!wnd->Create(win)) {
        delete wnd;
        return;
    }
    gManageStampsWnd = wnd;
    RunModalWindow(wnd->hwnd, win ? win->hwndFrame : nullptr);
}

// -dbg-control TestManageStamps: does to the open dialog what its fields and
// buttons do, then reports the stamps ("closed" when it is not up)
TempStr ManageStampsDialogTestTemp(Str action, Str arg1, Str arg2) {
    ManageStampsWnd* w = gManageStampsWnd;
    if (!w || !w->hwnd) {
        return str::DupTemp(StrL("closed\n"));
    }
    if (str::Eq(action, StrL("select"))) {
        int idx = -1;
        str::Parse(arg1, "%d", &idx);
        w->listBox->SetCurrentSelection(idx);
        w->m.sel = w->listBox->GetCurrentSelection();
        w->SyncList();
        w->SyncFields();
    } else if (str::Eq(action, StrL("add")) || str::Eq(action, StrL("update"))) {
        // the fields as typed, then the button
        w->editText->SetText(arg1);
        w->editColor->SetText(arg2);
        if (str::Eq(action, StrL("add"))) {
            w->OnAdd();
        } else {
            w->OnUpdate();
        }
    } else if (str::Eq(action, StrL("remove"))) {
        w->OnRemove();
    } else if (str::Eq(action, StrL("up"))) {
        w->OnMoveUp();
    } else if (str::Eq(action, StrL("down"))) {
        w->OnMoveDown();
    } else if (str::Eq(action, StrL("ok"))) {
        w->OnOk();
        return str::DupTemp(StrL("closed\n"));
    } else if (str::Eq(action, StrL("cancel"))) {
        w->OnCancel();
        return str::DupTemp(StrL("closed\n"));
    }
    return ManageStampsStateTemp(&w->m);
}
