/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

// ng: the two controls orig's dialogs build out of win32 that gpui does not
// hand us ready-made: a drop-down whose selection we poll (gpui's Select
// reports a change through an entity subscription, which would outlive the
// dialog) and the editable drop-down, which is an Input plus that Select.
// Include after gui/GpuiBridge.h.

struct DialogSelect {
    gpui::App* app = nullptr;
    gpui::Entity<gpui::component::SelectState> state;
    // the Select keeps a pointer to this array, so it lives as long as the
    // dialog does; `titles` owns the strings the items point at
    Vec<gpui::component::SearchableItem> items;
    StrVec titles;
    int sel = -1;

    void Init(gpui::App* app);
    void SetItems(const StrVec& strings, int selected);
    void SetSel(gpui::App* app, int selected);
    void Free();
    // reads the selection back from gpui; true when the user changed it
    bool PollChanged(gpui::App* app);
    Str SelText() const;
    gpui::El* Build(gpui::Ctx* cx, Str id, float w, bool disabled = false);

    // orig's editable combo box (CBS_DROPDOWN): `edit` with a drop-down arrow
    // at its right end, in one box. The list of the items opens under the box
    // and picking a row puts its text into the field; Up / Down in the field
    // step through the items, F4 and Alt + Down open the list.
    // dy: the box's height, for orig's 23 in a dialog window; 0: gpui's
    gpui::El* BuildCombo(gpui::Ctx* cx, Str id, gpui::InputState* edit, float w, bool disabled = false, float dy = 0,
                         float fontPx = 0);
    // set once a row was picked, until asked; lets a dialog react to a pick
    bool TakeComboPicked();
    void OpenCombo();
    // the same for a pick with the mouse out of the dropped list only
    bool TakeComboListPick();

    gpui::EntityId comboView = {};
    bool hasComboView = false;
    gpui::InputState* comboEdit = nullptr;
    gpui::Bounds comboBounds{};
    // the window the box was built in last: its root draws the dropped list
    gpui::Window* comboWin = nullptr;
    bool comboPicked = false;
    bool comboListPick = false;
    // the list under the box is dropped; its scroll offset
    bool comboOpen = false;
    float comboScrollY = 0;
};

// ng: OpenPopupMenuAt focuses the trigger before PopupMenuOpen, so a picked
// item runs from the element that opened the menu. The menu's trap then takes
// the keyboard, which is where arrows, Enter and Escape dispatch. Every
// context / drop-down menu goes through TrackPopup() when built (a DialogSelect
// tracks itself); while one is open the shell leaves those keys to it and Esc
// closes only the popup.
gpui::component::PopupMenu* TrackPopup(gpui::Ctx* cx, gpui::component::PopupMenu* menu);
bool IsTrackedPopupOpen(gpui::Ctx* cx);
// for -dbg-control's TestUiState, which has no frame context
bool IsTrackedPopupOpenInApp(gpui::App* app);
void AppendPopupMenuBounds(gpui::Ctx* cx, gpui::PopupMenuState* st, Vec<gpui::Bounds>& out);
void TrackedPopupBounds(gpui::Ctx* cx, Vec<gpui::Bounds>& out);
// ng: component::ContextMenu opens its popup from its own right-button press.
// orig's context menus open when the button is released, or from the keyboard,
// so the wrapped element stops that press (gpui::WindowStopPropagation) and
// the port opens the popup itself; x / y are relative to the wrapped element
gpui::El* BuildContextMenu(gpui::component::ContextMenu* context);
void OpenPopupMenuAt(gpui::Ctx* cx, gpui::Entity<gpui::PopupMenuState> menu, float x, float y);
bool IsContextClick(gpui::MouseButton button, gpui::Modifiers mods);

// A tooltip asked for from an element's hover listener. gpui hides the
// window's tooltip right after it ran the hover listeners of an element
// without a Tip() of its own, which cancelled a gpui::TooltipRequestShow()
// made in the listener; these make the request once gpui is done with the
// mouse move.
void HoverTooltipShow(gpui::Ctx* cx, Str tip, gpui::Bounds at, int placement = -1);
// the same in `win`, for an element of a window too small for a tooltip
void HoverTooltipShowIn(gpui::App* app, gpui::Window* win, Str tip, gpui::Bounds at, int placement = -1);
void HoverTooltipHideIn(gpui::Window* win);
void HoverTooltipHide(gpui::Ctx* cx);
void HoverTooltipHideBar(gpui::Window* barFrame, bool hovered, bool inBarWindow, gpui::Ctx* cx);
bool DismissTrackedPopup(gpui::Ctx* cx);

// gpui draws a ScrollY() box at the offset it is handed and reports the wheel
// and the scrollbar through OnScroll, so a list that is to scroll keeps the
// offset and feeds it back. This returns `scrollY` moved just enough to show
// row `row` of `nRows` rows of `rowDy` in a view `viewDy` tall.
float DialogScrollToRow(float scrollY, int row, int nRows, float rowDy, float viewDy);

gpui::El* VirtualRows(gpui::Ctx* cx, gpui::Str id, int count, float rowH, float viewH, float scrollY,
                      gpui::VirtualRowFn row, void* user, const float* sizes = nullptr);

// the height a FlexCol list of `nRows` rows gets between MinH and MaxH, less
// its border
// An element with TextDirection(Ltr) stays as it is, with all in it
void MirrorDialogForRtl(gpui::El* el);
// whether the rows of the lists built from here on are mirrored too
void MirrorDialogRows(bool mirror);
// builds a dialog, bar or panel of the frame, mirrored in a right-to-left UI
struct MainWindow;
gpui::El* BuildForDirection(gpui::El* (*build)(MainWindow*, gpui::Ctx*), MainWindow* win, gpui::Ctx* cx);
float DialogListViewDy(int nRows, float rowDy, float minDy, float maxDy, float borderDy = 1);

// orig's dialog access keys (the '&' in a dialog template's labels). A dialog
// passes each label through one of the DlgAccel*() calls while it builds: the
// '&' is stripped, the key is remembered for this frame with what it does, and
// DlgAccelUnderline() underlines the letter under the menus' rule (from an Alt
// press until the dialog is gone, or always with SPI_GETKEYBOARDCUES). The
// shell hands Alt + letter - and the bare letter while no text field has the
// focus, as IsDialogMessage does - to DlgAccelOnKey().

// a button, a checkbox or a radio button: the key clicks it
gpui::Str DlgAccelClick(gpui::Ctx* cx, Str label, gpui::Listener onClick, bool disabled = false);
// the label of an input: the key focuses the input
gpui::Str DlgAccelInput(gpui::Ctx* cx, Str label, gpui::InputState* input);
// the label of a drop-down: the key focuses it
gpui::Str DlgAccelSelect(gpui::Ctx* cx, Str label, DialogSelect* select);
// the label of a control with a gpui focus id (a slider): the key focuses it
gpui::Str DlgAccelFocus(gpui::Ctx* cx, Str label, int focusId);
// the label alone: stripped and underlined, the key does nothing
gpui::Str DlgAccelNone(gpui::Ctx* cx, Str label);
// underlines the access key of `text` (what a DlgAccel*() call returned) in
// the text element showing it inside `el`; returns `el`
gpui::El* DlgAccelUnderline(gpui::Ctx* cx, gpui::El* el, gpui::Str text);
// a text element for a DlgAccel*() label, underlined when the cues are on
gpui::El* DlgAccelText(gpui::Ctx* cx, gpui::Str text);

// orig's default button (WindowBase::ActivateOnEnter): what Enter runs in the
// dialog being built when the focus is not on a button of its own.
// fromInputs: also when a text field has the focus and no Enter handler
void DlgSetDefault(gpui::Ctx* cx, gpui::Listener onOk, bool fromInputs = false);
bool DlgDefaultOnEnter(gpui::Ctx* cx, bool editFocused);

// ng: orig's dialogs are windows of their own. A dialog the port builds as a
// gpui Dialog (a card over the frame) can be shown in such a window instead
// where the platform has them (gui/ToolWindow.h), without a layout of its
// own: DlgWindowOpen() makes the window (owned by the main window, which is
// disabled while a modal one is up), the dialog's build function is called
// with the window's context, and DlgIntoEl() - in place of
// Dialog::IntoEl() - then gives the body and the buttons alone. The window is
// as wide as the Dialog says and as tall as that content, centered on the
// main window (orig's HwndCenterDialog).
struct MainWindow;
struct ToolWindow;
struct DlgWindowSpec {
    // how the automation channel names it (TestToolWindow)
    const char* name = nullptr;
    Str (*title)() = nullptr;
    // orig's RunModalWindow; false for one of orig's modeless dialogs, which
    // have no owner
    bool modal = true;
    // a modeless dialog that orig gives an owner: above the main window and
    // closed with it, but the main window stays enabled
    bool owned = false;
    // orig's closeOnEsc
    bool closeOnEsc = true;
    // the dialog's build function; it must build when DlgWindowIsHost(cx)
    gpui::El* (*build)(MainWindow* win, gpui::Ctx* cx) = nullptr;
    // Esc and the close box
    void (*close)() = nullptr;
    // Up / Down for a dialog with a list; true when taken
    bool (*onArrow)(int dir, bool editFocused) = nullptr;
    // Enter outside a text field, for a dialog without a DlgSetDefault()
    void (*onEnter)() = nullptr;
    // every key before anything else sees it, for a dialog that captures a
    // key combination; true when taken. onKeyUp: the same for a key going up
    bool (*onKey)(MainWindow* win, int vk, bool ctrl, bool shift, bool alt) = nullptr;
    void (*onKeyUp)(MainWindow* win, int vk, bool ctrl, bool shift, bool alt) = nullptr;
    // for a dialog without an owner, which orig keeps when its main window
    // closes: the window stays while another main window is left, belongs to
    // `newOwner` from then on, and the dialog is told so
    void (*onOwnerClosed)(MainWindow* newOwner) = nullptr;
    // the client width (dips) when the dialog's build function gives the
    // window orig's layout (DlgWinContent); 0: the Dialog's own width
    float clientDx = 0;
    // the window can be dragged wider, down to minClientDx; its height stays
    // the content's
    bool resizable = false;
    float minClientDx = 0;
    // the user dragged it to `clientDx` wide
    void (*onResized)(float clientDx) = nullptr;
};
// null where the dialog stays in the frame
ToolWindow* DlgWindowOpen(const DlgWindowSpec& spec, MainWindow* win);
// closes it and clears *tw
void DlgWindowClose(ToolWindow** tw);
void DlgWindowsCloseFor(MainWindow* win);
// true while `cx` is such a window's
bool DlgWindowIsHost(gpui::Ctx* cx);
// the window whose build / close / key callback is running, for a dialog
// that has several windows up at once. Only good for comparing
ToolWindow* DlgWindowCurrent();
gpui::El* DlgIntoEl(gpui::Ctx* cx, gpui::component::Dialog* dlg);

// orig's dialog sizes at 96 dpi: the 12 px app font and a 23 high edit
constexpr float kDlgWinFontPx = 12;
constexpr float kDlgWinEditDy = 23;
// the width of `label` (its '&' dropped) in the app font, in dips
float DlgWinTextDx(gpui::Ctx* cx, Str label, float fontPx = kDlgWinFontPx);
// in place of DlgIntoEl(): `col` is the whole content, laid out by the
// dialog; the window gets spec.clientDx and the column's height
gpui::El* DlgWinContent(gpui::Ctx* cx, gpui::El* col);

// the redrawn dialogs' pieces, in the tool dialogs' layout (PdfToolsCommon.h)
enum class DlgField {
    Plain,
    Underlined,
    Password
};
gpui::El* DlgCaption(gpui::Ctx* cx, Str s);
gpui::El* DlgLine(gpui::Ctx* cx, Str label, float labelDx, Str id, gpui::InputState* edit, DlgField kind);
gpui::El* DlgFooter(gpui::Ctx* cx, Str okLabel, gpui::Listener onOk, gpui::Listener onCancel, gpui::El* extra = nullptr,
                    bool okDisabled = false);
// a list's rows: the text on a rounded selection, in line with the fields
constexpr float kDlgListRowDy = 24;
gpui::El* DlgListRow(gpui::Ctx* cx, Str id, Str text, bool selected, gpui::Listener onClick, Str meta = {});
gpui::El* DlgListBox(gpui::Ctx* cx, gpui::El* list);
// a row of controls as tall as a list's row; a muted label for it, `dx` wide
// (0: its own width); what a label of `s` takes in that font
gpui::El* DlgFieldRow(gpui::Ctx* cx);
gpui::El* DlgFieldLabel(gpui::Ctx* cx, Str s, float dx);
float DlgFieldLabelDx(gpui::Ctx* cx, Str s);
// a muted heading inside a section
gpui::El* DlgSectionHeader(gpui::Ctx* cx, Str s);
// controls between two hairlines, padded as the tool dialogs pad them
gpui::El* DlgSection(gpui::Ctx* cx);
// a checkbox or a radio button, with orig's access key
enum class DlgCheckKind {
    Checkbox,
    Radio
};
gpui::El* DlgCheck(gpui::Ctx* cx, Str id, Str label, bool checked, gpui::Listener onClick,
                   DlgCheckKind kind = DlgCheckKind::Checkbox, bool disabled = false);
gpui::El* DlgToolContent(gpui::Ctx* cx, gpui::El* col, Str title, float dx, gpui::Listener onCancel);
gpui::El* DlgFrameCard(gpui::Ctx* cx, gpui::El* col, Str title, float dx, gpui::Listener onClose);

// the dialog window that has the input of `win`'s program: a modal one, or
// the active one. -dbg-control's TestInput and TestUiState follow it
gpui::Window* DlgWindowInputTarget(MainWindow* win);

// the dropped list of the open editable combo box, if any and if its box is
// in this window. ng: the shell (or a tool window's root) adds it to its
// root, over the dialog, because a dialog clips what is inside it and a combo
// box's list hangs over the dialog's edge
gpui::El* DialogComboListBuild(gpui::Ctx* cx);

// where that list ends (dips from the top of `win`); 0 when none is dropped
// there. A dialog window grows to it, since the list cannot leave the window
float DialogComboListBottom(gpui::Window* win);

// the shell's side
void DlgAccelBeginFrame(gpui::Window* win);
void DlgAccelWindowClosed(gpui::Window* win);
void DlgAccelOnAlt();
bool DlgAccelOnKey(gpui::Ctx* cx, int vk, bool alt, bool ctrl, bool editFocused);

// a gpui Checkbox / Radio / Button with orig's label: sets the stripped label
// and the click handler, registers the access key and underlines it
template <typename T>
gpui::El* DlgAccelEl(gpui::Ctx* cx, T* ctrl, Str label, gpui::Listener onClick, bool disabled = false) {
    gpui::Str text = DlgAccelClick(cx, label, onClick, disabled);
    return DlgAccelUnderline(cx, ctrl->Label(text)->OnClick(onClick)->IntoEl(), text);
}

// a key in a small outline, muted; in the text color when `active`. The
// palette and the settings dialog draw their key hints with it
gpui::El* DlgKeyCap(gpui::Ctx* cx, Str key, bool active = false);
// a hairline across the dialog
gpui::El* DlgHairline(gpui::Ctx* cx);
// the one filled button of a dialog: the text color, as orig draws it
constexpr float kDlgBtnDy = 26;
constexpr float kDlgBtnPadDx = 12;
constexpr float kDlgBtnRadius = 4;
constexpr float kDlgBtnFontPx = 13;
constexpr int kDlgBtnShift = 28;
// fontPx: in the window's rem, for a window that changes it
gpui::El* DlgFilledButton(gpui::Ctx* cx, gpui::Str id, Str label, gpui::Listener onClick, bool disabled = false,
                          float fontPx = kDlgBtnFontPx);
// a quiet one: muted words that fill on hover
gpui::El* DlgGhostButton(gpui::Ctx* cx, gpui::Str id, Str label, gpui::Listener onClick, bool disabled = false,
                         float fontPx = kDlgBtnFontPx);
// orig's edit boxes: Edit (withFrame / withBorder) or an editable DropDown
enum class EditLook {
    Frame, // a 1px edge that focus doesn't change
    Combo, // a 1px edge that turns the highlight color while focused
};
gpui::El* EditStyle(gpui::Ctx* cx, gpui::El* field, gpui::InputState* edit, EditLook look, float radius = 0);
// a bare input over a line in `underline`; the caller sizes the box
gpui::El* DlgUnderlineInput(gpui::Ctx* cx, gpui::Str id, gpui::InputState* edit, float fontPx, Color underline,
                            bool masked = false, bool disabled = false);

// gpui's Dialog draws OK / Cancel itself unless the caller gives it a footer,
// and then it draws nothing else. orig's dialogs with an extra button (Help,
// Reset to defaults, Remove, Open Settings File) need the whole row, so this
// puts `extra` on the left and the two standard buttons on the right.
template <typename V>
gpui::El* DialogFooter(gpui::Ctx* cx, gpui::El* extra, gpui::Entity<V> ent, Str okText, Str cancelText,
                       void (*onOk)(V*, gpui::Ctx*, const gpui::ClickEvent*),
                       void (*onCancel)(V*, gpui::Ctx*, const gpui::ClickEvent*)) {
    gpui::El* row = gpui::Div(cx->a)->FlexRow()->W(gpui::kFill)->ItemsCenter()->Gap(8);
    if (extra) {
        row->Child(extra);
    }
    row->Child(gpui::Div(cx->a)->Flex1());
    DlgSetDefault(cx, gpui::ListenTo(ent, onOk), true);
    row->Child(DlgAccelEl(cx, gpui::component::Button::New(cx, GStrL("dlg-cancel"))->WithSize(gpui::UiSize::Small),
                          cancelText, gpui::ListenTo(ent, onCancel)));
    row->Child(DlgAccelEl(cx,
                          gpui::component::Button::New(cx, GStrL("dlg-ok"))->Primary()->WithSize(gpui::UiSize::Small),
                          okText, gpui::ListenTo(ent, onOk)));
    return row;
}
bool MenuCuesAlways();
void MenuCuesRefresh();
TempStr InputTextTemp(gpui::InputState* e);
