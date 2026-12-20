/* Copyright 2024 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Win.h"

#include "gui/UIModels.h"

#include "gui/Layout.h"
#include "gui/win/WinGui.h"
#include "gui/PlatformFont.h"
#include "gui/GuiColors.h"
#include "gui/Gfx.h"
#include "gui/Dpi.h"

//--- TreeView

/*
- https://docs.microsoft.com/en-us/windows/win32/controls/tree-view-control-reference

Tree view, checkboxes and other info:
- https://devblogs.microsoft.com/oldnewthing/20171127-00/?p=97465
- https://devblogs.microsoft.com/oldnewthing/20171128-00/?p=97475
- https://devblogs.microsoft.com/oldnewthing/20171129-00/?p=97485
- https://devblogs.microsoft.com/oldnewthing/20171130-00/?p=97495
- https://devblogs.microsoft.com/oldnewthing/20171201-00/?p=97505
- https://devblogs.microsoft.com/oldnewthing/20171204-00/?p=97515
- https://devblogs.microsoft.com/oldnewthing/20171205-00/?p=97525
-
https://stackoverflow.com/questions/34161879/how-to-remove-checkboxes-on-specific-tree-view-items-with-the-tvs-checkboxes-sty
*/

static Kind kindTreeView = "treeView";

TreeView::TreeView() {
    kind = kindTreeView;
}

TreeView::~TreeView() {
    str::Free(emptyText);
}

void TreeView::SetEmptyText(Str s) {
    if (str::Eq(s, emptyText)) {
        return;
    }
    str::ReplaceWithCopy(&emptyText, s);
    if (hwnd && TreeView_GetCount(hwnd) == 0) {
        HwndInvalidate(hwnd);
    }
}

// the empty tree's message, over what the tree painted: dimmed text, wrapped
// and centered in a band near the top
static void PaintEmptyText(TreeView* tv) {
    HWND hwnd = tv->hwnd;
    Rect rc = HwndClientRect(hwnd);
    int dpi = DpiGetForHwnd(hwnd);
    int padX = DpiScaleByDpi(dpi, 12);
    int padY = DpiScaleByDpi(dpi, 16);
    Rect r = {rc.x + padX, rc.y + padY, rc.dx - (2 * padX), rc.dy - padY};
    if (r.dx <= 0 || r.dy <= 0) {
        return;
    }
    Color bg = !IsSpecialColor(tv->bgColor) ? tv->bgColor
                                            : (gColsWin[kColWinBg] != kColorUnset ? gColsWin[kColWinBg] : kColWhite);
    Color fg = !IsSpecialColor(tv->textColor)
                   ? tv->textColor
                   : (gColsWin[kColWinText] != kColorUnset ? gColsWin[kColWinText] : kColBlack);
    u8 alpha = (gGuiRoundedPopups && !IsLightColor(bg)) ? 0xc5 : 0x9e;
    Color col = BlendOver(fg, bg, alpha);
    HDC hdc = GetDC(hwnd);
    if (!hdc) {
        return;
    }
    {
        DoubleBuffer buffer(hwnd, r);
        GfxHdc gfx(buffer.GetDC());
        // clear the band first so partial-expose repaints don't smudge ClearType
        gfx.FillRect(r, bg);
        gfx.DrawText(tv->emptyText, r, gfxTextCenter | gfxTextWrap, tv->GetFont(), col);
        buffer.Flush(hdc);
    }
    ReleaseDC(hwnd, hdc);
}

HWND TreeView::Create(const CreateArgs& args) {
    shouldEraseBackground = false;
    onWndProc = MkMethod1<TreeView, ControlBase::WndProcEvent*, &TreeView::WndProc>(this);
    onNotifyReflect = MkMethod1<TreeView, ControlBase::NotifyReflectEvent*, &TreeView::OnNotifyReflect>(this);
    CreateControlArgs cargs;
    cargs.className = WC_TREEVIEWW;
    cargs.parent = args.parent;
    cargs.font = args.font;
    cargs.style = WS_CHILD | WS_VISIBLE | WS_TABSTOP;
    cargs.style |= TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS;
    cargs.style |= TVS_TRACKSELECT | TVS_NOHSCROLL | TVS_INFOTIP;
    // nothing handles TVN_BEGINDRAG; without this the control runs a modal
    // drag-detect loop on every button-down, which never ends for a synthetic
    // (sent) click that has no button-up behind it
    cargs.style |= TVS_DISABLEDRAGDROP;
    cargs.exStyle = args.exStyle;
    cargs.isRtl = args.isRtl;

    idealSize = {48, 120}; // arbitrary
    fullRowSelect = args.fullRowSelect;

    if (fullRowSelect) {
        cargs.style |= TVS_FULLROWSELECT;
        cargs.style &= ~TVS_HASLINES;
    }
    bool strippedLines = false;
    if (gGuiRoundedPopups && !fullRowSelect && (cargs.style & TVS_HASLINES)) {
        // no dotted hierarchy lines in windows 11; keep TVS_LINESATROOT for root chevrons
        cargs.style &= ~TVS_HASLINES;
        strippedLines = true;
    }

    ControlBase::CreateControl(cargs);
    if (!hwnd) {
        return nullptr;
    }
    if (strippedLines) {
        SetPropW(hwnd, L"SumatraStrippedHasLines", (HANDLE)1);
    }

    if (IsWindowsVistaOrGreater()) {
        SendMessageW(hwnd, TVM_SETEXTENDEDSTYLE, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
    }
    SetWindowTheme(hwnd, L"Explorer", nullptr);

    TreeView_SetUnicodeFormat(hwnd, true);

    SetToolTipsDelayTime(TTDT_AUTOPOP, 32767);
    if (gGuiRoundedPopups) {
        HWND tt = GetToolTipsHwnd();
        if (tt && (gGuiRoundedPopups || GetPropW(tt, L"SumatraTooltipRounded"))) {
            TooltipApplyTheme(tt);
        }
    }

    // must be done at the end. Doing  HwndSetWindowStyle() sends bogus (?)
    // TVN_ITEMCHANGED notification. As an alternative we could ignore TVN_ITEMCHANGED
    // if hItem doesn't point to an TreeItem

    return hwnd;
}

Size TreeView::GetIdealSize() {
    return {idealSize.dx, idealSize.dy};
}

void TreeView::SetBounds(Rect bounds) {
    int prevDx = lastBounds.dx;
    ControlBase::SetBounds(bounds);
    // Width changes (sidebar splitter) need a new paint so ellipsis and
    // full-row selection match the new clip. Height-only (window resize)
    // must not: MoveWindow copies the rows and only the new strip paints.
    if (hwnd && bounds.dx != prevDx) {
        RemeasureItems();
        HwndInvalidate(hwnd, false);
    }
}

void TreeView::SetToolTipsDelayTime(int type, int timeInMs) {
    ReportIf(!IsValidDelayType(type));
    ReportIf(timeInMs < 0);
    ReportIf(timeInMs > 32767);
    HWND hwndToolTips = GetToolTipsHwnd();
    SendMessageW(hwndToolTips, TTM_SETDELAYTIME, type, (LPARAM)timeInMs);
}

// https://docs.microsoft.com/en-us/windows/win32/controls/tvm-gettooltips
HWND TreeView::GetToolTipsHwnd() {
    return TreeView_GetToolTips(hwnd);
}

HTREEITEM TreeView::GetHandleByTreeItem(TreeItem item) {
    if (!treeModel) {
        return nullptr;
    }
    auto h = (HTREEITEM)treeModel->GetUserData(item);
    if (h || !lazyChildren) {
        return h;
    }
    // not inserted yet: insert from the nearest inserted ancestor down
    TreeItem parent = treeModel->Parent(item);
    if (parent == TreeModel::kNullItem || parent == treeModel->Root()) {
        return nullptr; // top-level items are always inserted
    }
    EnsureChildrenPopulated(parent, GetHandleByTreeItem(parent));
    return (HTREEITEM)treeModel->GetUserData(item);
}

// the result only valid until the next GetItem call
static TVITEMW* GetTVITEM(TreeView* tree, HTREEITEM hItem) {
    TVITEMW* ti = &tree->item;
    ZeroStruct(ti);
    ti->hItem = hItem;
    // https: // docs.microsoft.com/en-us/windows/win32/api/commctrl/ns-commctrl-tvitemexa
    ti->mask = TVIF_HANDLE | TVIF_PARAM | TVIF_STATE | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    ti->stateMask = TVIS_SELECTED | TVIS_CUT | TVIS_DROPHILITED | TVIS_BOLD | TVIS_EXPANDED | TVIS_STATEIMAGEMASK;
    BOOL ok = TreeView_GetItem(tree->hwnd, ti);
    if (!ok) {
        return nullptr;
    }
    return ti;
}

static TVITEMW* GetTVITEM(TreeView* tree, TreeItem ti) {
    HTREEITEM hi = tree->GetHandleByTreeItem(ti);
    return GetTVITEM(tree, hi);
}

// expand if collapse, collapse if expanded
static void TreeViewToggle(TreeView* tree, HTREEITEM hItem, bool recursive) {
    HWND hTree = tree->hwnd;
    tree->EnsureChildrenPopulated(tree->GetTreeItemByHandle(hItem), hItem);
    HTREEITEM child = TreeView_GetChild(hTree, hItem);
    if (!child) {
        // only applies to nodes with children
        return;
    }

    TVITEMW* item = GetTVITEM(tree, hItem);
    if (!item) {
        return;
    }
    uint flag = TVE_EXPAND;
    bool isExpanded = bit::IsMaskSet(item->state, TVIS_EXPANDED);
    if (isExpanded) {
        flag = TVE_COLLAPSE;
    }
    if (recursive) {
        TreeViewExpandRecursively(hTree, hItem, flag, false);
    } else {
        TreeView_Expand(hTree, hItem, flag);
    }
}

static bool HandleKey(TreeView* tree, WPARAM wp) {
    HWND hwnd = tree->hwnd;
    // consistently expand/collapse whole (sub)trees
    if (VK_MULTIPLY == wp) {
        if (IsShiftPressed()) {
            TreeViewExpandRecursively(hwnd, TreeView_GetRoot(hwnd), TVE_EXPAND, false);
        } else {
            TreeViewExpandRecursively(hwnd, TreeView_GetSelection(hwnd), TVE_EXPAND, true);
        }
    } else if (VK_DIVIDE == wp) {
        if (IsShiftPressed()) {
            HTREEITEM root = TreeView_GetRoot(hwnd);
            if (!TreeView_GetNextSibling(hwnd, root)) {
                root = TreeView_GetChild(hwnd, root);
            }
            TreeViewExpandRecursively(hwnd, root, TVE_COLLAPSE, false);
        } else {
            TreeViewExpandRecursively(hwnd, TreeView_GetSelection(hwnd), TVE_COLLAPSE, true);
        }
    } else if (wp == 13) {
        // this is Enter key
        bool recursive = IsShiftPressed();
        TreeViewToggle(tree, TreeView_GetSelection(hwnd), recursive);
    } else {
        return false;
    }
    TreeView_EnsureVisible(hwnd, TreeView_GetSelection(hwnd));
    return true;
}

void TreeView::WndProc(ControlBase::WndProcEvent* ev) {
    HWND hwnd = ev->hwnd;
    UINT msg = ev->msg;
    WPARAM wparam = ev->wparam;
    LPARAM lparam = ev->lparam;
    TreeView* w = this;

    if ((msg == WM_HSCROLL || msg == WM_MOUSEHWHEEL) && onCustomDraw.IsValid()) {
        int oldPos = GetScrollPos(hwnd, SB_HORZ);
        ev->result = FinalWindowProc(msg, wparam, lparam);
        ev->didHandle = true;
        if (GetScrollPos(hwnd, SB_HORZ) != oldPos) {
            // Native scrolling moves existing pixels, including custom labels anchored to the client edge.
            HwndInvalidate(hwnd);
        }
        return;
    }

    // The tree also scrolls sideways without WM_HSCROLL: Left / Right keys, and
    // TVM_ENSUREVISIBLE when the selection follows the page. It copies the old
    // pixels over either way, so catch the move at the next paint.
    if (msg == WM_PAINT && onCustomDraw.IsValid()) {
        int scrollX = GetScrollPos(hwnd, SB_HORZ);
        if (scrollX != customDrawScrollX) {
            customDrawScrollX = scrollX;
            HwndInvalidate(hwnd);
        }
    }

    if (msg == WM_PAINT && len(emptyText) > 0 && TreeView_GetCount(hwnd) == 0) {
        ev->result = FinalWindowProc(msg, wparam, lparam);
        ev->didHandle = true;
        PaintEmptyText(w);
        return;
    }
    // the centered message moves with the width: repaint it all
    if (msg == WM_SIZE && len(emptyText) > 0 && TreeView_GetCount(hwnd) == 0) {
        HwndInvalidate(hwnd);
    }

    if (WM_RBUTTONDOWN == msg) {
        // this is needed to make right click trigger context menu
        // otherwise it gets turned into NM_CLICK and it somehow
        // blocks WM_RBUTTONUP, which is a trigger for WM_CONTEXTMENU
        ev->result = DefWindowProcW(hwnd, msg, wparam, lparam);
        ev->didHandle = true;
        return;
    }

    // A 0-sized tree scrolls a newly selected item to just above its top.
    if (WM_SIZE == msg && revealSelOnSize && LOWORD(lparam) > 0 && HIWORD(lparam) > 0) {
        revealSelOnSize = false;
        ev->result = FinalWindowProc(msg, wparam, lparam);
        ev->didHandle = true;
        TreeView_EnsureVisible(hwnd, TreeView_GetSelection(hwnd));
        return;
    }

    if (WM_KEYDOWN == msg) {
        // Enter is handled here (expand/collapse) before DefWindowProc, so TVN_KEYDOWN
        // never fires for it. Let onKeyDown run first — Favorites uses Enter to open
        // the selected item (sidebar and full-window tab); Toc leaves result 0 so
        // the default toggle still applies.
        if (wparam == VK_RETURN && onKeyDown.IsValid()) {
            KeyDownEvent kev{};
            kev.treeView = w;
            kev.keyCode = (int)wparam;
            onKeyDown.Call(&kev);
            if (kev.result != 0) {
                ev->result = 0;
                ev->didHandle = true;
                return;
            }
        }
        if (HandleKey(w, wparam)) {
            ev->result = 0;
            ev->didHandle = true;
            return;
        }
    }

    // Swallow WM_CHAR for Enter after we handled WM_KEYDOWN so Windows does not
    // play the default "invalid key" beep (e.g. opening a favorite with Enter).
    if (WM_CHAR == msg && (wparam == VK_RETURN || wparam == '\r' || wparam == '\n')) {
        ev->result = 0;
        ev->didHandle = true;
    }
}

bool TreeView::IsExpanded(TreeItem ti) {
    TVITEMW* item = GetTVITEM(this, ti);
    return item && bit::IsMaskSet(item->state, TVIS_EXPANDED);
}

// https://docs.microsoft.com/en-us/windows/win32/api/commctrl/nf-commctrl-treeview_getitemrect
bool TreeView::GetItemRect(TreeItem ti, bool justText, Rect& r) {
    HTREEITEM hi = GetHandleByTreeItem(ti);
    BOOL b = toBOOL(justText);
    RECT rc{};
    BOOL ok = TreeView_GetItemRect(hwnd, hi, &rc, b);
    if (ok) {
        r = ToRect(rc);
    }
    return ok == TRUE;
}

TreeItem TreeView::GetSelection() {
    HTREEITEM hi = TreeView_GetSelection(hwnd);
    return GetTreeItemByHandle(hi);
}

bool TreeView::SelectItem(TreeItem ti) {
    HTREEITEM hi = nullptr;
    if (ti != TreeModel::kNullItem) {
        hi = GetHandleByTreeItem(ti);
    }
    if (hi && hi == TreeView_GetSelection(hwnd)) {
        return true;
    }
    // TVM_SELECTITEM focuses the tree, which activates the parent frame and
    // buries other top-level windows (annotations editor, command palette).
    HWND prev = ::GetFocus();
    BOOL ok = TreeView_SelectItem(hwnd, hi);
    revealSelOnSize = hi && HwndClientRect(hwnd).IsEmpty();
    if (prev && prev != hwnd && ::GetFocus() == hwnd) {
        ::SetFocus(prev);
    }
    return ok == TRUE;
}

void TreeView::SetColors(Color textCol, Color bgCol) {
    ControlBase::SetColors(textCol, bgCol);
    if (!IsSpecialColor(textCol)) {
        TreeView_SetTextColor(hwnd, textCol);
    } else if (textCol == kColorUnset) {
        TreeView_SetTextColor(hwnd, CLR_DEFAULT);
    }
    if (!IsSpecialColor(bgCol)) {
        TreeView_SetBkColor(hwnd, bgCol);
    } else if (bgCol == kColorUnset) {
        TreeView_SetBkColor(hwnd, CLR_DEFAULT);
    }
    HWND tt = GetToolTipsHwnd();
    if (tt && (gGuiRoundedPopups || GetPropW(tt, L"SumatraTooltipRounded"))) {
        TooltipApplyTheme(tt);
    }
    // restore TVS_HASLINES and row height when switching back from Win11 to Classic
    if (!fullRowSelect) {
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if (gGuiRoundedPopups && (style & TVS_HASLINES)) {
            SetPropW(hwnd, L"SumatraStrippedHasLines", (HANDLE)1);
            SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~TVS_HASLINES);
        } else if (!gGuiRoundedPopups && GetPropW(hwnd, L"SumatraStrippedHasLines")) {
            RemovePropW(hwnd, L"SumatraStrippedHasLines");
            SetWindowLongPtrW(hwnd, GWL_STYLE, style | TVS_HASLINES);
        }
    }
    if (!gGuiRoundedPopups && win11RowDy) {
        TreeView_SetItemHeight(hwnd, -1);
    }
    if (!gGuiRoundedPopups && GetPropW(hwnd, L"SumatraForcedNoHScroll")) {
        RemovePropW(hwnd, L"SumatraForcedNoHScroll");
        if (!wrapText) {
            LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            if (style & TVS_NOHSCROLL) {
                SetWindowLongPtrW(hwnd, GWL_STYLE, style & ~TVS_NOHSCROLL);
            }
        }
    }
}

void TreeView::ExpandAll() {
    SuspendRedraw();
    auto* root = TreeView_GetRoot(this->hwnd);
    TreeViewExpandRecursively(this->hwnd, root, TVE_EXPAND, false);
    ResumeRedraw();
}

// TreeView_DeleteAllItems during scrollbar thumb tracking leaves mouse capture
// stuck and breaks menu clicks until the user activates the control again.
static void CancelInProgressInteraction(HWND hwnd) {
    if (!hwnd) {
        return;
    }
    HWND cap = GetCapture();
    if (!cap) {
        return;
    }
    if (cap != hwnd && !IsChild(hwnd, cap)) {
        return;
    }
    SendMessageW(cap, WM_CANCELMODE, 0, 0);
}

void TreeView::Clear() {
    treeModel = nullptr;

    HWND hwnd = this->hwnd;
    CancelInProgressInteraction(hwnd);
    ::SendMessageW(hwnd, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(hwnd);
    SendMessageW(hwnd, WM_SETREDRAW, TRUE, 0);
    uint flags = RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN;
    ::RedrawWindow(hwnd, nullptr, nullptr, flags);
}

// get the item at a given (x,y) position in the window
TreeItem TreeView::GetItemAt(int x, int y) {
    TVHITTESTINFO ht{};
    ht.pt = {x, y};
    TreeView_HitTest(hwnd, &ht);
    return GetTreeItemByHandle(ht.hItem);
}

// true if the mouse is over `ti`'s row (and over this tree, not a window on
// top of it): the hot-tracked item, which custom draw's CDIS_HOT doesn't
// report in every draw stage
bool TreeView::IsItemUnderMouse(TreeItem ti) {
    POINT pt{};
    if (!hwnd || !GetCursorPos(&pt) || WindowFromPoint(pt) != hwnd) {
        return false;
    }
    ScreenToClient(hwnd, &pt);
    TVHITTESTINFO ht{};
    ht.pt = pt;
    TreeView_HitTest(hwnd, &ht);
    return ht.hItem && ht.hItem == GetHandleByTreeItem(ti);
}

TreeItem TreeView::GetTreeItemByHandle(HTREEITEM item) {
    if (item == nullptr) {
        return TreeModel::kNullItem;
    }
    auto* tvi = GetTVITEM(this, item);
    if (!tvi) {
        return TreeModel::kNullItem;
    }
    TreeItem res = (TreeItem)(tvi->lParam);
    return res;
}

static void FillTVITEM(TVITEMEXW* tvitem, TreeModel* tm, TreeItem ti) {
    uint mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
    tvitem->mask = mask;

    uint stateMask = TVIS_EXPANDED;
    uint state = 0;
    if (tm->IsExpanded(ti)) {
        state = TVIS_EXPANDED;
    }

    tvitem->state = state;
    tvitem->stateMask = stateMask;
    tvitem->lParam = static_cast<LPARAM>(ti);
    Str title = tm->Text(ti);
    tvitem->pszText = CWStrTemp(title);
}

static int ItemDepth(HWND hwnd, HTREEITEM h) {
    int depth = 0;
    for (HTREEITEM p = h ? TreeView_GetParent(hwnd, h) : nullptr; p; p = TreeView_GetParent(hwnd, p)) {
        depth++;
    }
    return depth;
}

struct TreeMeasureMetrics {
    int clientDx = 0;
    int indent = 0;
    int left0 = 0;
};

static TreeMeasureMetrics GetTreeMeasureMetrics(HWND hwnd) {
    TreeMeasureMetrics m;
    m.clientDx = HwndClientRect(hwnd).dx;
    if (m.clientDx <= 0) {
        return m;
    }
    m.indent = TreeView_GetIndent(hwnd);
    m.left0 = m.indent;
    HTREEITEM root = TreeView_GetRoot(hwnd);
    RECT rc{};
    if (root && TreeView_GetItemRect(hwnd, root, &rc, TRUE)) {
        m.left0 = rc.left;
    }
    return m;
}

static int MeasureItemLinesWithMetrics(TreeView* tv, TreeItem ti, int depth, const TreeMeasureMetrics& m) {
    if (m.clientDx <= 0) {
        return 1;
    }
    TreeView::MeasureLinesEvent ev;
    ev.treeView = tv;
    ev.treeItem = ti;
    ev.availDx = m.clientDx - (m.left0 + depth * m.indent);
    tv->onMeasureLines.Call(&ev);
    return std::max(ev.lines, 1);
}

// wrapText: the rows an item at this depth needs at the tree's width. The text
// starts one indent further per level than a top-level item's
int TreeView::ItemLines(TreeItem ti, int depth) {
    if (!wrapText || !onMeasureLines.IsValid()) {
        return 1;
    }
    TreeMeasureMetrics m = GetTreeMeasureMetrics(hwnd);
    return MeasureItemLinesWithMetrics(this, ti, depth, m);
}

// inserting in front is faster:
// https://devblogs.microsoft.com/oldnewthing/20111125-00/?p=9033
static HTREEITEM insertItemFront(TreeView* treeView, TreeItem ti, HTREEITEM parent) {
    TVINSERTSTRUCTW toInsert{};

    toInsert.hParent = parent;
    toInsert.hInsertAfter = TVI_FIRST;

    TVITEMEXW* tvitem = &toInsert.itemex;
    FillTVITEM(tvitem, treeView->treeModel, ti);
    if (treeView->lazyChildren && treeView->treeModel->ChildCount(ti) > 0) {
        // show the expand button before the children are inserted
        tvitem->mask |= TVIF_CHILDREN;
        tvitem->cChildren = 1;
    }
    if (treeView->wrapText) {
        int depth = parent ? ItemDepth(treeView->hwnd, parent) + 1 : 0;
        tvitem->mask |= TVIF_INTEGRAL;
        tvitem->iIntegral = treeView->ItemLines(ti, depth);
    }
    HTREEITEM res = TreeView_InsertItem(treeView->hwnd, &toInsert);
    return res;
}

static void RemeasureSiblings(TreeView* tv, HTREEITEM first, int depth, const TreeMeasureMetrics& m) {
    HWND hwnd = tv->hwnd;
    for (HTREEITEM h = first; h; h = TreeView_GetNextSibling(hwnd, h)) {
        TVITEMEXW it{};
        it.mask = TVIF_PARAM | TVIF_INTEGRAL;
        it.hItem = h;
        if (!TreeView_GetItem(hwnd, &it)) {
            continue;
        }
        int lines = MeasureItemLinesWithMetrics(tv, (TreeItem)it.lParam, depth, m);
        if (lines != it.iIntegral) {
            it.mask = TVIF_INTEGRAL;
            it.iIntegral = lines;
            TreeView_SetItem(hwnd, &it);
        }
        RemeasureSiblings(tv, TreeView_GetChild(hwnd, h), depth + 1, m);
    }
}

// the width changed: items wrap differently (only the inserted ones, a lazy
// tree measures the rest when they're inserted)
void TreeView::RemeasureItems() {
    if (!wrapText || !hwnd || !onMeasureLines.IsValid()) {
        return;
    }
    TreeMeasureMetrics m = GetTreeMeasureMetrics(hwnd);
    if (m.clientDx <= 0) {
        return;
    }
    RemeasureSiblings(this, TreeView_GetRoot(hwnd), 0, m);
}

// wrapping rows are several lines tall and never scroll sideways. Takes
// effect for the items inserted from now on (SetTreeModel inserts them all)
void TreeView::SetWrapText(bool wrap) {
    wrapText = wrap;
    if (!hwnd) {
        return;
    }
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    LONG_PTR bits = TVS_NONEVENHEIGHT | TVS_NOHSCROLL;
    LONG_PTR newStyle = wrap ? (style | bits) : (style & ~bits);
    if (gGuiRoundedPopups) {
        // the Windows 11 look: like WinUI's TreeView, never a horizontal
        // scrollbar; the rows' titles end in an ellipsis instead
        if (!(newStyle & TVS_NOHSCROLL)) {
            SetPropW(hwnd, L"SumatraForcedNoHScroll", (HANDLE)1);
        }
        newStyle |= TVS_NOHSCROLL;
    }
    if (newStyle != style) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, newStyle);
    }
    if (gGuiRoundedPopups) {
        if (wrap) {
            // a wrapped row is whole multiples of the item height: the font's own,
            // not a roomier one set for single lines
            TreeView_SetItemHeight(hwnd, -1);
        } else if (win11RowDy) {
            TreeView_SetItemHeight(hwnd, -1);
            int defDy = TreeView_GetItemHeight(hwnd);
            int dpi = DpiGetForHwnd(hwnd);
            int dy = std::max(defDy, RoundUp(DpiScaleByDpi(dpi, 28), 2));
            TreeView_SetItemHeight(hwnd, dy);
        }
    } else if (win11RowDy) {
        TreeView_SetItemHeight(hwnd, -1);
    }
}

// complicated because it inserts items backwards, as described in
// https://devblogs.microsoft.com/oldnewthing/20111125-00/?p=9033
static void PopulateTreeItem(TreeView* treeView, TreeItem item, HTREEITEM parent) {
    auto* tm = treeView->treeModel;
    int n = tm->ChildCount(item);
    TreeItem* a = AllocArrayTemp<TreeItem>(n);
    // ChildAt() is optimized for sequential access and we need to
    // insert backwards, so gather the items in v first
    for (int i = 0; i < n; i++) {
        auto ti = tm->ChildAt(item, i);
        ReportIf(ti == 0);
        a[n - 1 - i] = ti;
    }

    for (int i = 0; i < n; i++) {
        auto ti = a[i];
        HTREEITEM h = insertItemFront(treeView, ti, parent);
        tm->SetUserData(ti, (uintptr_t)h);
        // Lazy trees populate collapsed branches on their first expansion.
        if (tm->ChildCount(ti) > 0 && (!treeView->lazyChildren || tm->IsExpanded(ti))) {
            PopulateTreeItem(treeView, ti, h);
        }
    }
}

// lazy: insert the item's children if that hasn't happened yet
void TreeView::EnsureChildrenPopulated(TreeItem item, HTREEITEM h) {
    if (treeModel && lazyChildren && h && !TreeView_GetChild(hwnd, h) && treeModel->ChildCount(item) > 0) {
        PopulateTreeItem(this, item, h);
    }
}

// Clear handles from the model's previous native tree.
static void ResetUserData(TreeModel* tm, TreeItem item) {
    int n = tm->ChildCount(item);
    for (int i = 0; i < n; i++) {
        TreeItem ti = tm->ChildAt(item, i);
        tm->SetUserData(ti, 0);
        if (tm->ChildCount(ti) > 0) {
            ResetUserData(tm, ti);
        }
    }
}

static void PopulateTree(TreeView* treeView, TreeModel* tm) {
    TreeItem root = tm->Root();
    PopulateTreeItem(treeView, root, nullptr);
}

void TreeView::SetTreeModel(TreeModel* tm) {
    ReportIf(!tm);
    if (!tm) {
        return;
    }

    CancelInProgressInteraction(hwnd);
    SuspendRedraw();

    TreeView_DeleteAllItems(hwnd);

    treeModel = tm;
    if (lazyChildren) {
        ResetUserData(tm, tm->Root());
    }
    PopulateTree(this, tm);
    // the first items were measured before there was a row to take the indent from
    RemeasureItems();
    ResumeRedraw();

    uint flags = RDW_ERASE | RDW_FRAME | RDW_INVALIDATE | RDW_ALLCHILDREN;
    RedrawWindow(hwnd, nullptr, nullptr, flags);
}

// if context menu invoked via keyboard, get selected item
// if via right-click, selects the item under the cursor
// in both cases can return null
// sets pt to screen position (for context menu coordinates)
TreeItem GetOrSelectTreeItemAtPos(ContextMenuEvent* args, Point& pt) {
    TreeView* treeView = (TreeView*)args->w;
    // TreeModel* tm = treeView->treeModel;
    HWND hwnd = treeView->hwnd;

    TreeItem ti;
    pt = {args->mouseWindow.x, args->mouseWindow.y};
    if (pt.x == -1 && pt.y == -1) {
        // no mouse position when launched via keyboard shortcut
        // use position of selected item to show menu
        ti = treeView->GetSelection();
        if (ti == TreeModel::kNullItem) {
            return TreeModel::kNullItem;
        }
        Rect rcItem;
        if (treeView->GetItemRect(ti, true, rcItem)) {
            // rcItem is local to window, map to global screen position
            Rect screenRect = HwndMapRectToWindow(rcItem, hwnd, HWND_DESKTOP);
            pt.x = screenRect.x;
            pt.y = screenRect.y + screenRect.dy;
        }
    } else {
        ti = treeView->GetItemAt(pt.x, pt.y);
        if (ti == TreeModel::kNullItem) {
            // only show context menu if over a node in tree
            return TreeModel::kNullItem;
        }
        // context menu acts on this item so select it
        // for better visual feedback to the user
        treeView->SelectItem(ti);
        pt.x = args->mouseScreen.x;
        pt.y = args->mouseScreen.y;
    }
    return ti;
}

// On a selection change the tree view only invalidates the label part of the
// rows involved. A CDDS_ITEMPOSTPAINT handler that paints the whole row (we do:
// selection fill, page numbers, the multi-match highlight) would leave stale
// pixels to the right of the label, so invalidate the full rows instead.
static void InvalidateTreeItemRow(HWND hwnd, HTREEITEM hItem) {
    if (!hItem) {
        return;
    }
    RECT rc{};
    // FALSE: whole row, not just the label
    if (TreeView_GetItemRect(hwnd, hItem, &rc, FALSE)) {
        InvalidateRect(hwnd, &rc, TRUE);
    }
}

void TreeView::OnNotifyReflect(ControlBase::NotifyReflectEvent* rev) {
    TreeView* w = this;
    LPARAM lp = rev->lparam;
    NMTREEVIEWW* nmtv = (NMTREEVIEWW*)lp;

    auto code = nmtv->hdr.code;
    // https://docs.microsoft.com/en-us/windows/win32/controls/tvn-getinfotip
    if (code == TVN_GETINFOTIP) {
        if (!onGetTooltip.IsValid()) {
            return;
        }
        TreeView::GetTooltipEvent ev;
        ev.treeView = w;
        ev.info = (NMTVGETINFOTIPW*)nmtv;
        ev.treeItem = GetTreeItemByHandle(ev.info->hItem);
        onGetTooltip.Call(&ev);
        rev->result = 0;
        return;
    }

    // https://docs.microsoft.com/en-us/windows/win32/controls/nm-customdraw-tree-view
    if (code == NM_CUSTOMDRAW) {
        if (!onCustomDraw.IsValid()) {
            rev->result = CDRF_DODEFAULT;
            return;
        }
        TreeView::CustomDrawEvent ev;
        ev.treeView = w;
        ev.nm = (NMTVCUSTOMDRAW*)lp;
        HTREEITEM hItem = (HTREEITEM)ev.nm->nmcd.dwItemSpec;
        // it can be 0 in CDDS_PREPAINT state
        ev.treeItem = GetTreeItemByHandle(hItem);
        // allow CDDS_PREPAINT through even with null treeItem
        // so the handler can return CDRF_NOTIFYITEMDRAW
        DWORD drawStage = ev.nm->nmcd.dwDrawStage;
        if (!ev.treeItem && drawStage != CDDS_PREPAINT) {
            rev->result = CDRF_DODEFAULT;
            return;
        }
        onCustomDraw.Call(&ev);
        LRESULT res = ev.result;
        if (res < 0) {
            rev->result = CDRF_DODEFAULT;
            return;
        }
        rev->result = res;
        return;
    }

    if (code == TVN_ITEMEXPANDING && lazyChildren) {
        NMTREEVIEWW* nmExp = (NMTREEVIEWW*)lp;
        if (nmExp->action == TVE_EXPAND) {
            EnsureChildrenPopulated((TreeItem)nmExp->itemNew.lParam, nmExp->itemNew.hItem);
        }
        return;
    }

    // https://docs.microsoft.com/en-us/windows/win32/controls/tvn-selchanged
    if (code == TVN_SELCHANGED) {
        // log(StrL("tv: TVN_SELCHANGED\n"));
        // only needed when a handler paints beyond the label; without one the
        // control's own invalidation is enough and this would just cost repaints
        if (onCustomDraw.IsValid()) {
            InvalidateTreeItemRow(hwnd, nmtv->itemOld.hItem);
            InvalidateTreeItemRow(hwnd, nmtv->itemNew.hItem);
        }
        if (!onSelectionChanged.IsValid()) {
            return;
        }
        TreeView::SelectionChangedEvent ev;
        ev.treeView = w;
        ev.nmtv = nmtv;
        auto action = ev.nmtv->action;
        if (action == TVC_BYKEYBOARD) {
            ev.byKeyboard = true;
        } else if (action == TVC_BYMOUSE) {
            ev.byMouse = true;
        }
        ev.prevSelectedItem = w->GetTreeItemByHandle(nmtv->itemOld.hItem);
        ev.selectedItem = w->GetTreeItemByHandle(nmtv->itemNew.hItem);
        onSelectionChanged.Call(&ev);
        rev->result = 0;
        return;
    }

    // https://docs.microsoft.com/en-us/windows/win32/controls/nm-click-tree-view
    if (code == NM_CLICK || code == NM_DBLCLK) {
        // log(StrL("tv: NM_CLICK\n"));
        if (!onClick.IsValid()) {
            return;
        }
        NMHDR* nmhdr = (NMHDR*)lp;
        TreeView::ClickEvent ev{};
        ev.treeView = w;
        ev.isDblClick = (code == NM_DBLCLK);

        DWORD pos = GetMessagePos();
        ev.mouseScreen.x = GET_X_LPARAM(pos);
        ev.mouseScreen.y = GET_Y_LPARAM(pos);
        Point pt = ev.mouseScreen;
        if (pt.x != -1) {
            pt = HwndMapWindowPoint(HWND_DESKTOP, nmhdr->hwndFrom, pt);
        }
        ev.mouseWindow = pt;

        // determine which item has been clicked (if any)
        TVHITTESTINFO ht{};
        ht.pt.x = ev.mouseWindow.x;
        ht.pt.y = ev.mouseWindow.y;
        TreeView_HitTest(nmhdr->hwndFrom, &ht);
        if ((ht.flags & TVHT_ONITEM)) {
            ev.treeItem = GetTreeItemByHandle(ht.hItem);
        }
        onClick.Call(&ev);
        rev->result = ev.result;
        return;
    }

    // https://docs.microsoft.com/en-us/windows/win32/controls/tvn-keydown
    if (code == TVN_KEYDOWN) {
        if (!onKeyDown.IsValid()) {
            return;
        }
        NMTVKEYDOWN* nmkd = (NMTVKEYDOWN*)nmtv;
        TreeView::KeyDownEvent ev{};
        ev.treeView = w;
        ev.nmkd = nmkd;
        ev.keyCode = nmkd->wVKey;
        ev.flags = nmkd->flags;
        onKeyDown.Call(&ev);
        // non-zero: prevent default tree handling (e.g. type-ahead) when requested
        rev->result = ev.result;
    }
}
