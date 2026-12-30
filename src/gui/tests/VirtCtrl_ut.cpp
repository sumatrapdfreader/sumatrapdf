/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/Win.h"

#include "gui/UIModels.h"
#include "gui/Dpi.h"
#include "gui/Layout.h"
#include "gui/PlatformFont.h"
#include "gui/Gfx.h"
#include "gui/VirtCtrl.h"

// must be last due to assert() over-write
#include "base/tests/UtAssert.h"

// Unit tests for Table (ILayout grid). VirtSpacer is the leaf: a fixed
// ideal size and no HWND, so a whole table can be laid out and its geometry
// asserted. CollectVirtCtrls finds the cell VirtCtrls as tops.

static bool VirtCtrlRectEq(const Rect& r, int x, int y, int dx, int dy) {
    return r.x == x && r.y == y && r.dx == dx && r.dy == dy;
}

static void SetWorkerLayoutDpi() {
    DpiSet(192, 192);
}

static void LayoutDpiThreadTest() {
    DpiScope scope(144, 168);
    {
        DpiScope nested(120, 120);
        utassert(DpiGet() == 120);
    }
    utassert(DpiGet() == 144);
    ThreadHandle worker = StartThread(MkFunc0Void(SetWorkerLayoutDpi), StrL("layout-dpi-test"));
    utassert(JoinThread(&worker, 5000));
    utassert(DpiGet() == 144);
    int x = 96, y = 96;
    DpiScale(x, y);
    utassert(x == 144 && y == 168);
}

static void Table_TestGrid() {
    auto* t = new Table();
    t->SetSize(2, 2);
    t->colGap = 10;
    t->rowGap = 4;
    auto* a = new VirtSpacer(20, 10);
    auto* b = new VirtSpacer(40, 30);
    auto* c = new VirtSpacer(30, 20);
    t->SetCell(0, 0, a);
    t->SetCell(0, 1, b);
    t->SetCell(1, 0, c);
    Size sz = t->Layout(ExpandInf());
    // a column is as wide as its widest cell, a row as tall as its tallest
    utassert(t->ColWidth(0) == 30 && t->ColWidth(1) == 40);
    utassert(t->RowHeight(0) == 30 && t->RowHeight(1) == 20);
    utassert(sz.dx == 30 + 10 + 40 && sz.dy == 30 + 4 + 20);
    t->SetBounds(Rect{0, 0, sz.dx, sz.dy});
    utassert(VirtCtrlRectEq(a->lastBounds, 0, 0, 20, 10));
    utassert(VirtCtrlRectEq(b->lastBounds, 40, 0, 40, 30));
    utassert(VirtCtrlRectEq(c->lastBounds, 0, 34, 30, 20));
    // an empty cell doesn't disturb the tracks
    utassert(t->GetCell(1, 1) == nullptr);
    delete t;
}

static void Table_TestAlign() {
    auto* t = new Table();
    t->SetSize(3, 2);
    // sets col 0 to 100 wide and row 0 to 40 tall, so the other cells have
    // room to be aligned in
    auto* big = new VirtSpacer(100, 40);
    auto* bottom = new VirtSpacer(20, 10);
    auto* center = new VirtSpacer(20, 10);
    auto* stretch = new VirtSpacer(20, 10);
    t->SetCell(0, 0, big);
    t->SetCell(0, 1, bottom).alignV = CrossAxisAlign::CrossEnd;
    t->SetCell(1, 0, center).alignH = CrossAxisAlign::CrossCenter;
    t->SetCell(2, 0, stretch).alignH = CrossAxisAlign::Stretch;
    Size sz = t->Layout(ExpandInf());
    t->SetBounds(Rect{0, 0, sz.dx, sz.dy});
    // 20 wide centered in the 100-wide column -> x = 40
    utassert(VirtCtrlRectEq(center->lastBounds, 40, 40, 20, 10));
    // 10 tall pushed to the bottom of the 40-tall row
    utassert(VirtCtrlRectEq(bottom->lastBounds, 100, 30, 20, 10));
    // stretched to the full column width
    utassert(VirtCtrlRectEq(stretch->lastBounds, 0, 50, 100, 10));
    delete t;
}

static void Table_TestSpan() {
    auto* t = new Table();
    t->SetSize(2, 2);
    t->colGap = 10;
    auto* wide = new VirtSpacer(100, 10);
    auto* a = new VirtSpacer(20, 10);
    auto* b = new VirtSpacer(30, 10);
    t->SetCell(0, 0, wide, 1, 2);
    t->SetCell(1, 0, a);
    t->SetCell(1, 1, b);
    utassert(t->CellAt(0, 1)->covered);
    Size sz = t->Layout(ExpandInf());
    // the columns give the spanning cell only 20 + 10 + 30, so both grow by 20
    utassert(t->ColWidth(0) == 40 && t->ColWidth(1) == 50);
    utassert(sz.dx == 100);
    t->SetBounds(Rect{0, 0, sz.dx, sz.dy});
    utassert(VirtCtrlRectEq(wide->lastBounds, 0, 0, 100, 10));
    utassert(b->lastBounds.x == 50);
    delete t;

    // the same for rows
    auto* t2 = new Table();
    t2->SetSize(2, 2);
    t2->rowGap = 6;
    auto* tall = new VirtSpacer(10, 100);
    t2->SetCell(0, 0, tall, 2, 1);
    t2->SetCell(0, 1, new VirtSpacer(10, 20));
    t2->SetCell(1, 1, new VirtSpacer(10, 30));
    Size sz2 = t2->Layout(ExpandInf());
    // rows of 20 and 30 (+ the 6 gap) leave 44 missing, split evenly
    utassert(t2->RowHeight(0) == 42 && t2->RowHeight(1) == 52);
    utassert(sz2.dy == 100);
    t2->SetBounds(Rect{0, 0, sz2.dx, sz2.dy});
    utassert(VirtCtrlRectEq(tall->lastBounds, 0, 0, 10, 100));
    delete t2;
}

// the cells' children must be reachable as tops through CollectVirtCtrls, or
// the links of a table-laid-out screen (About) stop being clickable
static void Table_TestHitTest() {
    auto* t = new Table();
    t->SetSize(1, 2);
    t->colGap = 10;
    auto* a = new VirtSpacer(20, 10);
    auto* b = new VirtSpacer(30, 10);
    // a spacer is decorative by default; make these hit targets
    a->SetFlag(vwfNoHitTest, false);
    b->SetFlag(vwfNoHitTest, false);
    t->SetCell(0, 0, a);
    t->SetCell(0, 1, b);
    Size sz = t->Layout(ExpandInf());
    t->SetBounds(Rect{5, 7, sz.dx, sz.dy});

    VirtRoot root((HWND)1);
    root.bounds = {0, 0, 200, 100};
    Vec<VirtCtrl*> tops;
    CollectVirtCtrls(t, tops);
    root.SetTops(tops);

    Point local{0, 0};
    utassert(ElementFromPoint(&root, {6, 8}, &local) == a);
    utassert(ElementFromPoint(&root, {40, 8}, &local) == b);
    // the gap between the columns is a miss
    utassert(ElementFromPoint(&root, {30, 8}, &local) == nullptr);
    delete t;
}

// a layout tree mixing plain layouts and virtual controls yields the virtual
// ones, in layout order, without descending into their own children
static void CollectVirtCtrls_Test() {
    Vec<VirtCtrl*> out;
    CollectVirtCtrls(nullptr, out);
    utassert(len(out) == 0);

    // a tree of no virtual controls yields none
    auto* plain = new VBox();
    plain->AddChild(new Spacer(10, 10));
    CollectVirtCtrls(plain, out);
    utassert(len(out) == 0);
    delete plain;

    auto* box = new VBox();
    auto* first = new VirtSpacer(10, 10);
    auto* nested = new VirtSpacer(10, 10);
    auto* inner = new VirtSpacer(10, 10);
    // a child of a virtual control is not top-level: `nested` paints it
    nested->AddChild(inner);
    box->AddChild(new Spacer(5, 5));
    box->AddChild(first);
    box->AddChild(new Padding(nested, DefaultInsets()));
    CollectVirtCtrls(box, out);
    utassert(len(out) == 2);
    utassert(out[0] == first);
    utassert(out[1] == nested);
    delete box;
}

static void CollectTabStops_Test() {
    Vec<TabStop> out;
    CollectTabStops(nullptr, out);
    utassert(len(out) == 0);

    // only what can take focus is a stop, in layout order
    auto* box = new VBox();
    auto* b1 = new VirtButton(StrL("one"));
    auto* b2 = new VirtButton(StrL("two"));
    box->AddChild(new Spacer(5, 5));
    box->AddChild(new VirtSpacer(10, 10));
    box->AddChild(b1);
    box->AddChild(new Padding(b2, DefaultInsets()));
    CollectTabStops(box, out);
    utassert(len(out) == 2);
    utassert(out[0].vwnd == b1 && !out[0].ctrl);
    utassert(out[1].vwnd == b2);

    // a collapsed subtree is out of the ring
    VecReset(out);
    b1->SetVisibility(Visibility::Collapse);
    CollectTabStops(box, out);
    utassert(len(out) == 1);
    utassert(out[0].vwnd == b2);
    delete box;
}

static void ScrollBox_Test() {
    auto* inner = new VBox();
    inner->AddChild(new Spacer(40, 200));
    auto* sb = new ScrollBox(inner);
    Size full = sb->Layout(ExpandInf());
    utassert(full.dy == 200);
    Size view = sb->Layout(Tight({40, 80}));
    utassert(view.dy == 80);
    utassert(sb->contentSize.dy == 200);
    sb->SetBounds({0, 0, 40, 80});
    utassert(sb->MaxScrollY() == 120);
    utassert(sb->ScrollTo(50));
    utassert(sb->scrollY == 50);
    utassert(!sb->ScrollTo(50));
    utassert(sb->ScrollTo(999));
    utassert(sb->scrollY == 120);
    delete sb;
}

// #6203: a Horiz splitter between stacked panes must not pin the column to the
// width it was last laid out at, or the sidebar can grow but never shrink
static void Splitter_ShrinkTest() {
    auto* top = new Spacer(300, 50);
    auto* bottom = new Spacer(300, 50);
    auto* split = new VirtSplitter();
    split->type = SplitterType::Horiz;
    split->thickness = 4;
    auto* col = new VBox();
    col->alignCross = CrossAxisAlign::Stretch;
    col->AddChild(top);
    col->AddChild(split);
    col->AddChild(bottom, 1);
    utassert(col->MinIntrinsicWidth(Inf) == 300);
    col->Layout(Loose({Inf, 200}));
    col->SetBounds({0, 0, 300, 200});
    utassert(split->bounds.dx == 300);

    top->dx = 200;
    bottom->dx = 200;
    utassert(col->MinIntrinsicWidth(Inf) == 200);
    delete col;
}

// a link wrapped onto a second line gets one underline per line (issue #6367)
static void TipLinkUnderlines_Test() {
    VirtRichText* tip = ParseTip(StrL("You can [have documents read aloud](CmdFoo)."));
    // lay out by hand: "You can have" / "documents read" / "aloud."
    int pos[][2] = {{0, 0}, {30, 0}, {60, 0}, {0, 20}, {60, 20}, {0, 40}, {30, 40}};
    int i = 0;
    for (TipWord* w = tip->words.next; w; w = w->next, i++) {
        utassert(i < dimofi(pos));
        w->x = pos[i][0];
        w->y = pos[i][1];
        w->line = pos[i][1] / 20;
        w->dx = 25;
        w->dy = 16;
    }
    utassert(i == 7);
    TipLink* link = tip->links.next;
    utassert(link && !link->next);

    Vec<Rect> lines;
    TipLinkUnderlines(link, lines);
    utassert(len(lines) == 3);
    // underline sits 1px above the word's bottom
    utassert(VirtCtrlRectEq(lines[0], 60, 15, 25, 0));
    utassert(VirtCtrlRectEq(lines[1], 0, 35, 85, 0));
    utassert(VirtCtrlRectEq(lines[2], 0, 55, 25, 0));
    delete tip;
}

// #6386: the focus halo must not be clipped at either end of the track
static void Slider_HaloFitsTest() {
    auto* s = new VirtSlider();
    s->minVal = 0;
    s->maxVal = 12;
    Size sz = s->GetIdealSize();
    s->bounds = {0, 0, sz.dx, sz.dy};
    Rect local = {0, 0, sz.dx, sz.dy};
    int vals[] = {s->minVal, 5, s->maxVal};
    for (int v : vals) {
        s->value = v;
        Rect halo = s->ThumbHaloRectLocal();
        utassert(local.Intersect(halo) == halo);
    }
    delete s;
}

namespace {
struct RtlHits {
    int wheel = 0;
    int menu = 0;
};
} // namespace

static void OnRtlWheel(RtlHits* h, VirtMouseEvent* ev) {
    h->wheel++;
    ev->didHandle = true;
}

static void OnRtlMenu(RtlHits* h, VirtMouseEvent* ev) {
    h->menu++;
    ev->didHandle = true;
}

// wheel and context menu carry screen coordinates; in an RTL window they must
// hit the control under the cursor, as clicks do, not the mirrored one
static void RtlScreenCoords_Test() {
    constexpr int kDx = 200;
    constexpr int kDy = 100;
    HWND hwnd = CreateWindowExW(WS_EX_LAYOUTRTL, L"STATIC", nullptr, WS_POPUP, 100, 100, kDx, kDy, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    utassert(hwnd != nullptr);
    if (!hwnd) {
        return;
    }
    Rect rc = HwndClientRect(hwnd);

    auto* box = new HBox();
    auto* left = new VirtSpacer(50, rc.dy);
    auto* right = new VirtSpacer(50, rc.dy);
    left->SetFlag(vwfNoHitTest, false);
    right->SetFlag(vwfNoHitTest, false);
    box->AddChild(left);
    box->AddChild(new Spacer(rc.dx - 100, rc.dy), 1);
    box->AddChild(right);
    box->Layout(Tight({rc.dx, rc.dy}));
    box->SetBounds({0, 0, rc.dx, rc.dy});

    RtlHits hitsLeft;
    RtlHits hitsRight;
    left->onMouseWheel = MkFunc1(OnRtlWheel, &hitsLeft);
    left->onContextMenu = MkFunc1(OnRtlMenu, &hitsLeft);
    right->onMouseWheel = MkFunc1(OnRtlWheel, &hitsRight);
    right->onContextMenu = MkFunc1(OnRtlMenu, &hitsRight);

    VirtRoot root(hwnd);
    root.bounds = {0, 0, rc.dx, rc.dy};
    Vec<VirtCtrl*> tops;
    CollectVirtCtrls(box, tops);
    root.SetTops(tops);

    // the left control as a click sees it: mirrored client x, then on screen
    Point pt = {10, rc.dy / 2};
    UnmirrorRtl(hwnd, pt);
    Point scr = HwndClientToScreen(hwnd, pt);
    LPARAM lp = MAKELPARAM(scr.x, scr.y);
    LRESULT res = 0;
    root.OnMessage(WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), lp, res);
    root.OnMessage(WM_CONTEXTMENU, (WPARAM)hwnd, lp, res);
    utassert(hitsLeft.wheel == 1 && hitsRight.wheel == 0);
    utassert(hitsLeft.menu == 1 && hitsRight.menu == 0);

    root.SetTops(Vec<VirtCtrl*>());
    delete box;
    DestroyWindow(hwnd);
}

// #6785: controls are laid out in left-to-right coordinates, so the rect to
// repaint in an RTL window is the mirrored one
static void RtlInvalidate_Test() {
    HWND hwnd = CreateWindowExW(WS_EX_LAYOUTRTL, L"STATIC", nullptr, WS_POPUP, 100, 100, 200, 100, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    utassert(hwnd != nullptr);
    if (!hwnd) {
        return;
    }
    utassert(HwndMirrorRtlRect(hwnd, {10, 5, 30, 20}) == Rect(160, 5, 30, 20));
    HwndSetRtl(hwnd, false);
    utassert(HwndMirrorRtlRect(hwnd, {10, 5, 30, 20}) == Rect(10, 5, 30, 20));
    DestroyWindow(hwnd);
}

// #6785: an edit replaces the layout style with styles of its own, which used
// to stay after a switch back to a left-to-right language
static void RtlEditStyles_Test() {
    HWND parent = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 200, 100, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    HWND edit = CreateWindowExW(0, L"EDIT", nullptr, WS_CHILD | ES_AUTOHSCROLL, 0, 0, 100, 20, parent, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    utassert(edit != nullptr);
    LONG style = GetWindowLongW(edit, GWL_STYLE);
    LONG exStyle = GetWindowLongW(edit, GWL_EXSTYLE);
    HwndSetRtl(edit, true);
    utassert(GetWindowLongW(edit, GWL_EXSTYLE) != exStyle);
    HwndSetRtl(edit, false);
    utassert(GetWindowLongW(edit, GWL_STYLE) == style);
    utassert(GetWindowLongW(edit, GWL_EXSTYLE) == exStyle);
    DestroyWindow(parent);
}

// #6785: the combo's popup isn't in the window tree and its edit has
// separate alignment flags. Check both directions after a language change.
static void RtlCombo_Test() {
    HWND parent = CreateWindowExW(0, L"STATIC", nullptr, WS_POPUP, 0, 0, 200, 100, nullptr, nullptr,
                                  GetModuleHandleW(nullptr), nullptr);
    HWND combo = CreateWindowExW(WS_EX_LAYOUTRTL, L"ComboBox", nullptr, WS_CHILD | CBS_DROPDOWN | WS_VSCROLL, 0, 0, 100,
                                 100, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    COMBOBOXINFO info{sizeof(info)};
    bool ok = GetComboBoxInfo(combo, &info) && info.hwndItem && info.hwndList;
    utassert(ok);
    if (ok) {
        for (bool rtl : {false, true, false}) {
            HwndSetRtlTree(parent, rtl);
            utassert(HwndIsWindowStyleSet(info.hwndItem, ES_RIGHT) == rtl);
            utassert(HwndIsRtl(info.hwndList) == rtl);
        }
    }
    DestroyWindow(parent);
}

static void RtlListColumns_Test() {
    Rect row{10, 4, 200, 20};
    Rect page = VirtListBox::TakeColumn(row, 20, 10, true);
    Rect type = VirtListBox::TakeColumn(row, 40, 8, false);
    utassert(page == Rect(10, 4, 20, 20));
    utassert(type == Rect(170, 4, 40, 20));
    utassert(row == Rect(40, 4, 122, 20));
    Rect clipped = VirtListBox::TakeColumn(row, 200, 10, false);
    utassert(clipped == Rect(40, 4, 122, 20));
    utassert(row.dx == 0);
}

// #6785: in Find, the fallback font can draw "Pages" wider than GDI
// measured it. The entire gap must fit between the text and the edit.
static void RtlLabelGap_Test() {
    PlatformFont* font = GetUserGuiFont(StrL("Microsoft YaHei UI"), 24);
    for (Str text : {StrL("עמודים"), StrL("الصفحات")}) {
        Wrap row;
        row.rtl = true;
        row.colGap = 12;
        auto* label = NewVirtText({.s = text, .font = font, .isRtl = true});
        auto* edit = new VirtSpacer(320, 48);
        row.AddChild(label);
        row.AddChild(edit);
        Size size = row.Layout(ExpandInf());
        row.SetBounds({0, 0, size.dx, size.dy});
        int textLeft = label->lastBounds.Right() - GfxMeasureText(font, text).dx;
        utassert(textLeft - edit->lastBounds.Right() >= row.colGap);
    }
}

// #6785
static void TableRtl_Test() {
    auto* t = new Table();
    t->SetSize(1, 2);
    t->colGap = 10;
    auto* label = new VirtSpacer(40, 20);
    auto* value = new VirtSpacer(60, 20);
    t->SetCell(0, 0, label);
    t->SetCell(0, 1, value);
    LayoutSetRtl(t, true);
    Size sz = t->Layout(ExpandInf());
    utassert(sz.dx == 110);
    t->SetBounds({0, 0, sz.dx, sz.dy});
    utassert(label->lastBounds.x == 70);
    utassert(value->lastBounds.x == 0);
    delete t;
}

void VirtCtrl_UnitTests() {
    LayoutDpiThreadTest();
    RtlScreenCoords_Test();
    RtlInvalidate_Test();
    RtlEditStyles_Test();
    RtlCombo_Test();
    RtlListColumns_Test();
    RtlLabelGap_Test();
    TableRtl_Test();
    Slider_HaloFitsTest();
    TipLinkUnderlines_Test();
    Table_TestGrid();
    Table_TestAlign();
    Table_TestSpan();
    Table_TestHitTest();
    CollectVirtCtrls_Test();
    CollectTabStops_Test();
    ScrollBox_Test();
    Splitter_ShrinkTest();
}
